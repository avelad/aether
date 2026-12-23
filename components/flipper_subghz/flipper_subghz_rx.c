/* The receive worker: drain the captured edges, feed every decoder, report what
 * any of them recognises. See docs/apps/SUBGHZ.md.
 *
 * WHY THIS IS OURS AND NOT UPSTREAM'S. Flipper's subghz_worker.c + receiver.c
 * do the same job in ~270 lines, but between them they pull in SubGhzEnvironment
 * (the Keeloq manufacturer keystore, which needs AES and a file on the card)
 * and M*LIB containers. What they actually do for us is a stream buffer and a
 * for-loop over the registry, both of which are right here, and stopping short
 * of the keystore is what keeps this port's first phase free of flipper_format
 * and storage. The PROTOCOLS -- the part nobody should rewrite -- are theirs,
 * verbatim, and are reached through the same SubGhzProtocolDecoder vtable their
 * own receiver uses.
 *
 * ONE TASK OWNS THE DECODERS. The RMT ISR only copies symbols into a stream
 * buffer (flipper_subghz_rmt.c); everything here runs at task level, because a
 * decoder is a state machine with a few hundred bytes of state and no business
 * in an interrupt.
 *
 * THE FRAME. Every run is also appended to a rolling frame, which resets at each
 * silence. When a decoder fires, the frame IS the timing list that produced it,
 * so a recognised signal can still be saved and replayed verbatim -- which is
 * what makes this phase useful before a single encoder is wired up. */
#include "flipper_subghz.h"

#include <string.h>

#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "sdkconfig.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "furi.h"

#include <lib/subghz/protocols/base.h>
#include <lib/subghz/registry.h>

#if FLIPPER_SUBGHZ_HAS_CC1101
#include "hal/flipper_subghz_chip.h"
#include "hal/flipper_subghz_rmt.h"
#endif

static const char *TAG = "subghz_rx";

/* The GDO0 pin, which on this board is a real SoC GPIO (the fact the whole port
 * rests on -- see docs/apps/SUBGHZ.md): 25 on V1, 30 on V2. Kept here rather than read from the LILYGO header so this file
 * stays free of C++ driver includes; board_subghz asserts the two agree. */
#if defined(CONFIG_LILYGO_DEVICE_DRIVER_DEVICE_VERSION_V2)
#define SUBGHZ_GDO0_GPIO 30
#else
#define SUBGHZ_GDO0_GPIO 25
#endif

/* A parcel from a remote is a few hundred runs; 4096 holds the longest thing
 * any of the vendored protocols describes, with room for the repeats. */
#define FRAME_MAX 4096
/* How many symbols the worker lifts out of the ring at a time. */
#define DRAIN_CHUNK 64

extern const SubGhzProtocolRegistry subghz_protocol_registry;

typedef struct {
    const SubGhzProtocol *protocol;
    void *decoder; /* the protocol's own instance; base is its first member */
} decoder_slot_t;

static decoder_slot_t *s_slots;
static size_t s_slot_count;
static TaskHandle_t s_task;
static volatile bool s_stop;

static flipper_subghz_decoded_cb s_on_decoded;
static flipper_subghz_pulse_cb s_on_pulse;
static void *s_ctx;

static int32_t *s_frame;
static size_t s_frame_len;

/* flipper_subghz_rx_start_pulses(): every run straight to on_pulse, as the
 * RMT timed it -- no decoders and no glitch filter, whose 60 us would eat the
 * 50 us half-bits of a 20 kbaud FSK signal. */
static bool s_raw;

/* What the chip is tuned to, so a decode can be serialised into a `.sub` that
 * says where it was heard. Set by the board when it starts us. */
static uint32_t s_frequency;
static uint8_t s_preset;

void flipper_subghz_rx_set_radio(uint32_t frequency, uint8_t preset)
{
    s_frequency = frequency;
    s_preset = preset;
}

