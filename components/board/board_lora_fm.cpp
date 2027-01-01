/* The LR2021's own CPU as the walkie's FM receiver: board_lora_fm.h has the
 * contract, components/board/pram/radio.c (entry 5) the program. */
#include "board_lora_fm.h"

#include <string.h>

#include "board.h"
#include "board_lora_iq.h"
#include "board_lora_lend.h"
#include "board_lora_pram.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"

extern "C" {
#include "lr2021_iq.h"
}

static const char *TAG = "lora_fm";

static constexpr uint8_t kEntry = 5;
static constexpr uint32_t kRing = 0x807B60;        /* radio.c: FRING */
static constexpr unsigned kRingN = 512;            /* fm_rx.h: FM_RING_N, 32.8 ms */
static constexpr uint16_t kFifoBuffer = 240;       /* bytes: 60 pairs, 0.48 ms at 125 kS/s */
static constexpr uint32_t kPollMs = 10;            /* the ring holds 32.8 ms */
static constexpr int64_t kRssiPeriodUs = 50000;
static constexpr int kSetupTries = 3;

static TaskHandle_t s_task;
static volatile bool s_stop;
static volatile bool s_on;
static uint32_t s_hz;
static board_lora_fm_sink s_sink;
static void *s_ctx;
static board_lora_fm_fallback s_fallback;
static volatile float s_rssi = -127.0f;
static volatile uint32_t s_restarts;

struct FmStatus {
    uint32_t head, tail, drops, bufs, overruns, isr_max, maxl, pw_lo, pw_hi, pn, mode, vbase;
};

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static int fm_op(uint8_t op, const uint8_t *more, size_t n, FmStatus *st)
{
    uint8_t p[8] = {op};
    if (n > sizeof p - 1) {
        return LR2021_IQ_ARGUMENT;
    }
    if (n) {
        memcpy(p + 1, more, n);
    }
    uint8_t r[48];
    const int e = lr_pram_call(kEntry, p, n + 1, r, sizeof r);
    if (!e && st) {
        uint32_t w[12];
        for (unsigned i = 0; i < 12; i++) {
            w[i] = le32(r + 4 * i);
        }
        static_assert(sizeof(FmStatus) == sizeof w, "FmStatus is the answer's 12 words");
        memcpy(st, w, sizeof w);
    }
    return e;
}

static int setup_locked(uint32_t hz)
{
    int e = lr_radio_rx_setup(hz);
    const uint8_t start[2] = {(uint8_t)(kFifoBuffer >> 8), (uint8_t)kFifoBuffer};
    FmStatus st = {};
    if (!e) {
        e = fm_op(1, start, sizeof start, &st);
    }
    if (!e && (!st.vbase || st.mode != 2)) {
        e = LR2021_IQ_DATA;   /* the handler did not go in */
    }
    return e;
}

/* One poll of the program under the lend lock: its status, the new samples and, now and then, the RSSI. */
static int poll_locked(uint32_t tail, FmStatus *st, int16_t *audio, uint32_t *n, int64_t *rssi_at)
{
    const uint8_t t[4] = {(uint8_t)(tail >> 24), (uint8_t)(tail >> 16), (uint8_t)(tail >> 8), (uint8_t)tail};
    int e = fm_op(2, t, sizeof t, st);
    *n = 0;
    if (!e && st->head - tail > kRingN) {
        e = LR2021_IQ_DATA;
    }
    if (!e) {
        *n = st->head - tail;
        if (*n) {
            e = lr_pram_ring16_read(kRing, kRingN, tail, st->head, (uint16_t *)audio);
        }
    }
    const int64_t now = esp_timer_get_time();
    if (!e && now - *rssi_at >= kRssiPeriodUs) {
        uint8_t raw[2] = {0};
        if (!lr_pram_get(0x020B, nullptr, 0, raw, 2) && raw[0]) {
            s_rssi = -(float)raw[0] - 0.5f * (float)(raw[1] & 1);
        }
        *rssi_at = now;
    }
    return e;
}

