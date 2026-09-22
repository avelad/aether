/* Sub-GHz on the CC1101: power, the antenna path, and a plain-C surface for the
 * app. The radio itself is components/flipper_subghz (Flipper Zero's ported
 * stack); this file is what stands between it and the hardware it rides.
 *
 * THE CHIP IS ON THE KEYBOARD ACCESSORY, like the NFC reader, so everything
 * here is gated on it and nothing is powered until the app asks.
 *
 * THREE THINGS ONLY THIS LAYER KNOWS:
 *
 * 1. THE RAIL. The T-Mix-RF module hangs off the XL9555's IO0. Waking the
 *    accessory turns it on; the CC1101 itself is left asleep by the driver's
 *    InitCc1101, so it takes an explicit Wakeup to answer at all.
 * 2. THE ANTENNA. Two more expander bits pick one of three filtered paths --
 *    315, 434 or 868/915 MHz. Nothing else in the system moves them, and a
 *    frequency set without moving them is a frequency listened for through the
 *    wrong filter. board_subghz_start() derives the path from the frequency; an
 *    app cannot get this wrong because it is never asked.
 * 3. THE SPI DEVICE IS LILYGO'S. `chip().cc1101` owns the device handle on the
 *    shared bus, and DeinitCc1101 would tear it down under Flipper's driver --
 *    the exact trap the NFC port hit (docs/FLIPPER-NFC-PORT.md). So this file
 *    wakes that object and leaves it alive; stopping means idling the chip and
 *    sleeping it, never deinit.
 */
#include "board.h"
#include "sdkconfig.h"

/* The accessory, and therefore the radio, exists on the V1 base board only.
 * Derived from the same CONFIGs as board_nfc.cpp, and for the same reason: a
 * plain device test would try to compile against a driver member V2 does not
 * have. */
#if defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4) && \
    !defined(CONFIG_LILYGO_DEVICE_DRIVER_DEVICE_VERSION_V2)
#define BOARD_IS_BASE 1
#else
#define BOARD_IS_BASE 0
#endif

#if BOARD_IS_BASE

#include <stdio.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "lilygo_device_driver.h"

extern "C" {
#include "flipper_subghz.h"
}

using Driver = lilygo_device_driver::TDisplayP4Driver;

static const char *TAG = "board_subghz";

/* The GDO0 the RMT capture attaches to. flipper_subghz carries the same number
 * (it has no business including a C++ driver header); this assert is what keeps
 * the two from drifting apart silently. */
static_assert(
    lilygo_device_driver::t_display_p4::keyboard_expansion::gpio::t_mix_rf::cc1101::kGdo0 == 25,
    "GDO0 moved: update SUBGHZ_GDO0_GPIO in components/flipper_subghz/flipper_subghz_rx.c");

/* How many decoded signals are kept for the app to collect. The app drains this
 * on its own timer; a ring rather than a queue so a burst of repeats from a
 * held-down remote cannot push out the older, more interesting ones. */
#define SIGNALS_MAX 16
/* A raw recording. At 1 us resolution a five-second press of a chatty remote is
 * a few thousand runs; 16k covers anything worth replaying, at 64 KB in PSRAM. */
#define RECORD_MAX 16384

static SemaphoreHandle_t s_mutex;
static bool s_running;
static uint32_t s_frequency;
static uint8_t s_preset;

/* PSRAM, like every buffer of this size in the OS: sixteen signals at 240-odd
 * bytes each is ~4 KB, and internal .bss is what the boot DMA pool competes
 * for (CLAUDE.md's landmine, met in person on this app's first flash). */
EXT_RAM_BSS_ATTR static board_subghz_signal_t s_signals[SIGNALS_MAX];
/* The timestamps behind s_signals[].age_ms, in the board's own clock. */
static uint32_t s_signal_when[SIGNALS_MAX];
static uint8_t s_signal_count;

/* The timings behind the newest decoded signal, so "save" and "send" mean the
 * same bytes whether the signal was recognised or not. */
static int32_t *s_last_pulses;
static size_t s_last_pulse_count;

