/* board_sx1262_iq.h has the contract, sx1262_band.h the arithmetic. */
#include "board_sx1262_iq.h"

#include <math.h>

#include <algorithm>

#include "board.h"
#include "board_lora_lend.h"
#include "board_sx1262_spi.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "radio_bus.h"
#include "sx1262_band.h"
#include "sx1262_sign_cap.h"
#include "sx126x/sx126x_context.h"
#include "sx126x/sx126x_driver.h"

using usp_cpp_bus_driver::Sx126xContext;

static const char *TAG = "sx1262_iq";

static constexpr size_t kPairs = SX_CAP_WIDE / SX_BAND_BYTES;
static_assert(2 * kPairs <= BOARD_IQ_BLOCK_MAX);
static constexpr int64_t kQuietPeekUs = 250000, kAnyPeekUs = 2000000;
static constexpr uint32_t kSettleUs = 500;
static constexpr int kTries = 3;
/* A clean carrier's length, squared (sx1262_band.h). */
static constexpr float kFull = 90.0f * 90.0f;

static TaskHandle_t volatile s_task;
static volatile bool s_stop, s_quiet;
static volatile board_iq_state_t s_state;
static volatile uint32_t s_want_hz, s_restarts;
static volatile float s_rssi = -127.0f;
static board_iq_sink s_sink;
static void *s_ctx;

struct Stats {
    uint32_t blocks, peeks, dsp_us, peek_us;
};

static bool setup_locked(const void *c, uint32_t hz)
{
    sx126x_mod_params_gfsk_t m = {};
    /* Nothing is decoded; the rate only has to suit the filter. */
    m.br_in_bps = 50000;
    m.fdev_in_hz = 25000;
    m.pulse_shape = SX126X_GFSK_PULSE_SHAPE_OFF;
    m.bw_dsb_param = SX126X_GFSK_BW_467000;
    const uint16_t mhz = (uint16_t)(hz / 1000000u);
    return sx126x_set_standby(c, SX126X_STANDBY_CFG_XOSC) == SX126X_STATUS_OK &&
           sx126x_set_dio_irq_params(c, SX126X_IRQ_NONE, SX126X_IRQ_NONE, SX126X_IRQ_NONE, SX126X_IRQ_NONE) ==
               SX126X_STATUS_OK &&
           sx126x_set_pkt_type(c, SX126X_PKT_TYPE_GFSK) == SX126X_STATUS_OK &&
           sx126x_set_gfsk_mod_params(c, &m) == SX126X_STATUS_OK &&
           sx126x_cal_img_in_mhz(c, (uint16_t)(mhz - 5u), (uint16_t)(mhz + 5u)) == SX126X_STATUS_OK &&
           sx126x_set_standby(c, SX126X_STANDBY_CFG_XOSC) == SX126X_STATUS_OK &&
           sx126x_set_rf_freq(c, hz + (uint32_t)SX_BAND_OFFSET) == SX126X_STATUS_OK &&
           sx126x_set_rx_with_timeout_in_rtc_step(c, SX126X_RX_CONTINUOUS) == SX126X_STATUS_OK;
}

/* The level from a block's power. The whole is constant, so a signal shows as
 * the window's share growing over what the noise alone holds of it. */
static void level(const int8_t *iq, float noise_dbm, bool quiet)
{
    static float s_share;       /* of noise alone */
    int32_t sum = 0;
    for (size_t k = 0; k < 2 * kPairs; k++) {
        sum += iq[k] * iq[k];
    }
    const float share = (float)sum / ((float)kPairs * kFull);
    if (quiet) {
        s_share = s_share > 0.0f ? s_share + (share - s_share) * 0.05f : share;
    }
    const float over = std::clamp((share - s_share) / std::max(1.0f - share, 0.01f), 0.0f, 100.0f);
    s_rssi = noise_dbm + 10.0f * log10f(1.0f + over);
}

/* On one frequency until told otherwise. The radio's lock is free while this
 * runs: the chip is lent, and the bus is what it holds. */