/* The worker's RSSI cache: one SPI read every RSSI_PERIOD_MS, which is the
 * only place the chip is read while receiving. */
#define RSSI_PERIOD_MS 20
static volatile float s_rssi = -127.0f;

float flipper_subghz_rx_cached_rssi(void)
{
    return s_rssi;
}

/* THE GLITCH FILTER, and why a raw capture needs one.
 *
 * In OOK the CC1101's data slicer has no squelch: with no carrier it slices
 * noise and GDO0 chatters continuously. Measured on this board, a recording
 * with nothing transmitting filled thousands of runs in seconds -- and those
 * runs were also being fed to every decoder, so a real frame arrived
 * interleaved with rubbish and no state machine ever completed.
 *
 * Upstream solves it the same way (subghz_worker.c's "prolong"): a run too
 * short to belong to any protocol is not dropped, which would corrupt the
 * sequence, but ABSORBED into the run before it. The threshold is not a guess
 * -- the shortest symbol in any protocol this build registers is a couple of
 * hundred microseconds, so nothing at 60 us can be signal. */
#define MIN_RUN_US 60

static bool s_pend_valid;
static bool s_pend_level;
static uint32_t s_pend_dur;

static void decoders_free(void)
{
    if (!s_slots) {
        return;
    }
    for (size_t i = 0; i < s_slot_count; i++) {
        if (s_slots[i].decoder) {
            s_slots[i].protocol->decoder->free(s_slots[i].decoder);
        }
    }
    free(s_slots);
    s_slots = NULL;
    s_slot_count = 0;
}

/* Every decoder reports through here; `base` is the instance we allocated. */
static void on_decoder_hit(SubGhzProtocolDecoderBase *base, void *context)
{
    (void)context;
    if (!s_on_decoded || !base || !base->protocol) {
        return;
    }

    flipper_subghz_decoded_t out = {0};
    out.protocol = base->protocol->name;
    out.hash = base->protocol->decoder->get_hash_data(base);
    out.rolling = flipper_subghz_protocol_is_rolling(out.protocol);
    /* Serialise NOW: see the header. The frequency and preset are the ones the
     * chip is on, which the board set and this layer is told. */
    flipper_subghz_serialize_decoded(base, s_frequency, s_preset, out.sub, sizeof(out.sub));

    /* The protocol's own rendering. Each lays its fields out differently, so
     * this string is the honest representation of what was decoded -- the same
     * one upstream's UI shows. */
    FuriString *text = furi_string_alloc();
    base->protocol->decoder->get_string(base, text);
    const char *cstr = furi_string_get_cstr(text);
    strncpy(out.text, cstr ? cstr : "", sizeof(out.text) - 1);
    furi_string_free(text);

    s_on_decoded(&out, s_frame, s_frame_len, s_ctx);
}

static bool decoders_alloc(void)
{
    const size_t count = subghz_protocol_registry_count(&subghz_protocol_registry);
    s_slots = calloc(count, sizeof(decoder_slot_t));
    if (!s_slots) {
        return false;
    }

    for (size_t i = 0; i < count; i++) {
        const SubGhzProtocol *p = subghz_protocol_registry_get_by_index(&subghz_protocol_registry, i);
        if (!p || !p->decoder || !p->decoder->alloc) {
            continue;
        }
        if (!(p->flag & SubGhzProtocolFlag_Decodable)) {
            continue;
        }

        /* NULL environment: the registry in flipper_subghz_protocol_defs.c
         * carries only protocols that never look at it. The day Keeloq joins
         * them, it arrives with a keystore and this is where that goes. */
        void *d = p->decoder->alloc(NULL);
        if (!d) {
            continue;
        }
        subghz_protocol_decoder_base_set_decoder_callback(
            (SubGhzProtocolDecoderBase *)d, on_decoder_hit, NULL);
        /* Upstream's receiver resets every decoder before the first symbol
         * reaches it, and some of them only establish their starting state
         * here rather than in alloc. */
        if (p->decoder->reset) {
            p->decoder->reset(d);
        }
        s_slots[s_slot_count].protocol = p;
        s_slots[s_slot_count].decoder = d;
        s_slot_count++;
    }
    ESP_LOGI(TAG, "%u decoders armed", (unsigned)s_slot_count);
    return s_slot_count > 0;
}