static bool s_recording;
static int32_t *s_record;
static size_t s_record_len;
/* The noise floor the recorder gates against, tracked while recording. The
 * CC1101's OOK slicer has no squelch -- with no carrier it slices noise and
 * chatters continuously -- so recording every run it reports fills the buffer
 * with rubbish that replays as nothing. Measured on this board: thousands of
 * runs in seconds with nothing transmitting. The worker's RSSI cache is the
 * honest test for "is there a carrier", and the floor is learned rather than
 * assumed, because it moves with the band, the antenna and the room. */
#define SQUELCH_MARGIN_DB 8.0f
static float s_noise_floor;

/* strncpy of a string exactly as long as the field warns under -Werror
 * (stringop-truncation) and, worse, would leave it unterminated. Truncating on
 * purpose is what we want here -- a decoder's rendering is free text -- so say
 * so explicitly. */
static void copy_str(char *dst, size_t cap, const char *src)
{
    if (!dst || cap == 0) return;
    const size_t n = src ? strnlen(src, cap - 1) : 0;
    if (n) memcpy(dst, src, n);
    dst[n] = '\0';
}

static bool lock(uint32_t ms = 100)
{
    return s_mutex && xSemaphoreTake(s_mutex, pdMS_TO_TICKS(ms)) == pdTRUE;
}

static void unlock(void) { if (s_mutex) xSemaphoreGive(s_mutex); }

/* Which of the three filtered antenna paths a frequency belongs on. The bands
 * are the module's, not a convention: 315, 434 and 868/915. Anything between
 * them goes to the nearest, because a filter's edge is a loss and a wrong
 * branch is a wall. */
static Driver::Cc1101RfSwitch switch_for(uint32_t hz)
{
    if (hz < 390000000u) return Driver::Cc1101RfSwitch::k315Mhz;
    if (hz < 700000000u) return Driver::Cc1101RfSwitch::k434Mhz;
    return Driver::Cc1101RfSwitch::k868_915Mhz;
}

static void on_decoded(const flipper_subghz_decoded_t *d, const int32_t *pulses,
                       size_t count, void *ctx)
{
    (void)ctx;
    if (!lock()) return;

    /* A held remote repeats the same parcel several times a second. The
     * decoder's own hash is what upstream dedupes on, and it is per protocol,
     * so the pair (protocol, hash) is the identity of a signal. */
    for (uint8_t i = 0; i < s_signal_count; i++) {
        if (s_signals[i].hash == d->hash &&
            strcmp(s_signals[i].protocol, d->protocol ? d->protocol : "") == 0) {
            s_signals[i].count++;
            s_signal_when[i] = (uint32_t)(esp_timer_get_time() / 1000);
            unlock();
            return;
        }
    }

    if (s_signal_count == SIGNALS_MAX) {
        memmove(&s_signals[0], &s_signals[1], sizeof(s_signals[0]) * (SIGNALS_MAX - 1));
        memmove(&s_signal_when[0], &s_signal_when[1],
                sizeof(s_signal_when[0]) * (SIGNALS_MAX - 1));
        s_signal_count--;
    }

    board_subghz_signal_t *s = &s_signals[s_signal_count++];
    memset(s, 0, sizeof(*s));
    copy_str(s->protocol, sizeof(s->protocol), d->protocol);
    copy_str(s->text, sizeof(s->text), d->text);
    copy_str(s->sub, sizeof(s->sub), d->sub);
    s->hash = d->hash;
    s->rolling = d->rolling;
    s->frequency = s_frequency;
    s->preset = s_preset;
    s->count = 1;
    s_signal_when[s_signal_count - 1] = (uint32_t)(esp_timer_get_time() / 1000);
    s->pulses = 0;

    if (s_last_pulses && pulses && count) {
        const size_t n = count > RECORD_MAX ? RECORD_MAX : count;
        memcpy(s_last_pulses, pulses, n * sizeof(int32_t));
        s_last_pulse_count = n;
        s->pulses = (uint32_t)n;
    }
    unlock();
}

static void on_pulse(int32_t signed_us, void *ctx)
{
    (void)ctx;
    /* No lock: the worker is the only writer and the reader only looks at
     * s_record_len, which is written last. A recording that is one run short
     * for one poll is not worth serialising the capture path for. */
    if (!s_recording || !s_record) return;

    const float rssi = flipper_subghz_rssi();
    if (rssi < s_noise_floor) s_noise_floor = rssi;
    if (rssi < s_noise_floor + SQUELCH_MARGIN_DB) return; /* nobody is talking */

    if (s_record_len < RECORD_MAX) s_record[s_record_len++] = signed_us;
}

