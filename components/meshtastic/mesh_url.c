#include "mesh_url.h"

#include <string.h>

#include "mesh_presets.h"
#include "mesh_proto.h"

/* base64url: the standard alphabet with - and _ in place of + and /, and no
 * padding. Meshtastic's own links are written this way, but plenty of tools
 * paste the padded standard form, so DECODING accepts both and encoding emits
 * the unpadded url-safe one. */
static const char B64U[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

static int b64u_value(char c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '-' || c == '+') return 62;
    if (c == '_' || c == '/') return 63;
    return -1;
}

static int b64u_decode(const char *s, uint8_t *out, size_t cap)
{
    uint32_t acc = 0;
    int bits = 0;
    size_t o = 0;
    for (; *s; s++) {
        if (*s == '=') continue;
        const int v = b64u_value(*s);
        if (v < 0) return -1;
        acc = (acc << 6) | (uint32_t)v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            if (o >= cap) return -1;
            out[o++] = (uint8_t)((acc >> bits) & 0xFF);
        }
    }
    return (int)o;
}

static size_t b64u_encode(const uint8_t *in, size_t n, char *out, size_t cap)
{
    const size_t need = (n * 8 + 5) / 6;
    if (need + 1 > cap) return 0;
    size_t o = 0;
    uint32_t acc = 0;
    int bits = 0;
    for (size_t i = 0; i < n; i++) {
        acc = (acc << 8) | in[i];
        bits += 8;
        while (bits >= 6) {
            bits -= 6;
            out[o++] = B64U[(acc >> bits) & 0x3F];
        }
    }
    if (bits > 0) out[o++] = B64U[(acc << (6 - bits)) & 0x3F];
    out[o] = '\0';
    return o;
}

/* --- ModemPreset enum <-> our table ---
 *
 * config.proto v2.7.26. LONG_SLOW (1) and VERY_LONG_SLOW (2) are marked
 * deprecated upstream; LONG_SLOW still has a case in modemPresetToParams(), so a
 * link carrying it still means something and is mapped. The 500 kHz presets are
 * mapped too, so a link built on one can be RECOGNISED and then refused with a
 * reason, rather than silently misread. */
static const struct { uint32_t id; const char *name; } PRESET_ENUM[] = {
    {0,  "LongFast"},
    {1,  "LongSlow"},        /* deprecated upstream, still decodable */
    {3,  "MediumSlow"},
    {4,  "MediumFast"},
    {5,  "ShortSlow"},
    {6,  "ShortFast"},
    {7,  "LongMod"},
    {8,  "ShortTurbo"},      /* 500 kHz — not in our table; see below */
    {9,  "LongTurbo"},       /* 500 kHz — not in our table */
};
#define PRESET_ENUM_COUNT ((int)(sizeof PRESET_ENUM / sizeof *PRESET_ENUM))

uint32_t mesh_url_bandwidth_hz(uint32_t code)
{
    /* bwCodeToKHz(), MeshRadio.h v2.7.26.54e0d8d. The six special cases are the
     * fractional bandwidths, which cannot be written as an integer kHz -- that
     * is the whole reason a code exists rather than a number. */
    switch (code) {
        case 0:    return 0;
        case 31:   return 31250;
        case 62:   return 62500;
        case 200:  return 203125;
        case 400:  return 406250;
        case 800:  return 812500;
        case 1600: return 1625000;
        default:   return code * 1000u;   /* a plain kHz value */
    }
}

const char *mesh_url_preset_name(uint32_t modem_preset)
{
    for (int i = 0; i < PRESET_ENUM_COUNT; i++) {
        if (PRESET_ENUM[i].id != modem_preset) continue;
        /* Only claim a preset we can actually run. ShortTurbo and LongTurbo are
         * 500 kHz and cannot fit EU868's 250 kHz span, so NULL is the truthful
         * answer and the caller says why. */
        return mesh_preset_by_name(PRESET_ENUM[i].name) ? PRESET_ENUM[i].name : NULL;
    }
    return NULL;
}

static uint32_t preset_enum_of(const char *name)
{
    for (int i = 0; i < PRESET_ENUM_COUNT; i++) {
        if (strcmp(PRESET_ENUM[i].name, name) == 0) return PRESET_ENUM[i].id;
    }
    return 0;   /* LONG_FAST, which is also the firmware's fallback */
}

/* --- decode --- */

