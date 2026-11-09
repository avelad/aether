/* The LR2021's own CPU for the Sub-GHz app: board_lora_subghz.h has the
 * contract, components/board/pram/subghz.c the program. */
#include "board_lora_subghz.h"

#include <string.h>

#include "board.h"
#include "board_lora_iq.h"
#include "board_lora_lend.h"
#include "board_lora_pram.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lilygo_device_driver.h"
#include "common/lr_context.h"

extern "C" {
#include "lr2021_iq.h"
#include "lr20xx_hal.h"
#include "lr20xx_radio_common.h"
#include "lr20xx_system.h"
}

static const char *TAG = "lora_subghz";

extern const uint8_t subghz_bin_start[] asm("_binary_subghz_bin_start");
extern const uint8_t subghz_bin_end[] asm("_binary_subghz_bin_end");
static constexpr const char *kMagic = "SGZ1";

static int load(void)
{
    return lr_pram_load(subghz_bin_start, (size_t)(subghz_bin_end - subghz_bin_start), kMagic);
}

/* A program left by another borrower must be reset away before anything
 * calibrates: front-end calibration with one active wedges the chip. */
static int clear_program(void)
{
    return lr_pram_hello(kMagic) || lr_pram_hello("LRC1") ? board_lora_iq_reset_locked() : 0;
}

/* --- receive ---------------------------------------------------------------- */

static constexpr uint32_t kRing = 0x807D00;        /* subghz.c: RING, 256 u16 runs */
static constexpr unsigned kRingN = 256;
static constexpr uint16_t kFifoBuffer = 480;       /* bytes: 120 pairs, 0.96 ms at 125 kS/s */
static constexpr uint8_t kPowerShift = 0;          /* (I^2 + Q^2) >> this */
static constexpr uint32_t kSampleUs = 8;
static constexpr uint32_t kPollMs = 5;             /* the ring holds 256 runs: >= 39 us each between polls */
static constexpr int64_t kRssiPeriodUs = 50000;

static TaskHandle_t s_task;
static volatile bool s_stop;
static volatile bool s_on;
static uint32_t s_hz;
static board_lora_run_sink s_sink;
static void *s_ctx;
static board_lora_rx_fallback s_fallback;
static constexpr int kSetupTries = 3;
static volatile float s_rssi = -127.0f;
static volatile uint32_t s_restarts;

struct RxStatus {
    uint32_t head, tail, drops, runs, bufs, overruns, isr_max, maxl, floor_q8, peak, ninit, vbase;
};

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static int rx_op(uint8_t op, const uint8_t *more, size_t n, RxStatus *st)
{
    uint8_t p[8] = {op};
    if (n > sizeof p - 1) return LR2021_IQ_ARGUMENT;
    if (n) memcpy(p + 1, more, n);
    uint8_t r[48];
    const int e = lr_pram_call(3, p, n + 1, r, sizeof r);
    if (!e && st) {
        uint32_t w[12];
        for (unsigned i = 0; i < 12; i++) w[i] = le32(r + 4 * i);
        static_assert(sizeof(RxStatus) == sizeof w, "RxStatus is the answer's 12 words");
        memcpy(st, w, sizeof w);
    }
    return e;
}

/* The receive configuration board_lora_iq streams with (LoRa SF7 at 31.25
 * kHz: source 2 at 125 kS/s, gain step G10), then the program, the stream
 * routed into the FIFO, receive, and the slicer started. */
static int rx_setup_locked(uint32_t hz)
{
    int e = clear_program();
    if (!e) e = board_lora_iq_configure_locked(hz, 31250, LR20XX_RADIO_COMMON_GAIN_STEP_G10);
    if (!e) e = load();
    const uint8_t stby = 0, clear[2] = {0x3F, 0x3F}, rx[3] = {255, 255, 255};
    /* 0x0290: source 2 at its own rate into the FIFO (lr2021_iq.c's routing). */
    const uint8_t route[11] = {0xFF, 0, 0, 0, 0, 0x0A, 0, 0, 0, 0, 1};
    if (!e) e = lr_pram_put(0x0128, &stby, 1);
    if (!e) e = lr_pram_put(0x0290, route, sizeof route);
    if (!e) e = lr_pram_put(0x0114, clear, sizeof clear);
    if (!e) e = lr_pram_put(0x020C, rx, sizeof rx);
    const uint8_t start[3] = {(uint8_t)(kFifoBuffer >> 8), (uint8_t)kFifoBuffer, kPowerShift};
    RxStatus st = {};
    if (!e) e = rx_op(1, start, sizeof start, &st);
    if (!e && !st.vbase) e = LR2021_IQ_DATA;       /* the handler did not go in */
    return e;
}