extern "C" bool board_subghz_available(void)
{
    return board_keyboard_present() && Driver::GetInstance().IsCc1101Ready();
}

extern "C" bool board_subghz_start(uint32_t frequency_hz, uint8_t preset)
{
    if (!board_subghz_available()) return false;
    if (s_running) board_subghz_stop();

    if (!s_mutex) s_mutex = xSemaphoreCreateMutex();
    if (!s_last_pulses) {
        s_last_pulses = (int32_t *)heap_caps_malloc(RECORD_MAX * sizeof(int32_t),
                                                    MALLOC_CAP_SPIRAM);
    }
    if (!s_mutex || !s_last_pulses) {
        ESP_LOGE(TAG, "alloc failed");
        return false;
    }

    auto &d = Driver::GetInstance();
    /* The rail first, then the path, then the chip: a wake into an unpowered
     * module answers nothing, and a frequency on the wrong path hears nothing. */
    if (!d.SetCc1101RfSwitch(switch_for(frequency_hz))) {
        ESP_LOGW(TAG, "antenna switch failed");
    }
    if (!d.SetCc1101OperatingMode(Driver::Cc1101OperatingMode::kStandby)) {
        ESP_LOGE(TAG, "CC1101 wake failed");
        return false;
    }
    /* The datasheet's worst case from SLEEP to ready is well under a
     * millisecond; the shim answers CHIP_RDYn as "ready" without being able to
     * read the line, so this delay is what makes that answer true. */
    vTaskDelay(pdMS_TO_TICKS(2));

    if (!flipper_subghz_begin()) {
        d.SetCc1101OperatingMode(Driver::Cc1101OperatingMode::kSleep);
        return false;
    }

    s_preset = preset;
    flipper_subghz_load_preset((flipper_subghz_preset_t)preset);
    s_frequency = flipper_subghz_set_frequency(frequency_hz);
    /* The worker serialises every decode into a `.sub`, which records where it
     * was heard -- so it has to be told. */
    flipper_subghz_rx_set_radio(s_frequency, preset);
    ESP_LOGI(TAG, "listening on %lu Hz (asked %lu), preset %u",
             (unsigned long)s_frequency, (unsigned long)frequency_hz, preset);

    s_signal_count = 0;
    s_last_pulse_count = 0;
    if (!flipper_subghz_rx_start(on_decoded, on_pulse, nullptr)) {
        flipper_subghz_end();
        d.SetCc1101OperatingMode(Driver::Cc1101OperatingMode::kSleep);
        return false;
    }
    s_running = true;
    return true;
}

extern "C" void board_subghz_stop(void)
{
    if (!s_running) return;
    s_running = false;
    s_recording = false;
    flipper_subghz_rx_stop();
    flipper_subghz_end();
    /* Sleep, never deinit: the SPI device belongs to the LILYGO driver. */
    Driver::GetInstance().SetCc1101OperatingMode(Driver::Cc1101OperatingMode::kSleep);
}

extern "C" bool board_subghz_running(void) { return s_running; }

extern "C" uint32_t board_subghz_frequency(void) { return s_frequency; }

extern "C" float board_subghz_rssi(void)
{
    if (!s_running) return -127.0f;
    return flipper_subghz_rssi();
}

extern "C" uint8_t board_subghz_signals(board_subghz_signal_t *out, uint8_t max)
{
    if (!out || max == 0 || !lock()) return 0;
    const uint8_t n = s_signal_count < max ? s_signal_count : max;
    const uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);
    /* Newest first, which is the order the list is read in. */
    for (uint8_t i = 0; i < n; i++) {
        const uint8_t src = (uint8_t)(s_signal_count - 1 - i);
        out[i] = s_signals[src];
        out[i].age_ms = now > s_signal_when[src] ? now - s_signal_when[src] : 0u;
    }
    unlock();
    return n;
}

extern "C" bool board_subghz_protocol_is_rolling(const char *protocol)
{
    return flipper_subghz_protocol_is_rolling(protocol);
}

