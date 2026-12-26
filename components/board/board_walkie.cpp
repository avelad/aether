/* The LoRa radio as a PMR446 walkie talkie: board_walkie.h has the contract.
 * The LR2021 is driven from here and board_lora_fm.cpp; V1's SX1262, which
 * takes a different method both ways, from board_sx1262_fm.cpp. */
#include "board_walkie.h"

#include "board.h"

#include <string.h>

#include "board_lora_fm.h"
#include "board_lora_iq.h"
#include "board_lora_lend.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lilygo_device_driver.h"
#include "sdkconfig.h"

extern "C" {
#include "lr20xx_radio_common.h"
#include "lr20xx_radio_fifo.h"
#include "lr20xx_radio_fsk.h"
#include "lr20xx_system.h"
}

/* Only V1 can carry an SX1262. */
#if defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4) && \
    !defined(CONFIG_LILYGO_DEVICE_DRIVER_DEVICE_VERSION_V2)
#include "board_sx1262_fm.h"
#define WALKIE_SX1262 1
#else
#define WALKIE_SX1262 0
#endif

using usp_cpp_bus_driver::Lr20xx;

static const char *TAG = "walkie";

static constexpr uint32_t kBitRate = 100000;
static constexpr uint16_t kFdevHz = 2500;
static constexpr uint16_t kPacketBytes = 60000;   /* 4.8 s; the chip allows 65535 */
static constexpr uint16_t kFifoBytes = 256;
/* A transmission nobody ends is a fault, not a long talk. */
static constexpr int64_t kHardLimitUs = 10ll * 60 * 1000000;

bool board_walkie_available(void)
{
    return (board_lora_spectrum_available() || (WALKIE_SX1262 && board_lora_kind() == BOARD_LORA_SX1262)) &&
           board_audio_ready();
}

bool board_walkie_mesh_paused(void)
{
    return board_lora_lent_from_mesh();
}

static board_walkie_rx_sink s_rx_sink;
static void *s_rx_ctx;
static portMUX_TYPE s_pw_mux = portMUX_INITIALIZER_UNLOCKED;
static uint64_t s_pw_sum;
static uint32_t s_pw_n;
static volatile bool s_fm;

static void fm_sink(const int16_t *audio, size_t n, uint64_t power_sum, uint32_t power_n, void *)
{
    portENTER_CRITICAL(&s_pw_mux);
    s_pw_sum += power_sum;
    s_pw_n += power_n;
    portEXIT_CRITICAL(&s_pw_mux);
    const board_walkie_rx_sink sink = s_rx_sink;
    if (sink && n) {
        sink(BOARD_WALKIE_RX_FM16, (const uint8_t *)audio, n * sizeof *audio, s_rx_ctx);
    }
}

static void iq_sink(const uint8_t *iq, size_t bytes, void *)
{
    const board_walkie_rx_sink sink = s_rx_sink;
    if (sink) {
        sink(BOARD_WALKIE_RX_IQ16, iq, bytes, s_rx_ctx);
    }
}

/* The chip's program did not start: the P4 demodulates the stream. */
static void fm_fallback(uint32_t hz)
{
    s_fm = false;
    if (!board_lora_iq_start(hz, iq_sink, nullptr)) {
        ESP_LOGW(TAG, "neither the chip's receiver nor the I/Q stream started");
    }
}

bool board_walkie_rx_start(uint32_t hz, board_walkie_rx_sink sink, void *ctx)
{
    s_rx_sink = sink;
    s_rx_ctx = ctx;
    portENTER_CRITICAL(&s_pw_mux);
    s_pw_sum = 0;
    s_pw_n = 0;
    portEXIT_CRITICAL(&s_pw_mux);
    s_fm = true;
#if WALKIE_SX1262
    if (board_lora_kind() == BOARD_LORA_SX1262) {
        return board_sx1262_fm_rx_start(hz, fm_sink, nullptr);
    }
#endif
    if (board_lora_fm_rx_start(hz, fm_sink, nullptr, fm_fallback)) {
        return true;
    }
    s_fm = false;
    return board_lora_iq_start(hz, iq_sink, nullptr);
}