static void feed_all(bool level, uint32_t duration_us)
{
    /* The frame first: a decoder that fires inside this call must see the run
     * that completed it already recorded. */
    if (s_frame && s_frame_len < FRAME_MAX) {
        s_frame[s_frame_len++] = level ? (int32_t)duration_us : -(int32_t)duration_us;
    }
    if (s_on_pulse) {
        s_on_pulse(level ? (int32_t)duration_us : -(int32_t)duration_us, s_ctx);
    }

    for (size_t i = 0; i < s_slot_count; i++) {
        s_slots[i].protocol->decoder->feed(s_slots[i].decoder, level, duration_us);
    }
}

/* Every run reaches the decoders and the recorder through here. */
static void filter_feed(bool level, uint32_t duration_us)
{
    if (!s_pend_valid) {
        s_pend_valid = true;
        s_pend_level = level;
        s_pend_dur = duration_us;
        return;
    }
    /* Too short to be a symbol, or the same level twice because the run
     * between them was absorbed: both mean "still the same run". */
    if (duration_us < MIN_RUN_US || level == s_pend_level) {
        s_pend_dur += duration_us;
        return;
    }
    feed_all(s_pend_level, s_pend_dur);
    s_pend_level = level;
    s_pend_dur = duration_us;
}

static void filter_flush(void)
{
    if (s_pend_valid) {
        feed_all(s_pend_level, s_pend_dur);
    }
    s_pend_valid = false;
    s_pend_dur = 0;
}

/* --- an external source of runs -------------------------------------------
 *
 * A radio with no demodulated-bit pin for the RMT to time -- the LR2021,
 * sliced from its I/Q stream in board.cpp -- hands its runs in here instead.
 * Everything after the source is the same: the glitch filter, the frame, the
 * decoders, the callbacks. A single-producer ring: the producer is the stream
 * on core 1 and must never wait, so a full ring drops and counts. */
#define EXT_RING 4096
EXT_RAM_BSS_ATTR static int32_t s_ext_ring[EXT_RING];
static volatile uint32_t s_ext_head, s_ext_tail, s_ext_dropped;
static bool s_external;
/* A low run at least this long ends a frame, as the RMT's synthesised
 * end-of-transmission silence does. */
#define EXT_GAP_US 10000

void flipper_subghz_rx_push(int32_t run)
{
    const uint32_t h = s_ext_head;
    if (h - s_ext_tail >= EXT_RING) {
        s_ext_dropped = s_ext_dropped + 1;
        return;
    }
    s_ext_ring[h % EXT_RING] = run;
    s_ext_head = h + 1;
}

void flipper_subghz_rx_set_rssi(float dbm)
{
    s_rssi = dbm;
}

static void rx_ext_task(void *arg)
{
    (void)arg;
    while (!s_stop) {
        if (s_ext_tail == s_ext_head) {
            vTaskDelay(pdMS_TO_TICKS(2));
            continue;
        }
        while (s_ext_tail != s_ext_head && !s_stop) {
            const int32_t run = s_ext_ring[s_ext_tail % EXT_RING];
            s_ext_tail = s_ext_tail + 1;
            if (!run) {
                continue;
            }
            if (run <= -EXT_GAP_US) {
                filter_flush();
                feed_all(false, (uint32_t)(-(int64_t)run));
                s_frame_len = 0;
                continue;
            }
            filter_feed(run > 0, run > 0 ? (uint32_t)run : (uint32_t)(-(int64_t)run));
        }
    }
    s_task = NULL;
    vTaskDelete(NULL);
}