extern "C" bool board_subghz_save(const char *path, const board_subghz_signal_t *sig,
                                  const int32_t *pulses, size_t count)
{
    if (!path || !sig) return false;
    /* A decoded signal is worth more as a key than as timings: a key file
     * re-encodes, so it survives being sent by a device that never heard it. */
    if (sig->sub[0]) return flipper_subghz_file_save_key(path, sig->sub);
    return flipper_subghz_file_save_raw(path, sig->frequency,
                                        (flipper_subghz_preset_t)sig->preset, pulses, count);
}

extern "C" bool board_subghz_load(const char *path, board_subghz_signal_t *sig,
                                  int32_t *pulses, size_t cap, size_t *count)
{
    if (!path || !sig) return false;
    memset(sig, 0, sizeof(*sig));
    if (count) *count = 0;

    flipper_subghz_file_info_t info;
    if (!flipper_subghz_file_info(path, &info)) return false;

    copy_str(sig->protocol, sizeof(sig->protocol), info.protocol);
    sig->frequency = info.frequency;
    sig->preset = (uint8_t)info.preset;
    sig->rolling = flipper_subghz_protocol_is_rolling(info.protocol);

    /* A key file is small and IS the signal's description -- protocol, bit
     * count, key. Carry it back so it can be shown, and so re-saving it
     * elsewhere writes the same bytes. A RAW file is thousands of numbers and
     * gets no such treatment. */
    if (strcmp(info.protocol, "RAW") != 0) {
        FILE *f = fopen(path, "r");
        if (f) {
            const size_t n = fread(sig->sub, 1, sizeof(sig->sub) - 1, f);
            sig->sub[n] = '\0';
            fclose(f);
        }
    }

    if (pulses && cap) {
        const size_t n = flipper_subghz_file_pulses(path, pulses, cap);
        sig->pulses = (uint32_t)n;
        if (count) *count = n;
    }
    return true;
}

extern "C" void board_subghz_clear(void)
{
    if (!lock()) return;
    s_signal_count = 0;
    s_last_pulse_count = 0;
    unlock();
}

extern "C" size_t board_subghz_last_pulses(int32_t *buf, size_t cap)
{
    if (!buf || !lock()) return 0;
    const size_t n = s_last_pulse_count < cap ? s_last_pulse_count : cap;
    memcpy(buf, s_last_pulses, n * sizeof(int32_t));
    unlock();
    return n;
}

extern "C" bool board_subghz_record_start(void)
{
    if (!s_running) return false;
    if (!s_record) {
        s_record = (int32_t *)heap_caps_malloc(RECORD_MAX * sizeof(int32_t), MALLOC_CAP_SPIRAM);
    }
    if (!s_record) return false;
    s_record_len = 0;
    /* Start from what the band sounds like right now and let it fall: a floor
     * that only ever goes down cannot be raised by the signal we are waiting
     * for. */
    s_noise_floor = flipper_subghz_rssi();
    s_recording = true;
    return true;
}

extern "C" void board_subghz_record_stop(void) { s_recording = false; }

extern "C" size_t board_subghz_record_len(void) { return s_record_len; }

extern "C" size_t board_subghz_record_take(int32_t *buf, size_t cap)
{
    if (!buf || !s_record) return 0;
    const size_t n = s_record_len < cap ? s_record_len : cap;
    memcpy(buf, s_record, n * sizeof(int32_t));
    return n;
}

extern "C" bool board_subghz_transmit(uint32_t frequency_hz, uint8_t preset,
                                      const int32_t *pulses, size_t count)
{
    if (!pulses || count == 0) return false;
    if (!board_subghz_available()) return false;

    /* Transmitting takes the radio away from receiving, on purpose and
     * visibly: the app stops listening, sends, and starts again if it was. */
    const bool was_running = s_running;
    const uint32_t was_freq = s_frequency;
    const uint8_t was_preset = s_preset;
    if (was_running) board_subghz_stop();

    auto &d = Driver::GetInstance();
    d.SetCc1101RfSwitch(switch_for(frequency_hz));
    if (!d.SetCc1101OperatingMode(Driver::Cc1101OperatingMode::kStandby)) return false;
    vTaskDelay(pdMS_TO_TICKS(2));

    bool ok = false;
    if (flipper_subghz_begin()) {
        flipper_subghz_load_preset((flipper_subghz_preset_t)preset);
        flipper_subghz_set_frequency(frequency_hz);
        ok = flipper_subghz_tx_raw(pulses, count);
        flipper_subghz_end();
    }
    d.SetCc1101OperatingMode(Driver::Cc1101OperatingMode::kSleep);

    if (was_running) board_subghz_start(was_freq, was_preset);
    return ok;
}

