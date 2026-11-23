/* `.sub` files: Flipper's own format, read and written by Flipper's own code.
 * docs/apps/SUBGHZ.md §4.4 is the design.
 *
 * WHY THIS IS SO SHORT. Almost nothing here is ours. `flipper_format` and its
 * stream layer are vendored and built in flipper_core over a Storage shim, and
 * a protocol's own `serialize` writes a COMPLETE key file -- header, frequency,
 * preset, protocol, key -- not a fragment we would then have to wrap. So saving
 * a decoded signal is writing text the protocol produced, and sending one is
 * handing that text back to the same protocol's encoder.
 *
 * THE ONE DESIGN DECISION WORTH THE NAME: a decoded signal is serialised WHEN
 * IT IS DECODED, not when it is saved. The decoder instance that holds the key
 * is a rolling state machine -- by the time somebody presses Save, several more
 * parcels have gone through it and its fields describe a later signal, or none.
 * So the worker serialises into a string the moment the decoder fires, and that
 * string travels with the signal. It costs a few hundred bytes per signal and
 * removes a whole class of "saved the wrong thing" bug.
 *
 * TRANSMIT IS ONE PATH, NOT TWO. Whatever the file holds, it becomes a pulse
 * list: a RAW file's timings verbatim, or the frame a protocol's encoder
 * generates from its key. The RMT does not need to know which it was. */
#include "flipper_subghz.h"

#include <stdio.h>
#include <string.h>

#include "esp_log.h"

#include "furi.h"
#include "storage/storage.h"

#include <lib/flipper_format/flipper_format.h>
#include <lib/flipper_format/flipper_format_i.h>
#include <lib/subghz/blocks/generic.h>
#include <lib/subghz/environment.h>
#include <lib/subghz/registry.h>
#include <lib/subghz/transmitter.h>
#include <lib/subghz/types.h>
#include <lib/toolbox/stream/stream.h>

static const char *TAG = "subghz_file";

extern const SubGhzProtocolRegistry subghz_protocol_registry;

/* Upstream's transmitter asks the environment for the registry. There is
 * exactly one in this build, so the environment never needed to exist. */
const SubGhzProtocolRegistry *subghz_environment_get_protocol_registry(SubGhzEnvironment *environment)
{
    (void)environment;
    return &subghz_protocol_registry;
}

/* Our short preset names are the ones blocks/generic.c already knows how to
 * translate into the strings a `.sub` carries. */
static const char *preset_short_name(flipper_subghz_preset_t preset)
{
    switch (preset) {
    case FLIPPER_SUBGHZ_PRESET_OOK270:
        return "AM270";
    case FLIPPER_SUBGHZ_PRESET_FM238:
        return "FM238";
    case FLIPPER_SUBGHZ_PRESET_FM476:
        return "FM476";
    case FLIPPER_SUBGHZ_PRESET_OOK650:
    default:
        return "AM650";
    }
}

static flipper_subghz_preset_t preset_from_name(const char *name)
{
    if (!name) {
        return FLIPPER_SUBGHZ_PRESET_OOK650;
    }
    if (strstr(name, "Ook270")) {
        return FLIPPER_SUBGHZ_PRESET_OOK270;
    }
    if (strstr(name, "2FSKDev238")) {
        return FLIPPER_SUBGHZ_PRESET_FM238;
    }
    if (strstr(name, "2FSKDev476")) {
        return FLIPPER_SUBGHZ_PRESET_FM476;
    }
    return FLIPPER_SUBGHZ_PRESET_OOK650;
}

/* --- serialising a decode, at the moment it happens ------------------------ */

bool flipper_subghz_serialize_decoded(
    void *decoder_base, uint32_t frequency, flipper_subghz_preset_t preset, char *out, size_t cap)
{
    if (!decoder_base || !out || cap == 0) {
        return false;
    }
    out[0] = '\0';

    SubGhzProtocolDecoderBase *base = (SubGhzProtocolDecoderBase *)decoder_base;
    if (!base->protocol || !base->protocol->decoder || !base->protocol->decoder->serialize) {
        return false;
    }

    SubGhzRadioPreset radio = {
        .name = furi_string_alloc(),
        .frequency = frequency,
        .data = NULL,
        .data_size = 0,
    };
    furi_string_set_str(radio.name, preset_short_name(preset));

    FlipperFormat *ff = flipper_format_string_alloc();
    bool ok = base->protocol->decoder->serialize(base, ff, &radio) == SubGhzProtocolStatusOk;

    if (ok) {
        Stream *s = flipper_format_get_raw_stream(ff);
        stream_rewind(s);
        const size_t n = stream_read(s, (uint8_t *)out, cap - 1);
        out[n] = '\0';
        ok = n > 0;
    }

    flipper_format_free(ff);
    furi_string_free(radio.name);
    return ok;
}

