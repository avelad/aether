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
 *    the exact trap the NFC port hit (docs/apps/NFC.md). So this file
 *    wakes that object and leaves it alive; stopping means idling the chip and
 *    sleeping it, never deinit.
 */
#include "radio_bus.h"
#include "board.h"
#include "board_lora_fsk.h"
#include "board_lora_iq.h"
#include "board_lora_subghz.h"
#include "board_lora_lend.h"
#include "board_radio_calc.h"
#include "board_radio_cc1101.h"
#include "subghz_acquisition.h"
#include "sdkconfig.h"

/* TWO RADIOS, ONE APP. The CC1101 rides the keyboard expansion, which both
 * T-Display-P4 revisions take (V2 on its own pins); the AIR has no such
 * connector. The LR2021 is on the board itself on V2 and the AIR and on V1's
 * LR2021 SKU. So the LR2021 path is built everywhere and the CC1101 path only
 * where the accessory can be fitted. Derived from the same CONFIG as
 * board_nfc.cpp: BOARD_HAS_CC1101 is file-local, like board.cpp's macros. */
#if defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4)
#define BOARD_HAS_CC1101 1
#else
#define BOARD_HAS_CC1101 0
#endif
/* V1 can carry an SX1262 instead of the LR2021; it receives and transmits
 * OOK through board_sx1262_ook.cpp, built for V1 only. */
#if defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4) && !defined(CONFIG_LILYGO_DEVICE_DRIVER_DEVICE_VERSION_V2)
#define HAS_SX1262 1
#include "board_sx1262_ook.h"
#else
#define HAS_SX1262 0
#endif

#include <stdio.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "lilygo_device_driver.h"

extern "C" {
#include "flipper_subghz.h"
#include "esp_rom_sys.h"
#include "spec_acc.h"
}

static const char *TAG = "board_subghz";

/* The GDO0 the RMT capture attaches to. flipper_subghz carries the same number
 * (it has no business including a C++ driver header); this assert is what keeps
 * the two from drifting apart silently. */
#if BOARD_HAS_CC1101
using Driver = lilygo_device_driver::TDisplayP4Driver;
#if defined(CONFIG_LILYGO_DEVICE_DRIVER_DEVICE_VERSION_V2)
static_assert(lilygo_device_driver::t_display_p4::keyboard_expansion::gpio::t_mix_rf::cc1101::kGdo0 == 30,
    "GDO0 moved: update SUBGHZ_GDO0_GPIO in components/flipper_subghz/flipper_subghz_rx.c");
#else
static_assert(lilygo_device_driver::t_display_p4::keyboard_expansion::gpio::t_mix_rf::cc1101::kGdo0 == 25,
    "GDO0 moved: update SUBGHZ_GDO0_GPIO in components/flipper_subghz/flipper_subghz_rx.c");
#endif
#endif

/* How many decoded signals are kept for the app to collect. The app drains this
 * on its own timer; a ring rather than a queue so a burst of repeats from a
 * held-down remote cannot push out the older, more interesting ones. */
#define SIGNALS_MAX 16
/* A raw recording. At 1 us resolution a five-second press of a chatty remote is
 * a few thousand runs; 16k covers anything worth replaying, at 64 KB in PSRAM. */
#define RECORD_MAX 16384

static SemaphoreHandle_t s_mutex;
static bool s_running;
/* An app's packet receiver holds the CC1101 (board_radio_cc1101_*, at the
 * end): receiving, analysing and sweeping refuse until it stops. */
static bool s_packet;
#if BOARD_HAS_CC1101
static bool s_pulses; /* with s_packet: board_radio's PULSES, not its packets */
#endif
static uint32_t s_frequency;
/* For the keyboard LEDs (board_subghz_activity). A held remote decodes several
 * times a second and every one of them counts: a wink per parcel is exactly
 * what shows a button being held. */
static volatile uint32_t s_events;
static volatile bool s_transmitting;
static uint8_t s_preset;

/* WHICH RADIO IS RECEIVING, chosen each time the app starts a radio operation.
 * The CC1101 always wins when the accessory is here; the LR2021 serves only
 * when there is no CC1101, so plugging the keyboard back in returns the app to
 * it on the next start. BOARD_SUBGHZ_RADIO_NONE while nothing is running. */
static board_subghz_radio_t s_radio;

/* An app's os_rf session on the LoRa chip has it (board_radio.h): receiving,
 * analysing and sending keep off it, as they do off the CC1101's (s_packet). */
static bool held_by_session(board_subghz_radio_t radio)
{
    return (radio == BOARD_SUBGHZ_RADIO_LR2021 && board_radio_receiving(BOARD_RADIO_LR2021)) ||
           (radio == BOARD_SUBGHZ_RADIO_SX1262 && board_radio_receiving(BOARD_RADIO_SX1262));
}

static board_subghz_radio_t pick_radio(void)
{
#if BOARD_HAS_CC1101
    if (board_keyboard_present() && Driver::GetInstance().IsCc1101Ready()) {
        return BOARD_SUBGHZ_RADIO_CC1101;
    }
#endif
    if (board_lora_spectrum_available()) {
        return BOARD_SUBGHZ_RADIO_LR2021;
    }
#if HAS_SX1262
    if (board_lora_kind() == BOARD_LORA_SX1262) {
        return BOARD_SUBGHZ_RADIO_SX1262;
    }
#endif
    return BOARD_SUBGHZ_RADIO_NONE;
}

/* PSRAM, like every buffer of this size in the OS: sixteen signals at 240-odd
 * bytes each is ~4 KB, and internal .bss is what the boot DMA pool competes
 * for (AGENTS.md's landmine, met in person on this app's first flash). */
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
static bool s_record_burst;
static int32_t s_pretrigger[128];
static size_t s_pretrigger_pos, s_pretrigger_count;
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
    if (!dst || cap == 0) {
        return;
    }
    const size_t n = src ? strnlen(src, cap - 1) : 0;
    if (n) {
        memcpy(dst, src, n);
    }
    dst[n] = '\0';
}

static bool lock(uint32_t ms = 100)
{
    return s_mutex && xSemaphoreTake(s_mutex, pdMS_TO_TICKS(ms)) == pdTRUE;
}

static void unlock(void)
{
    if (s_mutex) {
        xSemaphoreGive(s_mutex);
    }
}

/* Which of the three filtered antenna paths a frequency belongs on. The bands
 * are the module's, not a convention: 315, 434 and 868/915. Anything between
 * them goes to the nearest, because a filter's edge is a loss and a wrong
 * branch is a wall. */
enum ant_path_t {
    ANT_315,
    ANT_434,
    ANT_868_915
};

static ant_path_t switch_for(uint32_t hz)
{
    if (hz < 390000000u) {
        return ANT_315;
    }
    if (hz < 700000000u) {
        return ANT_434;
    }
    return ANT_868_915;
}

/* THE ANTENNA SWITCH IS ON THE KEYBOARD'S I2C BUS, shared with its expander
 * and key matrix. A transaction on that shared bus can fail under contention
 * (the driver logs "SetCc1101RfSwitch failed"), and the cost of losing one is
 * silent and real: the chip
 * tunes to a frequency the antenna is filtering out, so a channel reads as
 * empty when it is not. */
static bool set_antenna(ant_path_t path)
{
#if BOARD_HAS_CC1101
    Driver::Cc1101RfSwitch sw = Driver::Cc1101RfSwitch::k868_915Mhz;
    if (path == ANT_315) {
        sw = Driver::Cc1101RfSwitch::k315Mhz;
    } else if (path == ANT_434) {
        sw = Driver::Cc1101RfSwitch::k434Mhz;
    }
    auto &d = Driver::GetInstance();
    for (int attempt = 0; attempt < 3; attempt++) {
        if (d.SetCc1101RfSwitch(sw)) {
            return true;
        }
        vTaskDelay(pdMS_TO_TICKS(2));
    }
    ESP_LOGW(TAG, "antenna switch refused three times");
#else
    (void)path;
#endif
    return false;
}