#else /* no keyboard accessory on this board: the radio does not exist */

extern "C" bool board_subghz_available(void) { return false; }
extern "C" bool board_subghz_start(uint32_t f, uint8_t p) { (void)f; (void)p; return false; }
extern "C" void board_subghz_stop(void) {}
extern "C" bool board_subghz_running(void) { return false; }
extern "C" uint32_t board_subghz_frequency(void) { return 0; }
extern "C" float board_subghz_rssi(void) { return -127.0f; }
extern "C" uint8_t board_subghz_signals(board_subghz_signal_t *o, uint8_t m)
{
    (void)o; (void)m; return 0;
}
extern "C" bool board_subghz_protocol_is_rolling(const char *protocol)
{
    return flipper_subghz_protocol_is_rolling(protocol);
}

extern "C" bool board_subghz_save(const char *path, const board_subghz_signal_t *sig,
                                  const int32_t *pulses, size_t count)
{
    if (!path || !sig) return false;
    /* A decoded signal is worth more as a key than as timings: a key file
     * re-encodes, so it survives being sent by a device that never heard it. */
    if (sig->sub[0]) return flipper_subghz_file_save_key(path, sig->sub);
    return flipper_subghz_file_save_raw(path, sig->frequency,
                                        (flipper_subghz_preset_t)sig->preset, pulses, count);
}

extern "C" bool board_subghz_load(const char *path, board_subghz_signal_t *sig,
                                  int32_t *pulses, size_t cap, size_t *count)
{
    if (!path || !sig) return false;
    memset(sig, 0, sizeof(*sig));
    if (count) *count = 0;

    flipper_subghz_file_info_t info;
    if (!flipper_subghz_file_info(path, &info)) return false;

    copy_str(sig->protocol, sizeof(sig->protocol), info.protocol);
    sig->frequency = info.frequency;
    sig->preset = (uint8_t)info.preset;
    sig->rolling = flipper_subghz_protocol_is_rolling(info.protocol);

    /* A key file is small and IS the signal's description -- protocol, bit
     * count, key. Carry it back so it can be shown, and so re-saving it
     * elsewhere writes the same bytes. A RAW file is thousands of numbers and
     * gets no such treatment. */
    if (strcmp(info.protocol, "RAW") != 0) {
        FILE *f = fopen(path, "r");
        if (f) {
            const size_t n = fread(sig->sub, 1, sizeof(sig->sub) - 1, f);
            sig->sub[n] = '\0';
            fclose(f);
        }
    }

    if (pulses && cap) {
        const size_t n = flipper_subghz_file_pulses(path, pulses, cap);
        sig->pulses = (uint32_t)n;
        if (count) *count = n;
    }
    return true;
}

extern "C" void board_subghz_clear(void) {}
extern "C" bool board_subghz_protocol_is_rolling(const char *p) { (void)p; return false; }
extern "C" bool board_subghz_save(const char *p, const board_subghz_signal_t *s,
                                  const int32_t *pu, size_t c)
{
    (void)p; (void)s; (void)pu; (void)c; return false;
}
extern "C" bool board_subghz_load(const char *p, board_subghz_signal_t *s,
                                  int32_t *pu, size_t cap, size_t *c)
{
    (void)p; (void)s; (void)pu; (void)cap; (void)c; return false;
}
extern "C" size_t board_subghz_last_pulses(int32_t *b, size_t c) { (void)b; (void)c; return 0; }
extern "C" bool board_subghz_record_start(void) { return false; }
extern "C" void board_subghz_record_stop(void) {}
extern "C" size_t board_subghz_record_len(void) { return 0; }
extern "C" size_t board_subghz_record_take(int32_t *b, size_t c) { (void)b; (void)c; return 0; }
extern "C" bool board_subghz_transmit(uint32_t f, uint8_t p, const int32_t *pu, size_t c)
{
    (void)f; (void)p; (void)pu; (void)c; return false;
}

#endif