static bool stream(Sx126xContext *c, uint32_t hz, sx_band_t *dsp, Stats *st)
{
    static int8_t s_iq[2 * kPairs];
    board_lora_lend_lock();
    const bool ready = setup_locked(c, hz);
    esp_rom_delay_us(kSettleUs);
    float noise = sx1262_read_rssi_locked(c);
    board_lora_lend_unlock();
    if (!ready || isnan(noise)) {
        return false;
    }
    s_rssi = noise;
    sx_band_init(dsp);
    radio_bus_lock();
    uint8_t was = 0;
    if (!sx1262_pins_signs(c, &was)) {
        sx1262_pins_back(c, was);
        radio_bus_unlock();
        return false;
    }
    sx_cap_start(SX1262_MISO_PIN, c->busy_pin, SX_BAND_PHOTOS);
    s_state = BOARD_IQ_RUNNING;
    int64_t peek = esp_timer_get_time();
    int64_t alive = peek;
    bool ok = true;
    bool lost = false;
    bool first = true;
    while (ok && !lost && !s_stop && s_want_hz == hz) {
        vTaskDelay(pdMS_TO_TICKS(5));
        const int64_t now = esp_timer_get_time();
        while (const uint8_t *p = sx_cap_next(&lost)) {
            alive = now;
            const int64_t a = esp_timer_get_time();
            const bool whole = sx_band_block(dsp, p, SX_CAP_WIDE, s_iq);
            st->dsp_us += (uint32_t)(esp_timer_get_time() - a);
            st->blocks++;
            sx_cap_done();
            if (whole) {
                level(s_iq, noise, s_quiet);
                s_sink(s_iq, sizeof s_iq, hz, first, s_ctx);
            }
            first = !whole;
        }
        if (now - alive > 100000) {
            ok = false; /* the DMA stopped */
        } else if (now - peek >= (s_quiet ? kQuietPeekUs : kAnyPeekUs)) {
            peek = now;
            st->peeks++;
            const bool quiet = s_quiet;
            const int64_t a = esp_timer_get_time();
            ok = sx1262_pins_put(c, was);
            const float at = sx1262_read_rssi_locked(c);
            radio_bus_unlock();
            radio_bus_lock();
            ok = sx1262_pins_put(c, SX1262_PINS_SIGNS) && ok;
            st->peek_us = std::max(st->peek_us, (uint32_t)(esp_timer_get_time() - a));
            if (quiet && !isnan(at)) {
                noise += (at - noise) * 0.25f; /* one reading of noise moves several dB */
            }
        }
    }
    sx_cap_stop();
    const bool back = sx1262_pins_back(c, was);
    radio_bus_unlock();
    return ok && back && !lost;
}

static void iq_task(void *)
{
    /* Internal: every photograph goes through its table. */
    auto *dsp = static_cast<sx_band_t *>(heap_caps_malloc(sizeof(sx_band_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    const bool ring = dsp && sx_cap_open(SX_CAP_WIDE);
    const bool lent = ring && board_lora_lend_take(&s_stop);
    Sx126xContext *c = lent ? sx1262_chip() : nullptr;
    int failed = 0;
    while (c && !s_stop && failed < kTries) {
        const uint32_t hz = s_want_hz;
        Stats st = {};
        const int64_t t0 = esp_timer_get_time();
        const bool ok = stream(c, hz, dsp, &st);
        const int64_t ms = (esp_timer_get_time() - t0) / 1000;
        ESP_LOGI(TAG, "%lu Hz %lld ms: %lu blocks, %lu reads (%lu us), DSP %lu ms%s", (unsigned long)hz, (long long)ms,
            (unsigned long)st.blocks, (unsigned long)st.peeks, (unsigned long)st.peek_us,
            (unsigned long)(st.dsp_us / 1000), ok ? "" : ", cut");
        if (!ok) {
            s_restarts = s_restarts + 1;
            failed = ms > 1000 ? 1 : failed + 1;
            vTaskDelay(pdMS_TO_TICKS(5));
        }
    }
    if (c) {
        board_lora_lend_lock();
        sx126x_set_standby(c, SX126X_STANDBY_CFG_XOSC);
        board_lora_lend_unlock();
    }
    if (lent) {
        board_lora_lend_give();
    } else {
        ESP_LOGW(TAG, "%s", ring ? "the SX1262 could not be borrowed" : "no memory or DMA channel");
    }
    if (ring) {
        sx_cap_close();
    }
    heap_caps_free(dsp);
    s_rssi = -127.0f;
    s_state = s_stop ? BOARD_IQ_OFF : BOARD_IQ_FAILED;
    s_task = nullptr;
    vTaskDeleteWithCaps(nullptr);
}

bool sx1262_iq_start(uint32_t hz, board_iq_sink sink, void *ctx)
{
    if (s_task || !sink || board_lora_kind() != BOARD_LORA_SX1262 || !sx1262_spi_ready()) {
        return false;
    }
    s_sink = sink;
    s_ctx = ctx;
    s_want_hz = hz;
    s_restarts = 0;
    s_rssi = -127.0f;
    s_quiet = true;
    s_stop = false;
    s_state = BOARD_IQ_STARTING;
    /* Core 1, away from LVGL. The stack out of LP RAM, as board_sx1262_ook.cpp's. */
    if (xTaskCreatePinnedToCoreWithCaps(iq_task, "sx1262_iq", 4096, nullptr, 8, const_cast<TaskHandle_t *>(&s_task), 1,
            MALLOC_CAP_SPIRAM) != pdPASS) {
        s_task = nullptr;
        s_state = BOARD_IQ_OFF;
        return false;
    }
    return true;
}

void sx1262_iq_tune(uint32_t hz)
{
    s_want_hz = hz;
}

void sx1262_iq_stop(void)
{
    s_stop = true;
    for (int i = 0; i < 400 && s_task; i++) {
        vTaskDelay(pdMS_TO_TICKS(5));
    }
    s_state = BOARD_IQ_OFF;
}

board_iq_state_t sx1262_iq_state(void)
{
    return s_state;
}

void sx1262_iq_quiet(bool quiet)
{
    s_quiet = quiet;
}

float sx1262_iq_rssi(void)
{
    return s_rssi;
}

uint32_t sx1262_iq_restarts(void)
{
    return s_restarts;
}