static bool parse_channel(const uint8_t *buf, size_t len, mesh_channel_t *ch)
{
    memset(ch, 0, sizeof *ch);

    mesh_pb_reader_t r;
    mesh_pb_reader_init(&r, buf, len);
    uint32_t f;
    uint8_t w;
    while (mesh_pb_tag(&r, &f, &w)) {
        const uint8_t *p;
        size_t n;
        uint64_t v;
        switch (f) {
            case 2:                                     /* psk */
                if (w != MESH_PB_BYTES || !mesh_pb_bytes(&r, &p, &n)) return false;
                if (n > MESH_KEY_MAX) return false;
                memcpy(ch->psk, p, n);
                ch->psk_len = n;
                break;
            case 3:                                     /* name */
                if (w != MESH_PB_BYTES || !mesh_pb_bytes(&r, &p, &n)) return false;
                if (n >= MESH_CHANNEL_NAME_MAX) return false;
                memcpy(ch->name, p, n);
                ch->name[n] = '\0';
                break;
            case 4:                                     /* id */
                if (w != MESH_PB_I32) return false;
                { uint32_t id; if (!mesh_pb_fixed32(&r, &id)) return false; }
                break;
            case 5: case 6:                             /* uplink/downlink: MQTT */
                if (w != MESH_PB_VARINT || !mesh_pb_varint(&r, &v)) return false;
                break;
            default:
                if (!mesh_pb_skip(&r, w)) return false;
                break;
        }
    }
    if (!mesh_pb_ok(&r)) return false;

    ch->enabled = true;
    return true;
}

static bool parse_lora(const uint8_t *buf, size_t len, mesh_url_t *out)
{
    mesh_pb_reader_t r;
    mesh_pb_reader_init(&r, buf, len);
    uint32_t f;
    uint8_t w;
    while (mesh_pb_tag(&r, &f, &w)) {
        uint64_t v;
        uint32_t f32;
        switch (f) {
            case 1: case 2: case 3: case 4: case 5: case 7: case 8: case 11:
                if (w != MESH_PB_VARINT || !mesh_pb_varint(&r, &v)) return false;
                if (f == 1)       out->use_preset = (v != 0);
                else if (f == 2)  out->modem_preset = (uint32_t)v;
                else if (f == 3)  out->bandwidth_code = (uint32_t)v;
                else if (f == 4)  out->spread_factor = (uint8_t)v;
                else if (f == 5)  out->coding_rate = (uint8_t)v;
                else if (f == 7)  out->region = (uint32_t)v;
                else if (f == 8)  out->hop_limit = (uint8_t)v;
                else              out->slot = (uint8_t)v;
                break;
            case 14:                                    /* override_frequency */
                if (w != MESH_PB_I32 || !mesh_pb_fixed32(&r, &f32)) return false;
                memcpy(&out->override_freq_mhz, &f32, sizeof f32);
                break;
            default:
                if (!mesh_pb_skip(&r, w)) return false;
                break;
        }
    }
    if (!mesh_pb_ok(&r)) return false;
    out->has_lora = true;
    return true;
}