static void on_decoded(const flipper_subghz_decoded_t *d, const int32_t *pulses, size_t count, void *ctx)
{
    (void)ctx;
    s_events = s_events + 1;
    if (!lock()) {
        return;
    }

    /* An eight-bit hash can collide between two buttons. Compare the actual
     * serialized key; timing jitter does not make a different button. */
    for (uint8_t i = 0; i < s_signal_count; i++) {
        if (strcmp(s_signals[i].protocol, d->protocol ? d->protocol : "") == 0 &&
            (flipper_subghz_same_key(s_signals[i].sub, d->sub) ||
                (!s_signals[i].sub[0] && !d->sub[0] && !strcmp(s_signals[i].text, d->text)))) {
            if (s_signals[i].count != UINT16_MAX) {
                s_signals[i].count++;
            }
            s_signal_when[i] = (uint32_t)(esp_timer_get_time() / 1000);
            unlock();
            return;
        }
    }

    if (s_signal_count == SIGNALS_MAX) {
        memmove(&s_signals[0], &s_signals[1], sizeof(s_signals[0]) * (SIGNALS_MAX - 1));
        memmove(&s_signal_when[0], &s_signal_when[1], sizeof(s_signal_when[0]) * (SIGNALS_MAX - 1));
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
    if (!s_recording || !s_record) {
        return;
    }

    const float rssi = flipper_subghz_rssi();
    if (!s_record_burst) {
        if (rssi > -127.0f && rssi < s_noise_floor) {
            s_noise_floor = rssi;
        }
        if (rssi < s_noise_floor + SQUELCH_MARGIN_DB) {
            /* Keep a short pre-trigger, including the sync interval before
             * RSSI catches up. These are captured runs, not fabricated data. */
            s_pretrigger[s_pretrigger_pos] = signed_us;
            s_pretrigger_pos = (s_pretrigger_pos + 1) % 128;
            if (s_pretrigger_count < 128) {
                s_pretrigger_count++;
            }
            return;
        }
        const size_t begin = (s_pretrigger_pos + 128 - s_pretrigger_count) % 128;
        for (size_t i = 0; i < s_pretrigger_count && s_record_len < RECORD_MAX; i++) {
            s_record[s_record_len++] = s_pretrigger[(begin + i) % 128];
        }
        s_pretrigger_count = 0;
        s_record_burst = true;
    }
    /* Once triggered, keep ALL runs through the trailing quiet interval.
     * Gating each pulse on cached RSSI would remove frame boundaries. */
    if (s_record_len < RECORD_MAX) {
        s_record[s_record_len++] = signed_us;
    }
    if (signed_us <= -10000 && rssi < s_noise_floor + SQUELCH_MARGIN_DB) {
        s_record_burst = false;
    }
}

/* --- OOK from the LR2021's I/Q -------------------------------------------- *
 *
 * The LR2021 has no demodulated-bit pin for RMT to time, so the envelope is
 * sliced into the same runs the CC1101's GDO0 would have produced: by the
 * chip's own CPU (board_lora_subghz.h, the same slicer in integers), or, when
 * its program does not start, here, from board_lora_iq's stream of raw
 * samples. Either way the runs go to the worker through its external
 * source (flipper_subghz_rx_start_external), so the decoders, the frame and the
 * recorder below it are exactly the CC1101's.
 *
 * THE SLICER RUNS IN THE SINK, on the streaming task (core 1), so it is short: power over three samples (24 us at 125 kS/s), a floor learned from
 * quiet samples, on at +10 dB and off at +7 (hysteresis), a sample worth 8 us.
 * These are the values that decoded a real remote frame-for-frame against the
 * offline path on V1 (docs/apps/SUBGHZ.md §8). */
static bool s_sl_init;
static uint32_t s_sl_ninit;
static double s_sl_acc;
static float s_sl_floor, s_sl_p1, s_sl_p2;
static bool s_sl_lvl;
static uint32_t s_sl_run;
static int64_t s_sl_rssi_at;

static void slicer_reset(void)
{
    s_sl_init = false;
    s_sl_ninit = 0;
    s_sl_acc = 0;
    s_sl_floor = s_sl_p1 = s_sl_p2 = 0;
    s_sl_lvl = false;
    s_sl_run = 0;
    s_sl_rssi_at = 0;
}

/* One run out to the worker. Positive = carrier on; a low run of 20 ms is a
 * frame boundary the worker resets on. */
static void slicer_emit(bool level, uint32_t samples)
{
    const int32_t run = level ? (int32_t)(samples * 8u) : -(int32_t)(samples * 8u);
    flipper_subghz_rx_push(run);
}

static void slicer_feed(const uint8_t *d, size_t n, void *)
{
    for (size_t i = 0; i + 3 < n; i += 4) {
        const float I = (int16_t)(d[i] | d[i + 1] << 8);
        const float Q = (int16_t)(d[i + 2] | d[i + 3] << 8);
        const float p = I * I + Q * Q;
        const float s3 = (p + s_sl_p1 + s_sl_p2) * (1.0f / 3.0f);
        s_sl_p2 = s_sl_p1;
        s_sl_p1 = p;
        if (!s_sl_init) {
            s_sl_acc += s3;
            if (++s_sl_ninit == 4000) {
                s_sl_floor = (float)(s_sl_acc / 4000.0);
                s_sl_init = true;
            }
            continue;
        }
        const bool nl = s_sl_lvl ? s3 > s_sl_floor * 5.0f : s3 > s_sl_floor * 10.0f;
        /* The floor only follows quiet samples, slowly, so the signal we are
         * waiting for cannot raise it. */
        if (!nl && s3 < s_sl_floor * 3.0f) {
            s_sl_floor += (s3 - s_sl_floor) * (1.0f / 8192.0f);
        }
        if (nl == s_sl_lvl) {
            s_sl_run++;
            /* A long quiet stretch ends the frame (2500 samples = 20 ms). */
            if (!s_sl_lvl && s_sl_run >= 2500) {
                slicer_emit(false, s_sl_run);
                s_sl_run = 0;
            }
            continue;
        }
        if (s_sl_run) {
            slicer_emit(s_sl_lvl, s_sl_run);
        }
        s_sl_lvl = nl;
        s_sl_run = 1;
    }
    /* Signal strength for the screen, from the chip itself, a few times a
     * second: the slicer's floor is relative, not dBm. */
    const int64_t t = esp_timer_get_time();
    if (t - s_sl_rssi_at >= 50000) {
        flipper_subghz_rx_set_rssi(board_lora_iq_rssi());
        s_sl_rssi_at = t;
    }
}

/* The same slicer on the LR2021's own CPU (board_lora_subghz.h): the runs
 * arrive made, a few hundred every 5 ms, and the stream never leaves the chip.
 * What the P4 slicer above is for when the chip's program does not start. */
static int64_t s_onchip_rssi_at;

static void onchip_fallback(uint32_t frequency_hz)
{
    board_lora_iq_start(frequency_hz, slicer_feed, nullptr);
}

static void onchip_run(int32_t run_us, void *)
{
    flipper_subghz_rx_push(run_us);
    const int64_t t = esp_timer_get_time();
    if (t - s_onchip_rssi_at >= 50000) {
        flipper_subghz_rx_set_rssi(board_lora_ook_rx_rssi());
        s_onchip_rssi_at = t;
    }
}

/* An FM preset's runs, sliced on the P4 (board_lora_fsk.h). */
static void fsk_run(int32_t run_us, void *)
{
    flipper_subghz_rx_push(run_us);
    flipper_subghz_rx_set_rssi(board_lora_fsk_rx_rssi());
}

/* The presets' DEVIATN; 0 for the AM ones. */
static uint32_t preset_deviation(uint8_t preset)
{
    if (preset == FLIPPER_SUBGHZ_PRESET_FM238) {
        return 2380u;
    }
    return preset == FLIPPER_SUBGHZ_PRESET_FM476 ? 47607u : 0u;
}

/* Start / stop the LR2021 receiver: the worker on its external source, then
 * the chip's slicer feeding it, or the stream into the P4's; the FSK slicer for
 * an FM preset. The signal list,
 * recorder and `on_decoded`/`on_pulse` are the same ones the CC1101 uses. */
static bool lr2021_rx_start(uint32_t frequency_hz, uint8_t preset)
{
    slicer_reset();
    s_frequency = frequency_hz;
    s_preset = preset;
    flipper_subghz_rx_set_radio(frequency_hz, preset);
    s_signal_count = 0;
    s_last_pulse_count = 0;
    if (!flipper_subghz_rx_start_external(on_decoded, on_pulse, nullptr)) {
        return false;
    }
    s_onchip_rssi_at = 0;
    if (const uint32_t dev = preset_deviation(preset)) {
        if (board_lora_fsk_rx_start(frequency_hz, dev, fsk_run, nullptr)) {
            return true;
        }
        flipper_subghz_rx_stop();
        return false;
    }
    if (!board_lora_ook_rx_start(frequency_hz, onchip_run, nullptr, onchip_fallback) &&
        !board_lora_iq_start(frequency_hz, slicer_feed, nullptr)) {
        flipper_subghz_rx_stop();
        return false;
    }
    return true;
}

static void lr2021_rx_stop(void)
{
    board_lora_ook_rx_stop();                            /* waits for its task: a fallback is in */
    board_lora_iq_stop();
    board_lora_fsk_rx_stop();
    flipper_subghz_rx_stop();
}

#if HAS_SX1262
/* V1's SX1262: an AM preset's runs come from its RSSI, sliced on the P4
 * (board_sx1262_ook.cpp), and an FM one's from its I and Q (board_lora_fsk.h),
 * into the same worker, list and recorder. */
static int64_t s_sx_rssi_at;

static void sx1262_run(int32_t run_us, void *)
{
    flipper_subghz_rx_push(run_us);
    const int64_t t = esp_timer_get_time();
    if (t - s_sx_rssi_at >= 50000) {
        flipper_subghz_rx_set_rssi(board_sx1262_ook_rx_rssi());
        s_sx_rssi_at = t;
    }
}

static bool sx1262_rx_start(uint32_t frequency_hz, uint8_t preset)
{
    s_frequency = frequency_hz;
    s_preset = preset;
    flipper_subghz_rx_set_radio(frequency_hz, preset);
    s_signal_count = 0;
    s_last_pulse_count = 0;
    if (!flipper_subghz_rx_start_external(on_decoded, on_pulse, nullptr)) {
        return false;
    }
    s_sx_rssi_at = 0;
    /* One envelope for the AM presets; an FM one comes from its I and Q. */
    if (const uint32_t dev = preset_deviation(preset)) {
        if (board_lora_fsk_rx_start(frequency_hz, dev, fsk_run, nullptr)) {
            return true;
        }
        flipper_subghz_rx_stop();
        return false;
    }
    if (!board_sx1262_ook_rx_start(frequency_hz, sx1262_run, nullptr)) {
        flipper_subghz_rx_stop();
        return false;
    }
    return true;
}

static void sx1262_rx_stop(void)
{
    board_sx1262_ook_rx_stop();
    board_lora_fsk_rx_stop();
    flipper_subghz_rx_stop();
}
#endif

extern "C" board_subghz_radio_t board_subghz_radio(void)
{
    return s_radio != BOARD_SUBGHZ_RADIO_NONE ? s_radio : pick_radio();
}

extern "C" bool board_subghz_can_transmit(void)
{
    /* Every radio transmits: the CC1101 over RMT, the LR2021 over its OOK
     * modem (board_lora_ook_tx), V1's SX1262 keyed over SPI
     * (board_sx1262_ook_tx). Only a missing radio cannot. */
    return board_subghz_radio() != BOARD_SUBGHZ_RADIO_NONE;
}

/* LILYGO's Cc1101 drives its chip select by hand as well (Cc1101::Transfer),
 * so its calls hold the radio bus like the bridge's do (radio_bus.h). */
static bool cc1101_awake(bool awake)
{
#if BOARD_HAS_CC1101
    radio_bus_lock();
    const bool ok = Driver::GetInstance().SetCc1101OperatingMode(
        awake ? Driver::Cc1101OperatingMode::kStandby : Driver::Cc1101OperatingMode::kSleep);
    radio_bus_unlock();
    return ok;
#else
    (void)awake;
    return false;   /* no accessory: pick_radio() never chooses the CC1101 */
#endif
}

extern "C" bool board_subghz_start(uint32_t frequency_hz, uint8_t preset)
{
    const board_subghz_radio_t radio = pick_radio();
    if (radio == BOARD_SUBGHZ_RADIO_NONE || s_packet || held_by_session(radio)) {
        return false;
    }
    board_subghz_spectrum_stop();   /* one owner of the chip at a time */
    if (s_running) {
        board_subghz_stop();
    }

    if (!s_mutex) {
        s_mutex = xSemaphoreCreateMutex();
    }
    if (!s_last_pulses) {
        s_last_pulses = (int32_t *)heap_caps_malloc(RECORD_MAX * sizeof(int32_t), MALLOC_CAP_SPIRAM);
    }
    if (!s_mutex || !s_last_pulses) {
        ESP_LOGE(TAG, "alloc failed");
        return false;
    }

    if (radio == BOARD_SUBGHZ_RADIO_LR2021) {
        if (!lr2021_rx_start(frequency_hz, preset)) {
            return false;
        }
        s_radio = BOARD_SUBGHZ_RADIO_LR2021;
        s_running = true;
        return true;
    }
#if HAS_SX1262
    if (radio == BOARD_SUBGHZ_RADIO_SX1262) {
        if (!sx1262_rx_start(frequency_hz, preset)) {
            return false;
        }
        s_radio = BOARD_SUBGHZ_RADIO_SX1262;
        s_running = true;
        return true;
    }
#endif

    /* The rail first, then the path, then the chip: a wake into an unpowered
     * module answers nothing, and a frequency on the wrong path hears nothing. */
    set_antenna(switch_for(frequency_hz));
    if (!cc1101_awake(true)) {
        ESP_LOGE(TAG, "CC1101 wake failed");
        return false;
    }
    /* The datasheet's worst case from SLEEP to ready is well under a
     * millisecond; the shim answers CHIP_RDYn as "ready" without being able to
     * read the line, so this delay is what makes that answer true. */
    vTaskDelay(pdMS_TO_TICKS(2));

    if (!flipper_subghz_begin()) {
        cc1101_awake(false);
        return false;
    }

    s_preset = preset;
    flipper_subghz_load_preset((flipper_subghz_preset_t)preset);
    s_frequency = flipper_subghz_set_frequency(frequency_hz);
    /* The worker serialises every decode into a `.sub`, which records where it
     * was heard -- so it has to be told. */
    flipper_subghz_rx_set_radio(s_frequency, preset);
    ESP_LOGI(TAG, "listening on %lu Hz (asked %lu), preset %u", (unsigned long)s_frequency,
        (unsigned long)frequency_hz, preset);

    s_signal_count = 0;
    s_last_pulse_count = 0;
    if (!flipper_subghz_rx_start(on_decoded, on_pulse, nullptr)) {
        flipper_subghz_end();
        cc1101_awake(false);
        return false;
    }
    s_radio = BOARD_SUBGHZ_RADIO_CC1101;
    s_running = true;
    return true;
}

extern "C" void board_subghz_stop(void)
{
    if (!s_running) {
        return;
    }
    s_running = false;
    s_recording = false;
    if (s_radio == BOARD_SUBGHZ_RADIO_LR2021) {
        lr2021_rx_stop();
        s_radio = BOARD_SUBGHZ_RADIO_NONE;
        return;
    }
#if HAS_SX1262
    if (s_radio == BOARD_SUBGHZ_RADIO_SX1262) {
        sx1262_rx_stop();
        s_radio = BOARD_SUBGHZ_RADIO_NONE;
        return;
    }
#endif
    flipper_subghz_rx_stop();
    flipper_subghz_end();
    /* Sleep, never deinit: the SPI device belongs to the LILYGO driver. */
    cc1101_awake(false);
    s_radio = BOARD_SUBGHZ_RADIO_NONE;
}

extern "C" bool board_subghz_running(void)
{
    return s_running;
}

extern "C" uint32_t board_subghz_frequency(void)
{
    return s_frequency;
}

extern "C" float board_subghz_rssi(void)
{
    if (!s_running) {
        return -127.0f;
    }
    return flipper_subghz_rssi();
}

extern "C" uint8_t board_subghz_signals(board_subghz_signal_t *out, uint8_t max)
{
    if (!out || max == 0 || !lock()) {
        return 0;
    }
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

/* Prefer the encoder over the recording when the signal was decoded: the
 * protocol's nominal timings beat the ones the air gave us. Falls back on its
 * own when there is no encoder for that family. */
/* --- the frequency analyser -----------------------------------------------
 *
 * THE BAND PLAN IS THE POINT. Sweeping 300-928 MHz continuously is not possible
 * with a synthesiser that has to settle and calibrate at every step, and it
 * would not help: remotes sit on a short list of channels, not anywhere. So the
 * sweep is that list -- the frequencies this app already offers, plus the
 * neighbours a remote is likely to be on when none of them is right.
 *
 * DWELL IS THE TUNING KNOB. Too short and a parcel falls between two steps; too
 * long and a whole pass takes seconds. A remote holds its carrier for tens of
 * milliseconds per press and repeats while held, so a few milliseconds per
 * channel with the person holding the button down finds it within a pass or
 * two. */
static const uint32_t kSweep[] = {
    /* BELOW THE DATASHEET'S FLOOR, on purpose. TI specifies 300 MHz up; the
     * synthesiser tunes lower and Flipper's own firmware exposes 281 MHz. The
     * Clemsa / Pujol / Celinsa gate remotes common in Spain sit at 287.8 and
     * 290 MHz, and a sweep that starts at 300 reports an empty band for them --
     * which reads as a broken radio rather than as a gap in coverage. */
    281000000u,
    285000000u,
    287800000u,
    290000000u,
    293000000u,
    296000000u,
    300000000u,
    303875000u,
    304250000u,
    306000000u,
    310000000u,
    315000000u,
    318000000u,
    330000000u,
    345000000u,
    348000000u,
    387000000u,
    390000000u,
    418000000u,
    433075000u,
    433420000u,
    433920000u,
    434420000u,
    434775000u,
    438900000u,
    464000000u,
    467750000u,
    779000000u,
    868350000u,
    868950000u,
    906400000u,
    915000000u,
    925000000u,
    927000000u,
    928000000u,
};
#define SWEEP_COUNT (sizeof(kSweep) / sizeof(kSweep[0]))

/* How far above ITS OWN floor a channel has to rise before it counts as
 * somebody transmitting rather than the band breathing -- the same 12 dB the
 * listen screen uses -- or three times its usual wobble, if that is more.
 *
 * PER CHANNEL, BECAUSE ONE FLOOR LIED. Measured on V1, in a quiet
 * room: the clean channels sit at -91.5 dBm (the reading's own floor), but
 * 925/927/928 MHz carry GSM/LTE-900 downlink at -61 to -75, 779 MHz LTE-800
 * downlink swinging -87 to -54, and 868.35 a steady -74. Against one floor --
 * the minimum over every channel -- all of them were "heard" on every pass,
 * and the analyser listed fourteen channels with nobody pressing anything.
 * A carrier that is always there is the floor of its channel. */
/* Milliseconds parked on each channel. */
#define ANALYSE_DWELL_MS 4

static TaskHandle_t s_analyser;
static volatile bool s_analyser_stop;
static bool s_analysing;

EXT_RAM_BSS_ATTR static board_subghz_peak_t s_peaks[SWEEP_COUNT];
static uint32_t s_peak_when[SWEEP_COUNT];
static uint32_t s_sample_when[SWEEP_COUNT];
static volatile uint16_t s_sweep_index;
static volatile uint32_t s_sweep_passes;
static volatile float s_sweep_rssi = -127.0f;
static sg_acquisition_t s_channels[SWEEP_COUNT];
static bool s_assistant_baseline;

static void analyser_task(void *arg)
{
    (void)arg;
    ant_path_t path = switch_for(kSweep[0]);
    bool antenna_ok = false;

    while (!s_analyser_stop) {
        for (uint16_t i = 0; i < SWEEP_COUNT && !s_analyser_stop; i++) {
            /* The antenna switch only moves when the band does: three paths
             * cover thirty-five channels, and moving it needlessly puts I2C
             * traffic between us and the next reading. */
            const ant_path_t want = switch_for(kSweep[i]);
            if (!antenna_ok || want != path) {
                if (!set_antenna(want)) {
                    continue;
                }
                path = want;
                antenna_ok = true;
            }

            flipper_subghz_set_frequency(kSweep[i]);
            flipper_subghz_rx_chip_only();
            vTaskDelay(pdMS_TO_TICKS(ANALYSE_DWELL_MS));

            const float rssi = flipper_subghz_rssi_now();
            s_sweep_index = i;
            s_sweep_rssi = rssi;

            if (rssi <= -127.0f) {
                continue;      /* no reading */
            }
            if (!lock(20)) {
                continue;
            }
            const bool hit = sg_acquisition_observe(&s_channels[i], rssi, s_assistant_baseline);

            s_peaks[i].rssi_dbm = rssi;
            s_peaks[i].samples++;
            s_sample_when[i] = (uint32_t)(esp_timer_get_time() / 1000);
            if (hit) {
                s_peaks[i].floor_dbm = s_channels[i].floor;
                s_peaks[i].hit_dbm = rssi;
                if (rssi > s_peaks[i].peak_dbm) {
                    s_peaks[i].peak_dbm = rssi;
                }
                if (s_peaks[i].hits != UINT32_MAX) {
                    s_peaks[i].hits++;
                }
                s_peak_when[i] = (uint32_t)(esp_timer_get_time() / 1000);
            }
            unlock();
        }
        s_sweep_passes = s_sweep_passes + 1;
    }

    s_analyser = NULL;
    vTaskDelete(NULL);
}

/* The same sweep on the LoRa chip -- the LR2021, or V1's SX1262: borrow
 * Meshtastic's radio, set FSK on entering each band, and read each channel's
 * RSSI through the lend API (board_lora_lend.h). The scoring -- floor, hit,
 * peak -- is the CC1101 task's, unchanged; only the reading differs. */
static bool s_analyser_lora;

static void lora_analyser_task(void *arg)
{
    (void)arg;
    bool ready = false;
    if (board_lora_lend_take(&s_analyser_stop)) {
        board_lora_lend_lock();
        /* A filter wide enough to catch a carrier near the channel. */
        ready = board_lora_lend_fsk_locked(kSweep[0], 250000u);
        board_lora_lend_unlock();
    }
    uint32_t calibrated = kSweep[0];
    while (ready && !s_analyser_stop) {
        board_lora_lend_lock();
        for (uint16_t i = 0; i < SWEEP_COUNT && !s_analyser_stop; i++) {
            if ((i & 7) == 7) {
                board_lora_lend_unlock();
                vTaskDelay(1);
                board_lora_lend_lock();
            }
            /* The setup calibrates the front end -- on the SX1262, its image
             * rejection -- for the frequency it is given. Calibrated only at
             * 281 MHz, the assistant picked 434.42 MHz for a remote on 433.92
             * on V1; calibrated on entering each band, the remote reads 30-50 dB
             * over the floor on 433.92 and its neighbours stay at the floor. */
            const uint32_t gap = kSweep[i] > calibrated ? kSweep[i] - calibrated : calibrated - kSweep[i];
            if (gap > 10000000u) {
                if (!board_lora_lend_fsk_locked(kSweep[i], 250000u)) {
                    continue;
                }
                calibrated = kSweep[i];
            }
            const float rssi = board_lora_lend_rssi_locked(kSweep[i], 150);
            s_sweep_index = i;
            s_sweep_rssi = rssi;
            if (rssi <= -127.0f) {
                continue;
            }
            if (!lock(20)) {
                continue;
            }
            const bool hit = sg_acquisition_observe(&s_channels[i], rssi, s_assistant_baseline);
            s_peaks[i].rssi_dbm = rssi;
            s_peaks[i].samples++;
            s_sample_when[i] = (uint32_t)(esp_timer_get_time() / 1000);
            if (hit) {
                s_peaks[i].floor_dbm = s_channels[i].floor;
                s_peaks[i].hit_dbm = rssi;
                if (rssi > s_peaks[i].peak_dbm) {
                    s_peaks[i].peak_dbm = rssi;
                }
                if (s_peaks[i].hits != UINT32_MAX) {
                    s_peaks[i].hits++;
                }
                s_peak_when[i] = (uint32_t)(esp_timer_get_time() / 1000);
            }
            unlock();
        }
        board_lora_lend_unlock();
        s_sweep_passes = s_sweep_passes + 1;
        vTaskDelay(1);
    }
    if (s_analyser_lora) {
        board_lora_lend_give();
    }
    s_analyser = NULL;
    vTaskDeleteWithCaps(NULL);
}

static void analyse_reset_peaks(void)
{
    for (size_t i = 0; i < SWEEP_COUNT; i++) {
        memset(&s_peaks[i], 0, sizeof(s_peaks[i]));
        s_peaks[i].frequency = kSweep[i];
        s_peaks[i].peak_dbm = -127.0f;
        s_peak_when[i] = 0;
        s_sample_when[i] = 0;
        sg_acquisition_init(&s_channels[i]);
    }
}

static bool analyse_start(flipper_subghz_preset_t preset)
{
    if (s_analysing) {
        return true;
    }
    const board_subghz_radio_t radio = pick_radio();
    if (radio == BOARD_SUBGHZ_RADIO_NONE || s_packet || held_by_session(radio)) {
        return false;
    }
    board_subghz_spectrum_stop();
    if (s_running) {
        board_subghz_stop();
    }

    if (!s_mutex) {
        s_mutex = xSemaphoreCreateMutex();
    }
    if (!s_mutex) {
        return false;
    }

    /* Either LoRa chip: the lend API reads RSSI on both (board_lora_lend.h). */
    if (radio == BOARD_SUBGHZ_RADIO_LR2021 || radio == BOARD_SUBGHZ_RADIO_SX1262) {
        analyse_reset_peaks();
        s_assistant_baseline = preset == FLIPPER_SUBGHZ_PRESET_OOK270;
        s_sweep_index = 0;
        s_sweep_passes = 0;
        s_sweep_rssi = -127.0f;
        s_analyser_lora = true;
        s_analyser_stop = false;
        /* The stack in PSRAM: a plain xTaskCreate puts it in LP RAM, where the
         * SPI driver's every transaction crawls (board_sx1262_ook.cpp). */
        if (xTaskCreatePinnedToCoreWithCaps(
                lora_analyser_task, "subghz_sweep", 4096, NULL, 5, &s_analyser, 1, MALLOC_CAP_SPIRAM) != pdPASS) {
            s_analyser = NULL;
            return false;
        }
        s_analysing = true;
        return true;
    }
    s_analyser_lora = false;

    if (!cc1101_awake(true)) {
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(2));
    if (!flipper_subghz_begin()) {
        cc1101_awake(false);
        return false;
    }
    /* The ordinary analyser keeps AM650 coverage; the assistant uses AM270
     * and an idle-remote baseline before asking for a press. */
    flipper_subghz_load_preset(preset);

    for (size_t i = 0; i < SWEEP_COUNT; i++) {
        memset(&s_peaks[i], 0, sizeof(s_peaks[i]));
        s_peaks[i].frequency = kSweep[i];
        s_peaks[i].peak_dbm = -127.0f;
        s_peak_when[i] = 0;
        s_sample_when[i] = 0;
    }
    for (size_t i = 0; i < SWEEP_COUNT; i++) {
        sg_acquisition_init(&s_channels[i]);
    }
    s_assistant_baseline = preset == FLIPPER_SUBGHZ_PRESET_OOK270;
    s_sweep_index = 0;
    s_sweep_passes = 0;
    s_sweep_rssi = -127.0f;

    s_analyser_stop = false;
    if (xTaskCreate(analyser_task, "subghz_sweep", 4096, NULL, 5, &s_analyser) != pdPASS) {
        s_analyser = NULL;
        flipper_subghz_end();
        cc1101_awake(false);
        return false;
    }
    s_analysing = true;
    return true;
}

extern "C" bool board_subghz_analyse_start(void)
{
    return analyse_start(FLIPPER_SUBGHZ_PRESET_OOK650);
}

extern "C" bool board_subghz_analyse_start_narrow(void)
{
    return analyse_start(FLIPPER_SUBGHZ_PRESET_OOK270);
}

extern "C" bool board_subghz_analyse_begin_search(void)
{
    if (!s_analysing || !lock()) {
        return false;
    }
    for (size_t i = 0; i < SWEEP_COUNT; i++) {
        /* A fluctuating ambient carrier observed with the remote idle is
         * background too. Do not learn only the quiet troughs of LTE traffic. */
        sg_acquisition_search(&s_channels[i]);
    }
    s_assistant_baseline = false;
    unlock();
    return true;
}

extern "C" void board_subghz_analyse_stop(void)
{
    if (!s_analysing) {
        return;
    }
    s_analysing = false;
    s_analyser_stop = true;
    /* The LR2021 sweep can be up to a channel's dwell plus a 60 s stream turn;
     * the CC1101's wakes within a dwell. The task gives the radio back itself. */
    for (int i = 0; i < 120 && s_analyser; i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    if (s_analyser_lora) {
        return;
    }

    flipper_subghz_end();
    cc1101_awake(false);
}

extern "C" bool board_subghz_analysing(void)
{
    return s_analysing;
}

extern "C" uint8_t board_subghz_analyse_peaks(board_subghz_peak_t *out, uint8_t max)
{
    if (!out || max == 0 || !lock()) {
        return 0;
    }

    const uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);
    uint8_t n = 0;
    /* Only channels something was actually heard on; a list of thirty-five
     * silent frequencies is not an answer. */
    for (size_t i = 0; i < SWEEP_COUNT && n < max; i++) {
        if (s_peaks[i].hits == 0) {
            continue;
        }
        out[n] = s_peaks[i];
        out[n].age_ms = now > s_peak_when[i] ? now - s_peak_when[i] : 0u;
        out[n].sample_age_ms = now > s_sample_when[i] ? now - s_sample_when[i] : 0u;
        n++;
    }
    unlock();

    /* Strongest first: insertion sort, because n is at most a handful. */
    for (uint8_t i = 1; i < n; i++) {
        const board_subghz_peak_t key = out[i];
        int8_t j = (int8_t)i - 1;
        while (j >= 0 && out[j].peak_dbm < key.peak_dbm) {
            out[j + 1] = out[j];
            j--;
        }
        out[j + 1] = key;
    }
    return n;
}

extern "C" void board_subghz_analyse_state(
    uint32_t *frequency, float *rssi, uint16_t *index, uint16_t *total, uint32_t *sweeps)
{
    const uint16_t i = s_sweep_index;
    if (frequency) {
        *frequency = i < SWEEP_COUNT ? kSweep[i] : 0u;
    }
    if (rssi) {
        *rssi = s_sweep_rssi;
    }
    if (index) {
        *index = (uint16_t)(i + 1);
    }
    if (total) {
        *total = (uint16_t)SWEEP_COUNT;
    }
    if (sweeps) {
        *sweeps = s_sweep_passes;
    }
}

/* --- the spectrum -----------------------------------------------------------
 *
 * board.h has the contract. The cost of a step is what this file is about:
 * the analyser's tuning pays two ~720 us calibrations per channel (SCAL, then
 * SRX recalibrates because the presets set FS_AUTOCAL), which a 35-channel
 * plan can afford and a 70-step span cannot. Here every step is calibrated
 * ONCE, when the sweep starts, and each hop writes the frequency with its own
 * stored calibration -- what is left is the IDLE->RX settling, the dwell and
 * four SPI transactions.
 *
 * The dwell is a busy-wait (esp_rom_delay_us), so the task is pinned to core 1
 * like the nRF24's -- core 0 is LVGL's -- and gives a tick back every 32 steps. */
static_assert(BOARD_SPECTRUM_STEPS_MAX == SPEC_STEPS_MAX, "board.h and spec_acc.h disagree");

EXT_RAM_BSS_ATTR static uint32_t s_sp_freq[SPEC_STEPS_MAX];
EXT_RAM_BSS_ATTR static uint8_t s_sp_cal[SPEC_STEPS_MAX][3];
EXT_RAM_BSS_ATTR static bool s_sp_cal_ok[SPEC_STEPS_MAX];
EXT_RAM_BSS_ATTR static float s_sp_sweep[SPEC_STEPS_MAX];
EXT_RAM_BSS_ATTR static spec_acc_t s_sp_acc;
EXT_RAM_BSS_ATTR static int8_t s_sp_rows[SPEC_ROWS * SPEC_STEPS_MAX];
static uint16_t s_sp_n, s_sp_dwell;
static TaskHandle_t s_sp_task;
static volatile bool s_sp_stop;
static bool s_spectrum;
static volatile uint16_t s_sp_rate_x10, s_sp_step_us;

/* Espectro's extended middle band starts at 378 MHz, below the remote
 * analyser's historical antenna boundary. Keep its entire band on 434. */
static ant_path_t spectrum_switch_for(uint32_t hz)
{
    if (hz < 378000000u) {
        return ANT_315;
    }
    if (hz < 749000000u) {
        return ANT_434;
    }
    return ANT_868_915;
}

static void spectrum_task(void *arg)
{
    (void)arg;
    ant_path_t path = spectrum_switch_for(s_sp_freq[0]);
    set_antenna(path);

    for (uint16_t i = 0; i < s_sp_n && !s_sp_stop; i++) {
        s_sp_cal_ok[i] = flipper_subghz_calibrate(s_sp_freq[i], s_sp_cal[i]);
        if ((i & 31) == 31) {
            vTaskDelay(1);
        }
    }

    int64_t rate_t0 = esp_timer_get_time();
    uint32_t rate_n = 0;
    int64_t step_sum = 0;
    uint32_t step_cnt = 0;
    bool logged = false;

    while (!s_sp_stop) {
        for (uint16_t i = 0; i < s_sp_n && !s_sp_stop; i++) {
            const ant_path_t want = spectrum_switch_for(s_sp_freq[i]);
            if (want != path && set_antenna(want)) {
                path = want;
            }

            const int64_t t = esp_timer_get_time();
            float rssi = -128.0f;
            if (s_sp_cal_ok[i] && flipper_subghz_hop(s_sp_freq[i], s_sp_cal[i])) {
                esp_rom_delay_us(s_sp_dwell);
                rssi = flipper_subghz_rssi_now();
                if (rssi <= -127.0f) {
                    rssi = -128.0f;
                }
            }
            s_sp_sweep[i] = rssi;
            step_sum += esp_timer_get_time() - t;
            step_cnt++;
            if ((i & 31) == 31) {
                vTaskDelay(1);
            }
        }
        if (s_sp_stop) {
            break;
        }
        if (lock(20)) {
            spec_acc_push(&s_sp_acc, s_sp_sweep);
            unlock();
        }
        vTaskDelay(1);

        rate_n++;
        const int64_t now = esp_timer_get_time();
        if (now - rate_t0 >= 1000000) {
            s_sp_rate_x10 = (uint16_t)((int64_t)rate_n * 10000000 / (now - rate_t0));
            s_sp_step_us = (uint16_t)(step_sum / (step_cnt ? step_cnt : 1));
            if (!logged) {
                /* Once per start, never per sweep: the console costs ~87 us a
                 * character on this board. */
                ESP_LOGI(TAG, "spectrum: %u steps, dwell %u us: %u.%u sweeps/s, %u us/step", s_sp_n,
                    s_sp_dwell, s_sp_rate_x10 / 10, s_sp_rate_x10 % 10, s_sp_step_us);
                logged = true;
            }
            rate_t0 = now;
            rate_n = 0;
            step_sum = 0;
            step_cnt = 0;
        }
    }

    s_sp_task = NULL;
    vTaskDelete(NULL);
}

extern "C" bool board_subghz_spectrum_start(
    const uint32_t *freqs, uint16_t n, uint8_t chanbw, uint16_t dwell_us, uint8_t row_sweeps)
{
    if (!freqs || n == 0) {
        return false;
    }
    if (s_spectrum) {
        board_subghz_spectrum_stop();
    }
    if (pick_radio() == BOARD_SUBGHZ_RADIO_NONE || s_packet) {
        return false;
    }
    if (s_analysing) {
        board_subghz_analyse_stop();
    }
    if (s_running) {
        board_subghz_stop();
    }

    if (!s_mutex) {
        s_mutex = xSemaphoreCreateMutex();
    }
    if (!s_mutex) {
        return false;
    }

    if (!cc1101_awake(true)) {
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(2));
    if (!flipper_subghz_begin() || !flipper_subghz_spectrum_begin(chanbw)) {
        flipper_subghz_end();
        cc1101_awake(false);
        return false;
    }

    s_sp_n = n > SPEC_STEPS_MAX ? SPEC_STEPS_MAX : n;
    memcpy(s_sp_freq, freqs, sizeof(uint32_t) * s_sp_n);
    s_sp_dwell = dwell_us;
    s_sp_rate_x10 = 0;
    s_sp_step_us = 0;
    spec_acc_init(&s_sp_acc, s_sp_n, row_sweeps, s_sp_rows);

    s_sp_stop = false;
    /* Priority 2, under what the screen waits on: the LR2021's sweep at 5
     * made touch reads wait 73-92 ms (board.cpp, ls_task), and this one
     * busy-waits the same way. Not yet measured on the CC1101. */
    if (xTaskCreatePinnedToCore(spectrum_task, "subghz_spec", 4096, NULL, 2, &s_sp_task, 1) != pdPASS) {
        s_sp_task = NULL;
        flipper_subghz_end();
        cc1101_awake(false);
        return false;
    }
    s_spectrum = true;
    return true;
}

extern "C" void board_subghz_spectrum_stop(void)
{
    if (!s_spectrum) {
        return;
    }
    s_spectrum = false;
    s_sp_stop = true;
    for (int i = 0; i < 100 && s_sp_task; i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    /* Back to the presets' own state machine for whoever tunes next. */
    flipper_subghz_load_preset(FLIPPER_SUBGHZ_PRESET_OOK650);
    flipper_subghz_end();
    cc1101_awake(false);
}

extern "C" bool board_subghz_spectrum_running(void)
{
    return s_spectrum;
}

extern "C" bool board_subghz_spectrum_read(board_spectrum_snapshot_t *out, uint16_t win_rows)
{
    if (!out) {
        return false;
    }
    out->running = s_spectrum;
    out->rate_x10 = s_sp_rate_x10;
    out->step_us = s_sp_step_us;
    if (!s_spectrum || !lock(20)) {
        out->n = 0;
        return false;
    }
    out->n = s_sp_acc.n;
    out->sweeps = s_sp_acc.sweeps;
    out->peak = spec_acc_peak(&s_sp_acc, win_rows);
    for (uint16_t i = 0; i < s_sp_acc.n; i++) {
        out->last[i] = s_sp_acc.last[i];
        out->max[i] = spec_acc_max(&s_sp_acc, i, win_rows);
        const float f = s_sp_acc.floor_[i];
        out->floor[i] = f <= SPEC_NONE ? SPEC_NONE : (int8_t)(f - 0.5f);
    }
    unlock();
    return true;
}

extern "C" size_t board_subghz_spectrum_rows(int8_t *dst, size_t max_rows)
{
    if (!dst || !s_spectrum || !lock(20)) {
        return 0;
    }
    const size_t k = spec_acc_rows(&s_sp_acc, dst, max_rows);
    unlock();
    return k;
}

extern "C" size_t board_subghz_encode(const board_subghz_signal_t *sig, int32_t *buf, size_t cap)
{
    if (!sig || !buf || cap == 0 || !sig->sub[0]) {
        return 0;
    }
    return flipper_subghz_pulses_from_sub(sig->sub, buf, cap);
}

extern "C" bool board_subghz_save(
    const char *path, const board_subghz_signal_t *sig, const int32_t *pulses, size_t count)
{
    if (!path || !sig) {
        return false;
    }
    /* A decoded signal is worth more as a key than as timings: a key file
     * re-encodes, so it survives being sent by a device that never heard it. */
    if (sig->sub[0]) {
        return flipper_subghz_file_save_key(path, sig->sub);
    }
    return flipper_subghz_file_save_raw(
        path, sig->frequency, (flipper_subghz_preset_t)sig->preset, pulses, count);
}

extern "C" bool board_subghz_load(
    const char *path, board_subghz_signal_t *sig, int32_t *pulses, size_t cap, size_t *count)
{
    if (!path || !sig) {
        return false;
    }
    memset(sig, 0, sizeof(*sig));
    if (count) {
        *count = 0;
    }

    flipper_subghz_file_info_t info;
    if (!flipper_subghz_file_info(path, &info)) {
        return false;
    }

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
        if (count) {
            *count = n;
        }
    }
    return true;
}

extern "C" void board_subghz_clear(void)
{
    if (!lock()) {
        return;
    }
    s_signal_count = 0;
    s_last_pulse_count = 0;
    unlock();
}

extern "C" size_t board_subghz_last_pulses(int32_t *buf, size_t cap)
{
    if (!buf || !lock()) {
        return 0;
    }
    const size_t n = s_last_pulse_count < cap ? s_last_pulse_count : cap;
    memcpy(buf, s_last_pulses, n * sizeof(int32_t));
    unlock();
    return n;
}

extern "C" bool board_subghz_record_start_with_floor(float floor_dbm)
{
    if (!s_running) {
        return false;
    }
    if (!s_record) {
        s_record = (int32_t *)heap_caps_malloc(RECORD_MAX * sizeof(int32_t), MALLOC_CAP_SPIRAM);
    }
    if (!s_record) {
        return false;
    }
    s_record_len = 0;
    /* Start from what the band sounds like right now and let it fall: a floor
     * that only ever goes down cannot be raised by the signal we are waiting
     * for. */
    s_noise_floor = floor_dbm > -127.0f && floor_dbm < 0.0f ? floor_dbm : -95.0f;
    s_record_burst = false;
    s_pretrigger_pos = s_pretrigger_count = 0;
    s_recording = true;
    return true;
}

extern "C" bool board_subghz_record_start(void)
{
    return board_subghz_record_start_with_floor(flipper_subghz_rssi());
}

extern "C" void board_subghz_record_stop(void)
{
    s_recording = false;
}

extern "C" size_t board_subghz_record_len(void)
{
    return s_record_len;
}

extern "C" size_t board_subghz_record_take(int32_t *buf, size_t cap)
{
    if (!buf || !s_record) {
        return 0;
    }
    const size_t n = s_record_len < cap ? s_record_len : cap;
    memcpy(buf, s_record, n * sizeof(int32_t));
    return n;
}

extern "C" bool board_subghz_transmit(
    uint32_t frequency_hz, uint8_t preset, const int32_t *pulses, size_t count)
{
    if (!pulses || count == 0) {
        return false;
    }
    const board_subghz_radio_t radio = pick_radio();
    if (radio == BOARD_SUBGHZ_RADIO_NONE || s_packet || held_by_session(radio)) {
        return false;
    }

    /* Transmitting takes the radio away from receiving, on purpose and
     * visibly: the app stops listening, sends, and starts again if it was. */
    const bool was_running = s_running;
    const uint32_t was_freq = s_frequency;
    const uint8_t was_preset = s_preset;
    /* Before the stop, so the LED goes straight from listening to sending
     * rather than dropping out for the gap between them. */
    s_transmitting = true;
    if (was_running) {
        board_subghz_stop();
    }

    if (radio == BOARD_SUBGHZ_RADIO_LR2021) {
        /* The same pulse list, keyed the way the preset modulates
         * (board_lora_iq.cpp): an AM preset on the chip's OOK modem, an FM one
         * as I/Q at the preset's deviation (2FSKDev238 / 2FSKDev476). The band
         * is sub-GHz, so the LF PA at its band ceiling (the FSK path caps it). */
        const int8_t dbm = board_lora_max_power_dbm_for_frequency(frequency_hz);
        const uint32_t dev = preset_deviation(preset);
        const bool ok = dev ? board_lora_fsk_tx(frequency_hz, dbm, dev, pulses, count)
                            : board_lora_ook_tx(frequency_hz, dbm, pulses, count);
        s_transmitting = false;
        if (was_running) {
            board_subghz_start(was_freq, was_preset);
        }
        return ok;
    }

#if HAS_SX1262
    if (radio == BOARD_SUBGHZ_RADIO_SX1262) {
        /* At the band's ceiling, like the LR2021: at 10 dBm the LR2021 heard
         * it and a ceiling fan's receiver did not. FM presets are keyed as
         * OOK: the SX1262 path has no deviation to key. */
        const bool ok = board_sx1262_ook_tx(
            frequency_hz, board_lora_max_power_dbm_for_frequency(frequency_hz), pulses, count);
        s_transmitting = false;
        if (was_running) {
            board_subghz_start(was_freq, was_preset);
        }
        return ok;
    }
#endif

    set_antenna(switch_for(frequency_hz));
    if (!cc1101_awake(true)) {
        s_transmitting = false;
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(2));

    bool ok = false;
    if (flipper_subghz_begin()) {
        flipper_subghz_load_preset((flipper_subghz_preset_t)preset);
        flipper_subghz_set_frequency(frequency_hz);
        ok = flipper_subghz_tx_raw(pulses, count);
        flipper_subghz_end();
    }
    cc1101_awake(false);
    s_transmitting = false;

    if (was_running) {
        board_subghz_start(was_freq, was_preset);
    }
    return ok;
}

extern "C" board_radio_state_t board_subghz_activity(uint32_t *events)
{
    if (events) {
        *events = s_events;
    }
    if (s_transmitting) {
        return BOARD_RADIO_TRANSMITTING;
    }
    /* The analyser is the receiver too, just hopping; so is an app's packet
     * receiver (board_radio.h). */
    return (s_running || s_analysing || s_spectrum || s_packet) ? BOARD_RADIO_LISTENING : BOARD_RADIO_IDLE;
}

/* --- packets for board_radio.h ---------------------------------------------
 *
 * The chip's own packet handler: a fixed number of bytes after a 16-bit sync
 * word, drained from its 64-byte RX FIFO by board_radio's poll. Measured at
 * 100 kbps with 255-byte packets: the FIFO never held more than 21 bytes
 * between polls, and every packet came through clean (docs/RADIO.md). The
 * chip is the Sub-GHz app's the rest of the time, so a receiver here refuses
 * while that app receives, analyses or sweeps, and the other way round. */

#if BOARD_HAS_CC1101
static uint8_t *s_pk_buf;
static uint16_t s_pk_len, s_pk_got;
static int64_t s_pk_first_us;
static int16_t s_pk_rssi_x2;
#endif

extern "C" bool board_radio_cc1101_present(void)
{
#if BOARD_HAS_CC1101
    return board_keyboard_present() && Driver::GetInstance().IsCc1101Ready();
#else
    return false;
#endif
}

extern "C" board_radio_err_t board_radio_cc1101_start(const board_radio_rx_cfg_t *cfg, uint8_t *buf)
{
#if BOARD_HAS_CC1101
    if (s_running || s_analysing || s_spectrum || s_transmitting || s_packet) {
        return BOARD_RADIO_E_BUSY;
    }
    uint8_t regs[BOARD_RADIO_CC1101_REGS_MAX][2];
    const size_t n = board_radio_cc1101_regs(cfg, regs, BOARD_RADIO_CC1101_REGS_MAX);
    set_antenna(switch_for(cfg->freq_hz));
    if (n == 0 || !cc1101_awake(true)) {
        return BOARD_RADIO_E_FAILED;
    }
    vTaskDelay(pdMS_TO_TICKS(2)); /* SLEEP to ready, as board_subghz_start() */
    if (!flipper_subghz_begin()) {
        cc1101_awake(false);
        return BOARD_RADIO_E_FAILED;
    }
    flipper_subghz_load_preset(FLIPPER_SUBGHZ_PRESET_FM476);
    s_frequency = flipper_subghz_set_frequency(cfg->freq_hz);
    if (!flipper_subghz_packet_begin(regs, n)) {
        flipper_subghz_end();
        cc1101_awake(false);
        return BOARD_RADIO_E_FAILED;
    }
    s_pk_buf = buf;
    s_pk_len = cfg->length;
    s_pk_got = 0;
    s_packet = true;
    return BOARD_RADIO_OK;
#else
    (void)cfg;
    (void)buf;
    return BOARD_RADIO_E_GONE;
#endif
}

extern "C" board_radio_err_t board_radio_cc1101_poll(board_radio_sink sink, void *ctx)
{
#if BOARD_HAS_CC1101
    if (!board_keyboard_present()) {
        return BOARD_RADIO_E_GONE;
    }
    const int lvl = flipper_subghz_packet_level();
    if (lvl == -1) {
        return BOARD_RADIO_E_FAILED;
    }
    if (lvl == -2) {
        /* Overflowed: what was in it is lost; start on the next sync word. */
        s_pk_got = 0;
        return flipper_subghz_packet_restart() ? BOARD_RADIO_OK : BOARD_RADIO_E_FAILED;
    }
    const uint16_t want = (uint16_t)(s_pk_len - s_pk_got);
    uint16_t take = (uint16_t)lvl < want ? (uint16_t)lvl : want;
    /* Errata SWRZ020: the last byte in the FIFO is not read while the packet
     * is still coming in. */
    if (take < want && take > 0) {
        take--;
    }
    if (take == 0) {
        return BOARD_RADIO_OK;
    }
    if (s_pk_got == 0) {
        s_pk_first_us = esp_timer_get_time();
        s_pk_rssi_x2 = (int16_t)(flipper_subghz_rssi_now() * 2.0f);
    }
    if (!flipper_subghz_packet_read(s_pk_buf + s_pk_got, take)) {
        return BOARD_RADIO_E_FAILED;
    }
    s_pk_got = (uint16_t)(s_pk_got + take);
    if (s_pk_got == s_pk_len) {
        board_radio_packet_t p = {};
        p.data = s_pk_buf;
        p.len = s_pk_len;
        p.t_us = s_pk_first_us;
        p.rssi_x2 = s_pk_rssi_x2;
        s_pk_got = 0;
        sink(&p, ctx);
    }
    return BOARD_RADIO_OK;
#else
    (void)sink;
    (void)ctx;
    return BOARD_RADIO_E_GONE;
#endif
}

extern "C" void board_radio_cc1101_stop(void)
{
#if BOARD_HAS_CC1101
    if (!s_packet) {
        return;
    }
    if (s_pulses) {
        flipper_subghz_rx_stop();
        s_pulses = false;
    }
    s_packet = false;
    flipper_subghz_end();
    /* Sleep, never deinit: the SPI device belongs to the LILYGO driver. */
    cc1101_awake(false);
#endif
}

/* PULSES: Flipper's preset nearest what was asked -- OOK with the 270 kHz
 * filter or the 650, FSK at +-2.38 kHz or +-47.6 -- and its GDO0 timed raw
 * by the RMT (flipper_subghz_rx_start_pulses), not through the decoders. */
extern "C" board_radio_err_t board_radio_cc1101_pulses_start(const board_radio_rx_cfg_t *cfg,
    void (*sink)(int32_t run_us, void *ctx), void *ctx)
{
#if BOARD_HAS_CC1101
    if (s_running || s_analysing || s_spectrum || s_transmitting || s_packet) {
        return BOARD_RADIO_E_BUSY;
    }
    flipper_subghz_preset_t preset;
    if (cfg->pulse_mod == BOARD_RADIO_PULSE_FSK) {
        preset = cfg->deviation_hz && cfg->deviation_hz <= 12000u ? FLIPPER_SUBGHZ_PRESET_FM238
                                                                  : FLIPPER_SUBGHZ_PRESET_FM476;
    } else {
        preset = cfg->bw_hz && cfg->bw_hz <= 270000u ? FLIPPER_SUBGHZ_PRESET_OOK270
                                                     : FLIPPER_SUBGHZ_PRESET_OOK650;
    }
    set_antenna(switch_for(cfg->freq_hz));
    if (!cc1101_awake(true)) {
        return BOARD_RADIO_E_FAILED;
    }
    vTaskDelay(pdMS_TO_TICKS(2)); /* SLEEP to ready, as board_subghz_start() */
    if (!flipper_subghz_begin()) {
        cc1101_awake(false);
        return BOARD_RADIO_E_FAILED;
    }
    flipper_subghz_load_preset(preset);
    s_frequency = flipper_subghz_set_frequency(cfg->freq_hz);
    if (!flipper_subghz_rx_start_pulses(sink, ctx)) {
        flipper_subghz_end();
        cc1101_awake(false);
        return BOARD_RADIO_E_FAILED;
    }
    s_pulses = true;
    s_packet = true;
    return BOARD_RADIO_OK;
#else
    (void)cfg;
    (void)sink;
    (void)ctx;
    return BOARD_RADIO_E_GONE;
#endif
}

extern "C" float board_radio_cc1101_pulses_rssi(void)
{
#if BOARD_HAS_CC1101
    return s_pulses ? flipper_subghz_rssi() : -127.0f;
#else
    return -127.0f;
#endif
}