void board_walkie_rx_stop(void)
{
#if WALKIE_SX1262
    board_sx1262_fm_rx_stop();
#endif
    board_lora_fm_rx_stop();
    board_lora_iq_stop();
    s_rx_sink = nullptr;
}

bool board_walkie_rx_running(void)
{
#if WALKIE_SX1262
    if (board_sx1262_fm_rx_running()) {
        return true;
    }
#endif
    return board_lora_fm_rx_running() || board_lora_iq_running();
}
float board_walkie_rssi(void)
{
#if WALKIE_SX1262
    if (board_lora_kind() == BOARD_LORA_SX1262) {
        return board_sx1262_fm_rx_rssi();
    }
#endif
    return board_lora_fm_rx_running() ? board_lora_fm_rx_rssi() : board_lora_iq_rssi();
}
uint32_t board_walkie_rx_restarts(void)
{
#if WALKIE_SX1262
    if (board_lora_kind() == BOARD_LORA_SX1262) {
        return board_sx1262_fm_rx_restarts();
    }
#endif
    return board_lora_fm_rx_restarts() + board_lora_iq_restarts();
}

bool board_walkie_rx_take_power(double *sum, uint32_t *n)
{
    if (!s_fm) {
        return false;
    }
    portENTER_CRITICAL(&s_pw_mux);
    *sum = (double)s_pw_sum;
    *n = s_pw_n;
    s_pw_sum = 0;
    s_pw_n = 0;
    portEXIT_CRITICAL(&s_pw_mux);
    return true;
}

static bool irq_of(Lr20xx &r, uint32_t *irq)
{
    lr20xx_system_stat1_t s1 = {};
    lr20xx_system_stat2_t s2 = {};
    lr20xx_system_irq_mask_t m = LR20XX_SYSTEM_IRQ_NONE;
    if (r.Invoke(lr20xx_system_get_status, &s1, &s2, &m) != LR20XX_STATUS_OK) {
        return false;
    }
    *irq = (uint32_t)m;
    return true;
}