bool flipper_subghz_rx_start_external(
    flipper_subghz_decoded_cb on_decoded, flipper_subghz_pulse_cb on_pulse, void *ctx)
{
    if (s_task) {
        return true;
    }
    s_on_decoded = on_decoded;
    s_on_pulse = on_pulse;
    s_ctx = ctx;
    s_frame = heap_caps_malloc(FRAME_MAX * sizeof(int32_t), MALLOC_CAP_SPIRAM);
    if (!s_frame) {
        s_frame = malloc(FRAME_MAX * sizeof(int32_t));
    }
    s_frame_len = 0;
    s_external = true;
    s_ext_head = s_ext_tail = s_ext_dropped = 0;
    if (!decoders_alloc()) {
        ESP_LOGE(TAG, "no decoders");
        flipper_subghz_rx_stop();
        return false;
    }
    s_pend_valid = false;
    s_rssi = -127.0f;
    s_stop = false;
    /* The same priority as the RMT worker: it drains a ring, it meets no
     * radio deadline itself. */
    if (xTaskCreate(rx_ext_task, "subghz_rx", 6144, NULL, 6, &s_task) != pdPASS) {
        s_task = NULL;
        flipper_subghz_rx_stop();
        return false;
    }
    return true;
}

#if FLIPPER_SUBGHZ_HAS_CC1101
static void rx_task(void *arg)
{
    (void)arg;
    rmt_symbol_word_t chunk[DRAIN_CHUNK];
    TickType_t next_rssi = 0;

    while (!s_stop) {
        if (xTaskGetTickCount() >= next_rssi) {
            s_rssi = flipper_subghz_chip_rssi();
            next_rssi = xTaskGetTickCount() + pdMS_TO_TICKS(RSSI_PERIOD_MS);
        }
        const size_t n = flipper_subghz_rmt_rx_read(chunk, DRAIN_CHUNK, 100);
        if (s_raw) {
            for (size_t i = 0; i < n && s_on_pulse; i++) {
                if (chunk[i].duration0 == 0) {
                    s_on_pulse(-(int32_t)flipper_subghz_rmt_gap_us(), s_ctx);
                    continue;
                }
                s_on_pulse(chunk[i].level0 ? (int32_t)chunk[i].duration0 : -(int32_t)chunk[i].duration0, s_ctx);
                if (chunk[i].duration1 != 0) {
                    s_on_pulse(chunk[i].level1 ? (int32_t)chunk[i].duration1 : -(int32_t)chunk[i].duration1,
                        s_ctx);
                }
            }
            continue;
        }
        for (size_t i = 0; i < n && !s_stop; i++) {
            if (chunk[i].duration0 == 0) {
                /* The synthesised end-of-transmission silence. Flush whatever
                 * run the filter was still holding, hand the gap over as one
                 * long low run -- the decoders' reset condition -- and start a
                 * new frame. */
                filter_flush();
                feed_all(false, flipper_subghz_rmt_gap_us());
                s_frame_len = 0;
                continue;
            }
            filter_feed(chunk[i].level0 != 0, chunk[i].duration0);
            if (chunk[i].duration1 != 0) {
                filter_feed(chunk[i].level1 != 0, chunk[i].duration1);
            }
        }
    }

    s_task = NULL;
    vTaskDelete(NULL);
}