bool mesh_url_decode(const char *url, mesh_url_t *out)
{
    if (url == NULL || out == NULL) return false;
    memset(out, 0, sizeof *out);

    /* A QR sometimes carries the whole link and sometimes just the fragment.
     * Both mean the same thing, so both are accepted; anything with a '#' is
     * taken from after it. */
    const char *frag = strchr(url, '#');
    frag = frag ? frag + 1 : url;
    if (*frag == '\0') return false;
    if (strlen(frag) > MESH_URL_MAX) return false;

    /* "?add=true" may sit inside the fragment, after the payload, or as an
     * ordinary query before it — MeshtasticChannelURL.swift accepts both, so a
     * link from either place has to work here. Look at the whole string for the
     * flag, and cut the payload at the first '?'. */
    out->add_only = strstr(url, "add=true") != NULL;

    char payload[MESH_URL_MAX + 1];
    size_t plen = 0;
    for (const char *p = frag; *p && *p != '?' && plen < MESH_URL_MAX; p++) {
        payload[plen++] = *p;
    }
    payload[plen] = '\0';
    if (plen == 0) return false;

    uint8_t blob[384];
    const int n = b64u_decode(payload, blob, sizeof blob);
    if (n <= 0) return false;

    mesh_pb_reader_t r;
    mesh_pb_reader_init(&r, blob, (size_t)n);
    uint32_t f;
    uint8_t w;
    while (mesh_pb_tag(&r, &f, &w)) {
        const uint8_t *p;
        size_t len;
        if (f == 1) {                                   /* a channel */
            if (w != MESH_PB_BYTES || !mesh_pb_bytes(&r, &p, &len)) return false;
            /* More channels than there are slots is not something to truncate
             * quietly: the sender's list would be silently cut. */
            if (out->channel_count >= MESH_CHANNEL_SLOTS) return false;
            if (!parse_channel(p, len, &out->channels[out->channel_count])) return false;
            out->channel_count++;
        } else if (f == 2) {                            /* the LoRa config */
            if (w != MESH_PB_BYTES || !mesh_pb_bytes(&r, &p, &len)) return false;
            if (!parse_lora(p, len, out)) return false;
        } else if (!mesh_pb_skip(&r, w)) {
            return false;
        }
    }
    if (!mesh_pb_ok(&r)) return false;
    if (out->channel_count == 0) return false;          /* a set with no channels */

    /* Derive each channel's key and hash. The preset name matters: a channel
     * whose name is empty hashes the preset's, so it has to be the SENDER's
     * preset, not ours. */
    const char *preset = out->has_lora && out->use_preset
                             ? mesh_url_preset_name(out->modem_preset) : NULL;
    for (int i = 0; i < out->channel_count; i++) {
        out->channels[i].preset_name = preset;
        mesh_channel_prepare(&out->channels[i]);
    }
    return true;
}

/* --- encode --- */

size_t mesh_url_encode(const mesh_config_t *cfg, bool add_only, char *out, size_t cap)
{
    if (cfg == NULL || out == NULL) return 0;

    uint8_t blob[384];
    mesh_pb_writer_t w;
    mesh_pb_writer_init(&w, blob, sizeof blob);

    for (int i = 0; i < MESH_CHANNEL_SLOTS; i++) {
        const mesh_channel_t *c = &cfg->channels[i];
        if (!c->enabled) continue;

        /* A submessage is written to a scratch buffer and then put as bytes:
         * protobuf length-prefixes nested messages, so the length has to be
         * known before the tag is written. */
        uint8_t sub[64];
        mesh_pb_writer_t sw;
        mesh_pb_writer_init(&sw, sub, sizeof sub);
        if (c->psk_len) mesh_pb_put_bytes(&sw, 2, c->psk, c->psk_len);
        if (c->name[0]) mesh_pb_put_bytes(&sw, 3, (const uint8_t *)c->name,
                                          strlen(c->name));
        if (!mesh_pb_writer_ok(&sw)) return 0;
        mesh_pb_put_bytes(&w, 1, sub, sw.len);
    }

    /* The LoRa config goes in ONLY when this link replaces the receiver's
     * configuration. In add mode its absence is the promise: their radio
     * settings are not ours to change. Meshtastic-Apple's own test asserts
     * hasLoraConfig is false for an add link. */
    if (!add_only) {
        uint8_t lora[64];
        mesh_pb_writer_t lw;
        mesh_pb_writer_init(&lw, lora, sizeof lora);
        mesh_pb_put_varint(&lw, 1, 1);                      /* use_preset */
        const uint32_t pe = preset_enum_of(cfg->preset);
        if (pe) mesh_pb_put_varint(&lw, 2, pe);             /* modem_preset */
        mesh_pb_put_varint(&lw, 7, 3);                      /* region EU_868 */
        if (cfg->hop_limit) mesh_pb_put_varint(&lw, 8, cfg->hop_limit);
        if (cfg->slot) mesh_pb_put_varint(&lw, 11, cfg->slot);  /* channel_num */
        if (!mesh_pb_writer_ok(&lw)) return 0;
        mesh_pb_put_bytes(&w, 2, lora, lw.len);
    }

    if (!mesh_pb_writer_ok(&w)) return 0;

    const size_t plen = strlen(MESH_URL_PREFIX);
    if (plen + 1 > cap) return 0;
    memcpy(out, MESH_URL_PREFIX, plen);
    const size_t n = b64u_encode(blob, w.len, out + plen, cap - plen);
    if (n == 0) return 0;                                   /* never truncate */

    size_t total = plen + n;
    if (add_only) {
        const char *q = "?add=true";
        const size_t qn = strlen(q);
        if (total + qn + 1 > cap) return 0;
        memcpy(out + total, q, qn + 1);
        total += qn;
    }
    return total;
}