/* Everything up to but not including the first bytes and set_tx. Radio lock held. */
static bool configure_tx(Lr20xx &r, uint32_t hz, int dbm)
{
    lr20xx_radio_fsk_mod_params_t m = {};
    m.bitrate_unit = LR20XX_RADIO_FSK_MOD_PARAMS_BR_IN_BPS;
    m.bitrate = kBitRate;
    m.pulse_shape = LR20XX_RADIO_FSK_PULSE_SHAPE_GAUSSIAN_BT_1_0;
    m.bw = LR20XX_RADIO_FSK_COMMON_RX_BW_476_000_HZ;
    m.fdev_in_hz = kFdevHz;

    lr20xx_radio_fsk_pkt_params_t p = {};
    p.pbl_length_in_bit = 16;
    p.preamble_detector = LR20XX_RADIO_FSK_PREAMBLE_DETECTOR_DISABLED;
    p.address_filtering = LR20XX_RADIO_FSK_ADDRESS_FILTERING_DISABLED;
    p.header_mode = LR20XX_RADIO_FSK_HEADER_IMPLICIT;
    p.payload_length_unit = LR20XX_RADIO_FSK_PAYLOAD_LENGTH_IN_BYTE;
    p.payload_length = kPacketBytes;
    p.crc = LR20XX_RADIO_FSK_CRC_OFF;
    p.whitening = LR20XX_RADIO_FSK_WHITENING_OFF;

    const uint8_t sync[LR20XX_RADIO_FSK_SYNCWORD_LENGTH] = {0, 0, 0, 0, 0, 0, 0, 0xAA};
    const lr20xx_radio_common_front_end_calibration_value_t cal = {LR20XX_RADIO_COMMON_RX_PATH_LF, hz};

    lr20xx_radio_common_pa_cfg_t pa = {};
    pa.pa_sel = LR20XX_RADIO_COMMON_PA_SEL_LF;
    pa.pa_lf_mode = LR20XX_RADIO_COMMON_PA_LF_MODE_FSM;
    pa.pa_lf_duty_cycle = 4;
    pa.pa_lf_slices = 2;
    pa.pa_hf_duty_cycle = 16;

#define STEP(call)                               \
    if ((call) != LR20XX_STATUS_OK) {            \
        ESP_LOGE(TAG, "step failed: %s", #call); \
        return false;                            \
    }
    STEP(r.Invoke(lr20xx_system_set_standby_mode, LR20XX_SYSTEM_STANDBY_MODE_XOSC));
    STEP(r.Invoke(lr20xx_system_set_dio_irq_cfg, LR20XX_SYSTEM_DIO_11, LR20XX_SYSTEM_IRQ_NONE));
    STEP(r.Invoke(lr20xx_radio_common_set_pkt_type, LR20XX_RADIO_COMMON_PKT_TYPE_FSK));
    STEP(r.Invoke(lr20xx_radio_common_calibrate_front_end_helper, &cal, (uint8_t)1));
    STEP(r.Invoke(lr20xx_radio_common_set_rf_freq, hz));
    STEP(r.Invoke(lr20xx_radio_fsk_set_modulation_params, &m));
    STEP(r.Invoke(lr20xx_radio_fsk_set_packet_params, &p));
    STEP(r.Invoke(lr20xx_radio_fsk_set_syncword, sync, (uint8_t)8, LR20XX_RADIO_FSK_SYNCWORD_MSBF));
    STEP(r.Invoke(lr20xx_radio_common_set_pa_cfg, &pa));
    STEP(r.Invoke(lr20xx_radio_common_select_pa, LR20XX_RADIO_COMMON_PA_SEL_LF));
    STEP(r.Invoke(lr20xx_radio_common_set_tx_params, (int8_t)(dbm * 2), LR20XX_RADIO_COMMON_RAMP_48_US));
    return true;
}

/* Start one packet with a full FIFO. Radio lock held. */
static bool start_packet(Lr20xx &r, board_walkie_tx_source src, void *ctx)
{
    static uint8_t first[kFifoBytes];
    src(first, kFifoBytes, ctx);
    STEP(r.Invoke(lr20xx_system_clear_irq_status, LR20XX_SYSTEM_IRQ_ALL_MASK));
    STEP(r.Invoke(lr20xx_radio_fifo_clear_tx));
    STEP(r.Invoke(lr20xx_radio_fifo_write_tx, first, kFifoBytes));
    STEP(r.Invoke(lr20xx_radio_common_set_tx, (uint32_t)0));
    return true;
}

/* Tops up the FIFO with what this packet is still owed; returns the bytes sent so far. */
static uint32_t tx_feed(
    Lr20xx &r, board_walkie_tx_source src, void *ctx, uint16_t level, uint32_t sent, bool want_more)
{
    static uint8_t chunk[kFifoBytes];
    const uint32_t owed = kPacketBytes - sent;
    uint32_t n = level < kFifoBytes ? kFifoBytes - level : 0;
    if (n > owed) {
        n = owed;
    }
    if (n && want_more) {
        /* A released key stops feeding: what is queued (<= 20 ms) is the
         * tail. A roger beep is the caller's job, sent before it clears
         * keep, so it is modulated like any other audio. */
        src(chunk, n, ctx);
        board_lora_lend_lock();
        if (r.Invoke(lr20xx_radio_fifo_write_tx, chunk, (uint16_t)n) == LR20XX_STATUS_OK) {
            sent += n;
        }
        board_lora_lend_unlock();
    }
    return sent;
}

bool board_walkie_transmit(uint32_t hz, int dbm, board_walkie_tx_source src, void *ctx, volatile bool *keep,
    board_walkie_tx_stats_t *stats)
{
    board_walkie_tx_stats_t st = {};
    st.min_level = kFifoBytes;
    if (stats) {
        *stats = st;
    }

    board_walkie_rx_stop();
#if WALKIE_SX1262
    if (board_lora_kind() == BOARD_LORA_SX1262) {
        return board_sx1262_fm_tx(hz, dbm, src, ctx, keep, stats);
    }
#endif
    if (!board_lora_lend_take(nullptr)) {
        ESP_LOGW(TAG, "the LR2021 could not be taken");
        return false;
    }
    Lr20xx &r = *board_lora_lend_chip();

    bool ok = false;
    int64_t t_begin = 0;
    int64_t t_packet = 0;
    int64_t t_gap_start = 0;
    uint32_t sent = 0;       /* bytes of the packet in flight */
    bool draining = false;
    int64_t drain_since = 0;

    board_lora_lend_lock();
    ok = configure_tx(r, hz, dbm) && start_packet(r, src, ctx);
    board_lora_lend_unlock();
    if (ok) {
        t_begin = t_packet = esp_timer_get_time();
        sent = kFifoBytes;
        st.packets = 1;
    }

    while (ok) {
        vTaskDelay(1);
        const int64_t now = esp_timer_get_time();
        if (now - t_begin > kHardLimitUs) {
            ESP_LOGE(TAG, "transmission cut at the hard limit");
            *keep = false;
        }
        const bool want_more = *keep;

        uint16_t level = 0;
        board_lora_lend_lock();
        const bool got_level = r.Invoke(lr20xx_radio_fifo_get_tx_level, &level) == LR20XX_STATUS_OK;
        board_lora_lend_unlock();
        if (!got_level) {
            ok = false;
            break;
        }
        if (level < st.min_level) {
            st.min_level = level;
        }

        /* Bytes still owed to this packet; past it the chip is done after the
         * FIFO drains, so there is nothing to feed. */
        sent = tx_feed(r, src, ctx, level, sent, want_more);

        uint32_t irq = 0;
        board_lora_lend_lock();
        const bool got_irq = irq_of(r, &irq);
        board_lora_lend_unlock();
        if (!got_irq) {
            ok = false;
            break;
        }

        if (!want_more) {
            /* Key released: stop feeding once what is queued has gone out. */
            if (!draining) {
                draining = true;
                drain_since = now;
            }
            if (level == 0 || now - drain_since > 60000) {
                vTaskDelay(pdMS_TO_TICKS(3));
                break;
            }
        }

        if (irq & LR20XX_SYSTEM_IRQ_TX_DONE) {
            const int64_t t_end = esp_timer_get_time();
            st.air_ms += (uint32_t)((t_end - t_packet) / 1000);
            if (!want_more) {
                break;
            }
            t_gap_start = t_end;
            board_lora_lend_lock();
            ok = start_packet(r, src, ctx);
            board_lora_lend_unlock();
            if (!ok) {
                break;
            }
            t_packet = esp_timer_get_time();
            const uint32_t gap = (uint32_t)(t_packet - t_gap_start);
            if (gap > st.gap_us_max) {
                st.gap_us_max = gap;
            }
            sent = kFifoBytes;
            st.packets++;
        }
    }

    board_lora_lend_lock();
    uint32_t irq = 0;
    irq_of(r, &irq);
    r.Invoke(lr20xx_system_set_standby_mode, LR20XX_SYSTEM_STANDBY_MODE_RC);
    r.Invoke(lr20xx_system_clear_irq_status, LR20XX_SYSTEM_IRQ_ALL_MASK);
    board_lora_lend_unlock();
    board_lora_lend_give();

    if (t_packet && !st.air_ms) {
        st.air_ms = (uint32_t)((esp_timer_get_time() - t_packet) / 1000);
    }
    ESP_LOGI(TAG, "TX %d dBm: ok=%d packets=%lu min_level=%lu gap_max=%lu us air=%lu ms", dbm, ok,
        (unsigned long)st.packets, (unsigned long)st.min_level, (unsigned long)st.gap_us_max,
        (unsigned long)st.air_ms);
    if (stats) {
        *stats = st;
    }
    return ok;
}