/* --- writing --------------------------------------------------------------- */

/* The protocol already produced a whole file; putting it on the card is a
 * write, not a re-encode. */
bool flipper_subghz_file_save_key(const char *path, const char *sub_text)
{
    if (!path || !sub_text || !sub_text[0]) {
        return false;
    }
    FILE *f = fopen(path, "w");
    if (!f) {
        return false;
    }
    const size_t len = strlen(sub_text);
    const bool ok = fwrite(sub_text, 1, len, f) == len;
    fclose(f);
    return ok;
}

bool flipper_subghz_file_save_raw(
    const char *path, uint32_t frequency, flipper_subghz_preset_t preset, const int32_t *pulses, size_t count)
{
    if (!path || !pulses || count == 0) {
        return false;
    }

    FlipperFormat *ff = flipper_format_file_alloc(flipper_storage_record());
    bool ok = flipper_format_file_open_always(ff, path);

    FuriString *name = furi_string_alloc();
    subghz_block_generic_get_preset_name(preset_short_name(preset), name);

    if (ok) {
        ok = flipper_format_write_header_cstr(ff, SUBGHZ_RAW_FILE_TYPE, SUBGHZ_RAW_FILE_VERSION);
    }
    if (ok) {
        ok = flipper_format_write_uint32(ff, "Frequency", &frequency, 1);
    }
    if (ok) {
        ok = flipper_format_write_string_cstr(ff, "Preset", furi_string_get_cstr(name));
    }
    if (ok) {
        ok = flipper_format_write_string_cstr(ff, "Protocol", "RAW");
    }

    /* Upstream breaks RAW_Data into lines of 512 values; a single line of a few
     * thousand numbers is legal but nothing else reads it comfortably. */
    const size_t chunk = 512;
    for (size_t i = 0; ok && i < count; i += chunk) {
        const size_t n = (count - i) < chunk ? (count - i) : chunk;
        ok = flipper_format_write_int32(ff, "RAW_Data", &pulses[i], (uint16_t)n);
    }

    furi_string_free(name);
    flipper_format_free(ff);
    if (!ok) {
        ESP_LOGE(TAG, "save raw failed: %s", path);
    }
    return ok;
}

/* --- reading --------------------------------------------------------------- */

bool flipper_subghz_file_info(const char *path, flipper_subghz_file_info_t *out)
{
    if (!path || !out) {
        return false;
    }
    memset(out, 0, sizeof(*out));

    FlipperFormat *ff = flipper_format_file_alloc(flipper_storage_record());
    FuriString *tmp = furi_string_alloc();
    uint32_t version = 0;

    bool ok = flipper_format_file_open_existing(ff, path);
    if (ok) {
        ok = flipper_format_read_header(ff, tmp, &version);
    }
    if (ok) {
        snprintf(out->filetype, sizeof(out->filetype), "%s", furi_string_get_cstr(tmp));
        ok = flipper_format_read_uint32(ff, "Frequency", &out->frequency, 1);
    }
    if (ok && flipper_format_read_string(ff, "Preset", tmp)) {
        out->preset = preset_from_name(furi_string_get_cstr(tmp));
    }
    if (ok && flipper_format_read_string(ff, "Protocol", tmp)) {
        snprintf(out->protocol, sizeof(out->protocol), "%s", furi_string_get_cstr(tmp));
    }

    furi_string_free(tmp);
    flipper_format_free(ff);
    return ok;
}

static size_t read_raw_pulses(FlipperFormat *ff, int32_t *buf, size_t cap)
{
    size_t total = 0;
    uint32_t values = 0;
    /* Each RAW_Data line is read where the cursor stands, so repeated calls walk
     * the lines in order. */
    while (total < cap && flipper_format_get_value_count(ff, "RAW_Data", &values)) {
        if (values == 0) {
            break;
        }
        const size_t want = (cap - total) < values ? (cap - total) : values;
        if (!flipper_format_read_int32(ff, "RAW_Data", &buf[total], (uint16_t)want)) {
            break;
        }
        total += want;
        if (want < values) {
            break; /* the buffer is full */
        }
    }
    return total;
}