/* Runs [tail, head) out of the ring, at most 64 a read. */
static int ring_read_locked(uint32_t tail, uint32_t head, uint16_t *out)
{
    uint32_t i = tail;
    unsigned k = 0;
    while (i != head) {
        const uint32_t idx = i & (kRingN - 1);
        uint32_t m = head - i;
        if (m > kRingN - idx) m = kRingN - idx;
        if (m > 64 - (idx & 1)) m = 64 - (idx & 1);
        const uint32_t w0 = idx >> 1, nw = ((idx + m - 1) >> 1) - w0 + 1;
        uint32_t w[32];
        const int e = lr_pram_read(kRing + 4 * w0, w, nw);
        if (e) return e;
        for (uint32_t j = 0; j < m; j++) {
            const uint32_t x = idx + j;
            out[k++] = (uint16_t)(w[(x >> 1) - w0] >> (16 * (x & 1)));
        }
        i += m;
    }
    return 0;
}

static void rx_task(void *)
{
    static uint16_t runs[kRingN];
    if (!board_lora_lend_take(&s_stop)) {
        ESP_LOGW(TAG, "the LR2021 could not be borrowed");
        s_task = NULL;
        vTaskDelete(NULL);
        return;
    }
    int failed = 0;
    while (!s_stop && failed < kSetupTries) {
        board_lora_lend_lock();
        int e = rx_setup_locked(s_hz);
        board_lora_lend_unlock();
        failed = e ? failed + 1 : 0;
        uint32_t tail = 0, high_carry = 0;
        int64_t rssi_at = 0, t0 = esp_timer_get_time();
        RxStatus st = {};
        while (!e && !s_stop) {
            vTaskDelay(pdMS_TO_TICKS(kPollMs));
            board_lora_lend_lock();
            const uint8_t t[4] = {(uint8_t)(tail >> 24), (uint8_t)(tail >> 16), (uint8_t)(tail >> 8),
                                  (uint8_t)tail};
            e = rx_op(2, t, sizeof t, &st);
            uint32_t n = 0;
            if (!e && st.head - tail > kRingN) e = LR2021_IQ_DATA;
            if (!e) {
                n = st.head - tail;
                if (n) e = ring_read_locked(tail, st.head, runs);
            }
            const int64_t now = esp_timer_get_time();
            if (!e && now - rssi_at >= kRssiPeriodUs) {
                uint8_t raw[2] = {0};
                if (!lr_pram_get(0x020B, nullptr, 0, raw, 2) && raw[0])
                    s_rssi = -(float)raw[0] - 0.5f * (float)(raw[1] & 1);
                rssi_at = now;
            }
            board_lora_lend_unlock();
            if (e) break;
            tail += n;
            /* A high run longer than 15 bits comes as several: joined here. */
            for (uint32_t i = 0; i < n && s_sink; i++) {
                const bool high = runs[i] & 0x8000u;
                const uint32_t len = runs[i] & 0x7FFFu;
                if (high && len == 0x7FFFu) { high_carry += len; continue; }
                const uint32_t us = ((high ? high_carry : 0) + len) * kSampleUs;
                if (high) high_carry = 0;
                s_sink(high ? (int32_t)us : -(int32_t)us, s_ctx);
            }
        }
        board_lora_lend_lock();
        rx_op(0, nullptr, 0, nullptr);
        board_lora_iq_reset_locked();                    /* the routing and the program go */
        board_lora_lend_unlock();
        /* One line a session; the drop count is the slicer outrunning the polls. */
        ESP_LOGI(TAG, "RX %lu Hz %llu ms: %lu runs, %lu dropped, %lu buffers, %lu overruns, "
                      "handler end %lu B, floor %lu/256, peak %lu%s",
                 (unsigned long)s_hz, (unsigned long long)((esp_timer_get_time() - t0) / 1000),
                 (unsigned long)st.runs, (unsigned long)st.drops, (unsigned long)st.bufs,
                 (unsigned long)st.overruns, (unsigned long)st.isr_max, (unsigned long)st.floor_q8,
                 (unsigned long)st.peak, e ? ", failed" : "");
        if (st.drops || st.overruns) s_restarts = s_restarts + 1;
        if (e && !s_stop) {
            s_restarts = s_restarts + 1;
            ESP_LOGW(TAG, "receiver ended (%d), set up again (%lu)", e, (unsigned long)s_restarts);
            vTaskDelay(pdMS_TO_TICKS(5));
        }
    }
    s_rssi = -127.0f;
    board_lora_lend_give();
    if (failed >= kSetupTries && !s_stop) {
        ESP_LOGW(TAG, "the chip's program did not start; the P4 slices instead");
        s_on = false;
        if (s_fallback) s_fallback(s_hz);
    }
    s_task = NULL;
    vTaskDelete(NULL);
}