static void session_end(const FmStatus *st, int e, int64_t t0, int64_t bus_us, uint32_t polls)
{
    const int64_t ms = (esp_timer_get_time() - t0) / 1000;
    /* One line a session: drops are the polls falling behind, overruns the
     * handler. The bus share is the poll's time with the radio held. */
    ESP_LOGI(TAG,
        "RX %lu Hz %lld ms: %lu samples, %lu dropped, %lu buffers, %lu overruns, "
        "handler end %lu B, bus %lld us/poll%s",
        (unsigned long)s_hz, (long long)ms, (unsigned long)st->head, (unsigned long)st->drops,
        (unsigned long)st->bufs, (unsigned long)st->overruns, (unsigned long)st->isr_max,
        (long long)(polls ? bus_us / polls : 0), e ? ", failed" : "");
    if (st->drops || st->overruns) {
        s_restarts = s_restarts + 1;
    }
    if (e && !s_stop) {
        s_restarts = s_restarts + 1;
        ESP_LOGW(TAG, "receiver ended (%d), set up again (%lu)", e, (unsigned long)s_restarts);
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}

static void rx_task(void *)
{
    static int16_t audio[kRingN];
    if (!board_lora_lend_take(&s_stop)) {
        ESP_LOGW(TAG, "the LR2021 could not be borrowed");
        s_task = NULL;
        vTaskDeleteWithCaps(NULL);
        return;
    }
    int failed = 0;
    while (!s_stop && failed < kSetupTries) {
        board_lora_lend_lock();
        int e = setup_locked(s_hz);
        board_lora_lend_unlock();
        failed = e ? failed + 1 : 0;
        uint32_t tail = 0;
        uint32_t pn = 0;
        uint64_t pw = 0;
        int64_t rssi_at = 0;
        int64_t t0 = esp_timer_get_time();
        int64_t bus_us = 0;
        uint32_t polls = 0;
        FmStatus st = {};
        while (!e && !s_stop) {
            vTaskDelay(pdMS_TO_TICKS(kPollMs));
            const int64_t b0 = esp_timer_get_time();
            board_lora_lend_lock();
            uint32_t n = 0;
            e = poll_locked(tail, &st, audio, &n, &rssi_at);
            board_lora_lend_unlock();
            bus_us += esp_timer_get_time() - b0;
            polls++;
            if (e) {
                break;
            }
            tail += n;
            /* The power sum runs on; this poll's share is the difference. */
            const uint64_t sum = (uint64_t)st.pw_hi << 32 | st.pw_lo;
            const uint64_t dsum = sum - pw;
            const uint32_t dn = st.pn - pn;
            pw = sum;
            pn = st.pn;
            if (s_sink && (n || dn)) {
                s_sink(audio, n, dsum, dn, s_ctx);
            }
        }
        board_lora_lend_lock();
        fm_op(0, nullptr, 0, nullptr);
        board_lora_iq_reset_locked();                    /* the routing and the program go */
        board_lora_lend_unlock();
        session_end(&st, e, t0, bus_us, polls);
    }
    s_rssi = -127.0f;
    board_lora_lend_give();
    if (failed >= kSetupTries && !s_stop) {
        ESP_LOGW(TAG, "the chip's program did not start; the P4 demodulates instead");
        s_on = false;
        if (s_fallback) {
            s_fallback(s_hz);
        }
    }
    s_task = NULL;
    vTaskDeleteWithCaps(NULL);
}

bool board_lora_fm_rx_start(
    uint32_t frequency_hz, board_lora_fm_sink sink, void *ctx, board_lora_fm_fallback fallback)
{
    if (s_on) {
        board_lora_fm_rx_stop();
    }
    if (s_task || !board_lora_spectrum_available() || !board_lora_lend_chip()) {
        return false;
    }
    s_hz = frequency_hz;
    s_sink = sink;
    s_ctx = ctx;
    s_fallback = fallback;
    s_restarts = 0;
    s_rssi = -127.0f;
    s_stop = false;
    /* The stack out of LP RAM, where a plain xTaskCreate may put it and each
     * access is so slow that the chip's ring overruns between two polls. */
    if (xTaskCreatePinnedToCoreWithCaps(
            rx_task, "lora_fm", 4096, NULL, 4, &s_task, 1, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA) != pdPASS &&
        xTaskCreatePinnedToCoreWithCaps(rx_task, "lora_fm", 4096, NULL, 4, &s_task, 1, MALLOC_CAP_SPIRAM) != pdPASS) {
        s_task = NULL;
        return false;
    }
    s_on = true;
    return true;
}

void board_lora_fm_rx_stop(void)
{
    if (!s_on && !s_task) {
        return;
    }
    s_on = false;
    s_stop = true;
    for (int i = 0; i < 100 && s_task; i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    s_sink = nullptr;
}

bool board_lora_fm_rx_running(void)
{
    return s_on;
}
float board_lora_fm_rx_rssi(void)
{
    return s_on ? s_rssi : -127.0f;
}
uint32_t board_lora_fm_rx_restarts(void)
{
    return s_restarts;
}