bool flipper_subghz_rx_start(
    flipper_subghz_decoded_cb on_decoded, flipper_subghz_pulse_cb on_pulse, void *ctx)
{
    if (s_task) {
        return true;
    }
    if (!flipper_subghz_chip_is_connected()) {
        return false;
    }

    s_on_decoded = on_decoded;
    s_on_pulse = on_pulse;
    s_ctx = ctx;

    /* The frame is kilobytes and lives for as long as the app is receiving;
     * PSRAM, like every other buffer of this size in the OS. */
    s_frame = heap_caps_malloc(FRAME_MAX * sizeof(int32_t), MALLOC_CAP_SPIRAM);
    if (!s_frame) {
        s_frame = malloc(FRAME_MAX * sizeof(int32_t));
    }
    s_frame_len = 0;

    if (!decoders_alloc()) {
        ESP_LOGE(TAG, "no decoders");
        flipper_subghz_rx_stop();
        return false;
    }
    if (!flipper_subghz_rmt_rx_start(SUBGHZ_GDO0_GPIO)) {
        flipper_subghz_rx_stop();
        return false;
    }
    flipper_subghz_chip_rx();

    s_pend_valid = false;
    s_rssi = -127.0f;
    s_stop = false;
    /* Above the UI, below the NFC worker: it must not miss the ring, but it is
     * draining a buffer, not meeting a radio deadline. */
    if (xTaskCreate(rx_task, "subghz_rx", 6144, NULL, 6, &s_task) != pdPASS) {
        s_task = NULL;
        flipper_subghz_rx_stop();
        return false;
    }
    return true;
}

bool flipper_subghz_rx_start_pulses(flipper_subghz_pulse_cb on_pulse, void *ctx)
{
    if (s_task || !on_pulse || !flipper_subghz_chip_is_connected()) {
        return false;
    }
    s_on_decoded = NULL;
    s_on_pulse = on_pulse;
    s_ctx = ctx;
    s_raw = true;
    if (!flipper_subghz_rmt_rx_start(SUBGHZ_GDO0_GPIO)) {
        flipper_subghz_rx_stop();
        return false;
    }
    flipper_subghz_chip_rx();
    s_rssi = -127.0f;
    s_stop = false;
    if (xTaskCreate(rx_task, "subghz_rx", 6144, NULL, 6, &s_task) != pdPASS) {
        s_task = NULL;
        flipper_subghz_rx_stop();
        return false;
    }
    return true;
}

#else
bool flipper_subghz_rx_start(
    flipper_subghz_decoded_cb on_decoded, flipper_subghz_pulse_cb on_pulse, void *ctx)
{
    (void)on_decoded;
    (void)on_pulse;
    (void)ctx;
    return false;
}

bool flipper_subghz_rx_start_pulses(flipper_subghz_pulse_cb on_pulse, void *ctx)
{
    (void)on_pulse;
    (void)ctx;
    return false;
}
#endif

void flipper_subghz_rx_stop(void)
{
    s_stop = true;
    /* The task's longest wait is the 100 ms drain timeout. */
    for (int i = 0; i < 20 && s_task; i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }

#if FLIPPER_SUBGHZ_HAS_CC1101
    if (!s_external) {
        flipper_subghz_rmt_rx_stop();
        flipper_subghz_chip_idle();
    }
#endif
    s_external = false;
    s_raw = false;
    decoders_free();

    free(s_frame);
    s_frame = NULL;
    s_frame_len = 0;
    s_pend_valid = false;
    s_rssi = -127.0f;
    s_on_decoded = NULL;
    s_on_pulse = NULL;
    s_ctx = NULL;
}

uint32_t flipper_subghz_rx_dropped(void)
{
#if FLIPPER_SUBGHZ_HAS_CC1101
    return s_external ? s_ext_dropped : flipper_subghz_rmt_rx_dropped();
#else
    return s_ext_dropped;
#endif
}

bool flipper_subghz_tx_raw(const int32_t *pulses, size_t count)
{
#if FLIPPER_SUBGHZ_HAS_CC1101
    if (s_task) {
        return false; /* one radio, one direction */
    }
    if (!flipper_subghz_chip_is_connected()) {
        return false;
    }

    flipper_subghz_chip_tx();
    const bool ok = flipper_subghz_rmt_tx(SUBGHZ_GDO0_GPIO, pulses, count);
    flipper_subghz_chip_idle();
    return ok;
#else
    (void)pulses;
    (void)count;
    return false;
#endif
}