bool board_lora_ook_rx_start(uint32_t frequency_hz, board_lora_run_sink sink, void *ctx,
                             board_lora_rx_fallback fallback)
{
    if (s_on) board_lora_ook_rx_stop();
    if (s_task || !board_lora_spectrum_available() || !board_lora_lend_chip()) return false;
    s_hz = frequency_hz;
    s_sink = sink;
    s_ctx = ctx;
    s_fallback = fallback;
    s_restarts = 0;
    s_rssi = -127.0f;
    s_stop = false;
    if (xTaskCreatePinnedToCore(rx_task, "lora_ook", 4096, NULL, 4, &s_task, 1) != pdPASS) {
        s_task = NULL;
        return false;
    }
    s_on = true;
    return true;
}

/* Waits for the task even when it is no longer receiving: a fallback it is
 * starting is in by the time this returns, for the caller to stop. */
void board_lora_ook_rx_stop(void)
{
    if (!s_on && !s_task) return;
    s_on = false;
    s_stop = true;
    for (int i = 0; i < 100 && s_task; i++) vTaskDelay(pdMS_TO_TICKS(10));
    s_sink = nullptr;
}

bool board_lora_ook_rx_running(void) { return s_on; }
float board_lora_ook_rx_rssi(void) { return s_on ? s_rssi : -127.0f; }
uint32_t board_lora_ook_rx_restarts(void) { return s_restarts; }

/* --- transmit --------------------------------------------------------------- */

/* The run table: the RAM bank lr2021-re's FFT captures into, idle while the
 * radio transmits. 4096 runs; a list that needs more goes the other way. */
static constexpr uint32_t kTable = 0x804000;
static constexpr unsigned kTableRuns = 4096;
/* The CPU runs at 32 MHz in TX; the loop's own cost per run is taken off its
 * delay (measured on V1, docs/apps/SUBGHZ.md §8). */
static constexpr uint16_t kCyclesPerUs = 32;
static constexpr uint16_t kRunOverhead = 26;
/* Interrupts are off for a call, and the host's BUSY wait gives up after ~1 s:
 * a call plays at most this much, ending on its longest run (which the next
 * call's latency stretches). */
static constexpr uint32_t kCallUs = 200000;

static uint16_t *s_table;

/* The pulse list as table runs; 0 when it does not fit. */
static size_t to_runs(const int32_t *pulses, size_t count)
{
    size_t n = 0;
    for (size_t i = 0; i < count; i++) {
        const int32_t v = pulses[i];
        if (!v) continue;
        uint32_t us = v > 0 ? (uint32_t)v : (uint32_t)(-(int64_t)v);
        const uint16_t hi = v > 0 ? 0x8000u : 0;
        while (us) {
            const uint32_t m = us > 0x7FFFu ? 0x7FFFu : us;
            us -= m;
            if (n == kTableRuns) return 0;
            s_table[n++] = (uint16_t)(hi | m);
        }
    }
    return n;
}