/* THE ENCODER PATH -- phase 5's first half.
 *
 * A key file holds what the signal MEANS, not how it sounded, so sending one
 * asks the protocol to build the frame again from its own key. That is better
 * than replaying timings even when we have them: the captured edges carry the
 * receiver's jitter and whatever the air added, while an encoder emits the
 * protocol's nominal symbol lengths. It is also the only way to send a file
 * that arrived from somewhere else.
 *
 * The encoder hands out (level, duration) pairs until it signals reset; the
 * pulse list is that, in the signed-microsecond convention the RMT layer uses. */
static size_t encode_from_format(FlipperFormat *ff, const char *protocol, int32_t *buf, size_t cap)
{
    SubGhzTransmitter *tx = subghz_transmitter_alloc_init(NULL, protocol);
    if (!tx) {
        ESP_LOGE(TAG, "no encoder for %s", protocol);
        return 0;
    }

    size_t n = 0;
    if (subghz_transmitter_deserialize(tx, ff) == SubGhzProtocolStatusOk) {
        while (n < cap) {
            LevelDuration ld = subghz_transmitter_yield(tx);
            if (level_duration_is_reset(ld)) {
                break;
            }
            const uint32_t d = level_duration_get_duration(ld);
            if (d == 0) {
                continue;
            }
            buf[n++] = level_duration_get_level(ld) ? (int32_t)d : -(int32_t)d;
        }
    } else {
        ESP_LOGE(TAG, "deserialize failed for %s", protocol);
    }

    subghz_transmitter_free(tx);
    return n;
}

static size_t encode_protocol(const char *protocol, const char *path, int32_t *buf, size_t cap)
{
    FlipperFormat *ff = flipper_format_file_alloc(flipper_storage_record());
    size_t n = 0;
    if (flipper_format_file_open_existing(ff, path)) {
        n = encode_from_format(ff, protocol, buf, cap);
    }
    flipper_format_free(ff);
    return n;
}

/* The same, from the serialisation a live decode already produced -- no file
 * has to exist for a signal heard a second ago to be re-encoded. */
size_t flipper_subghz_pulses_from_sub(const char *sub_text, int32_t *buf, size_t cap)
{
    if (!sub_text || !sub_text[0] || !buf || cap == 0) {
        return 0;
    }

    /* The protocol name is a line in the text; the transmitter needs it before
     * it can be built, so read it out rather than parsing the whole file
     * twice. */
    const char *line = strstr(sub_text, "Protocol: ");
    if (!line) {
        return 0;
    }
    line += 10;
    char protocol[32] = {0};
    size_t i = 0;
    while (line[i] && line[i] != '\r' && line[i] != '\n' && i + 1 < sizeof(protocol)) {
        protocol[i] = line[i];
        i++;
    }
    protocol[i] = '\0';
    if (!protocol[0] || strcmp(protocol, "RAW") == 0) {
        return 0;
    }

    FlipperFormat *ff = flipper_format_string_alloc();
    Stream *s = flipper_format_get_raw_stream(ff);
    stream_clean(s);
    stream_write_cstring(s, sub_text);
    stream_rewind(s);

    const size_t n = encode_from_format(ff, protocol, buf, cap);
    flipper_format_free(ff);
    return n;
}

size_t flipper_subghz_file_pulses(const char *path, int32_t *buf, size_t cap)
{
    if (!path || !buf || cap == 0) {
        return 0;
    }

    flipper_subghz_file_info_t info;
    if (!flipper_subghz_file_info(path, &info)) {
        return 0;
    }

    if (strcmp(info.protocol, "RAW") == 0) {
        FlipperFormat *ff = flipper_format_file_alloc(flipper_storage_record());
        size_t n = 0;
        if (flipper_format_file_open_existing(ff, path)) {
            n = read_raw_pulses(ff, buf, cap);
        }
        flipper_format_free(ff);
        return n;
    }
    return encode_protocol(info.protocol, path, buf, cap);
}