static int table_write_locked(size_t n)
{
    const unsigned words = (unsigned)((n + 1) / 2);
    int e = 0;
    for (unsigned i = 0; !e && i < words; i += 32) {
        uint32_t w[32];
        const unsigned m = words - i > 32 ? 32 : words - i;
        for (unsigned j = 0; j < m; j++) {
            const size_t a = 2 * (i + j);
            w[j] = (uint32_t)s_table[a] | (a + 1 < n ? (uint32_t)s_table[a + 1] << 16 : 0);
        }
        e = lr_pram_write(kTable + 4 * i, w, m);
    }
    for (unsigned i = 0; !e && i < words; i += 32) {
        uint32_t w[32];
        const unsigned m = words - i > 32 ? 32 : words - i;
        e = lr_pram_read(kTable + 4 * i, w, m);
        for (unsigned j = 0; !e && j < m; j++) {
            const size_t a = 2 * (i + j);
            const uint32_t want = (uint32_t)s_table[a] | (a + 1 < n ? (uint32_t)s_table[a + 1] << 16 : 0);
            if (w[j] != want) e = LR2021_IQ_DATA;
        }
    }
    return e;
}

/* The carrier's set-up, as board_lora_ook_tx's without the modem: the LF PA,
 * a front-end calibration at the carrier (before the program is loaded). */
static int tx_setup_locked(uint32_t hz, int8_t dbm)
{
    auto &r = *board_lora_lend_chip();
    lr20xx_radio_common_pa_cfg_t pa = {};
    pa.pa_sel = LR20XX_RADIO_COMMON_PA_SEL_LF;
    pa.pa_lf_mode = LR20XX_RADIO_COMMON_PA_LF_MODE_FSM;
    pa.pa_lf_duty_cycle = 4;
    pa.pa_lf_slices = 2;
    pa.pa_hf_duty_cycle = 16;
    const lr20xx_radio_common_front_end_calibration_value_t cal = {LR20XX_RADIO_COMMON_RX_PATH_LF, hz};
    auto ok = [](lr20xx_status_t s) { return s == LR20XX_STATUS_OK; };
    int e = clear_program();
    if (!e && !(ok(r.Invoke(lr20xx_system_set_standby_mode, LR20XX_SYSTEM_STANDBY_MODE_XOSC)) &&
                ok(r.Invoke(lr20xx_system_set_dio_irq_cfg, LR20XX_SYSTEM_DIO_11, LR20XX_SYSTEM_IRQ_NONE)) &&
                ok(r.Invoke(lr20xx_radio_common_set_pkt_type, LR20XX_RADIO_COMMON_PKT_TYPE_FSK)) &&
                ok(r.Invoke(lr20xx_radio_common_calibrate_front_end_helper, &cal, (uint8_t)1)) &&
                ok(r.Invoke(lr20xx_radio_common_set_rf_freq, hz)) &&
                ok(r.Invoke(lr20xx_radio_common_set_pa_cfg, &pa)) &&
                ok(r.Invoke(lr20xx_radio_common_select_pa, LR20XX_RADIO_COMMON_PA_SEL_LF)) &&
                ok(r.Invoke(lr20xx_radio_common_set_tx_params, (int8_t)(dbm * 2),
                            LR20XX_RADIO_COMMON_RAMP_48_US))))
        e = LR2021_IQ_IO;
    if (!e) e = load();
    return e;
}

/* Sub-command 4 sent, its answer not waited for: the next command's BUSY wait
 * is the end of the call, and the bus is free meanwhile. */
static int fsk_call_locked(size_t first, size_t n, uint32_t step, uint8_t flags)
{
    const uint32_t tab = kTable + 2 * (uint32_t)first;
    const uint8_t cmd[2] = {0x01, 0x2D};
    const uint8_t p[16] = {4,
                           (uint8_t)(n >> 8), (uint8_t)n,
                           (uint8_t)(kCyclesPerUs >> 8), (uint8_t)kCyclesPerUs,
                           (uint8_t)(kRunOverhead >> 8), (uint8_t)kRunOverhead,
                           (uint8_t)(step >> 24), (uint8_t)(step >> 16), (uint8_t)(step >> 8), (uint8_t)step,
                           (uint8_t)(tab >> 24), (uint8_t)(tab >> 16), (uint8_t)(tab >> 8), (uint8_t)tab,
                           flags};
    auto *r = board_lora_lend_chip();
    return lr20xx_hal_write(r->context(), cmd, 2, p, sizeof p) == LR20XX_HAL_STATUS_OK ? 0 : LR2021_IQ_IO;
}

board_lora_pll_result board_lora_pll_fsk_tx(uint32_t hz, int8_t dbm, uint32_t dev_hz,
                                            const int32_t *pulses, size_t count)
{
    if (!pulses || count < 2 || !dev_hz || !board_lora_spectrum_available()) return BOARD_LORA_PLL_UNTRIED;
    if (!s_table) s_table = (uint16_t *)heap_caps_malloc(2 * kTableRuns, MALLOC_CAP_SPIRAM);
    if (!s_table) return BOARD_LORA_PLL_UNTRIED;
    const size_t n = to_runs(pulses, count);
    if (!n) return BOARD_LORA_PLL_UNTRIED;
    const uint32_t step = (uint32_t)(((uint64_t)dev_hz * 1048576u + 500000u) / 1000000u);

    board_lora_ook_rx_stop();                            /* in case it was listening */
    board_lora_iq_stop();
    if (!board_lora_lend_take(nullptr)) return BOARD_LORA_PLL_UNTRIED;

    board_lora_lend_lock();
    int e = tx_setup_locked(hz, dbm);
    if (!e) e = table_write_locked(n);
    const uint8_t freq[4] = {(uint8_t)(hz >> 24), (uint8_t)(hz >> 16), (uint8_t)(hz >> 8), (uint8_t)hz};
    const uint8_t cw = 2;
    if (!e) e = lr_pram_put(0x0200, freq, sizeof freq);
    if (!e) e = lr_pram_put(0x020E, &cw, 1);           /* SetTxTestMode: the carrier */
    board_lora_lend_unlock();
    const bool keyed = !e;

    const int64_t t0 = esp_timer_get_time();
    unsigned calls = 0;
    size_t i = 0;
    while (!e && i < n) {
        /* Up to kCallUs of runs, cut after the longest one in its second half. */
        size_t j = i;
        uint32_t us = 0;
        while (j < n && (j == i || us + (s_table[j] & 0x7FFFu) <= kCallUs)) us += s_table[j++] & 0x7FFFu;
        size_t cut = j;
        if (j < n) {
            uint32_t best = 0, acc = 0;
            for (size_t k = i; k < j; k++) {
                acc += s_table[k] & 0x7FFFu;
                if (acc >= us / 2 && (s_table[k] & 0x7FFFu) >= best) { best = s_table[k] & 0x7FFFu; cut = k + 1; }
            }
        }
        uint32_t call_us = 0;
        for (size_t k = i; k < cut; k++) call_us += s_table[k] & 0x7FFFu;
        const uint8_t flags = (uint8_t)((i == 0 ? 1 : 0) | (cut == n ? 2 : 0));
        board_lora_lend_lock();
        e = fsk_call_locked(i, cut - i, step, flags);
        board_lora_lend_unlock();
        calls++;
        i = cut;
        /* Sleep through most of it; the next command waits out the rest. */
        if (call_us > 3000) vTaskDelay(pdMS_TO_TICKS(call_us / 1000 - 2));
    }
    const int64_t t1 = esp_timer_get_time();

    board_lora_lend_lock();
    const uint8_t stby = 0;
    if (!e) e = lr_pram_put(0x0128, &stby, 1);           /* the carrier off, after the last call */
    const int64_t t2 = esp_timer_get_time();
    if (keyed && !e && !lr_pram_hello(kMagic)) e = LR2021_IQ_DATA;
    board_lora_iq_reset_locked();                        /* the program goes */
    board_lora_lend_unlock();
    board_lora_lend_give();

    uint64_t total = 0;
    for (size_t k = 0; k < n; k++) total += s_table[k] & 0x7FFFu;
    ESP_LOGI(TAG, "FSK TX %lu Hz +/-%lu Hz %d dBm: %u runs, %u calls, list %llu us, played %lld us, %s (%d)",
             (unsigned long)hz, (unsigned long)dev_hz, dbm, (unsigned)n, calls, (unsigned long long)total,
             (long long)(t2 - t0), !e ? "done" : keyed ? "failed" : "not started", e);
    (void)t1;
    if (!e) return BOARD_LORA_PLL_SENT;
    return keyed ? BOARD_LORA_PLL_FAILED : BOARD_LORA_PLL_UNTRIED;
}
