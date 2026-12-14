/* ADS-B on the LR2021's OOK packet engine: board.h has the contract.
 *
 * The configuration is the one the feasibility probe settled on, on V1 in
 * Madrid (docs/apps/TRAFFIC.md §8.2):
 *
 * - 2,000,000 bit/s with no line coding: one OOK "bit" is one Mode S chip.
 *   The chip's own Manchester decoder at 1 Mbit/s heard one frame in 45 s
 *   where raw chips heard 141.
 * - RX filter 3076 kHz, the widest: a Mode S pulse is 0.5 us.
 * - The preamble detector looks for 1010000101000000 -- the Mode S preamble
 *   at two chips per microsecond -- with no SFD and no sync word, and hands
 *   over 30 bytes (240 chips) after it: a long frame is 224.
 * - Gain fixed at G13 with boost 7 on the LF path. The AGC heard 5 frames in
 *   20 s where G13 heard 34 in 30; G10 heard none.
 *
 * The LR2021's own CPU judges the packets (components/board/pram/radio.c,
 * entry 6, and adsb_chip.h): a handler in its ROM's radio state slot copies
 * each one out as it lands and keeps only those the P4's decoder could accept,
 * which noise -- 600 to 1250 detections a second -- almost never is. The task
 * reads what passed every 50 ms, holding the radio's lock for that read only.
 *
 * If the program does not start, the task polls the status over SPI instead,
 * holding the lock and letting go for a tick every 20 ms: the chip has no
 * other way to say a packet landed but its IRQ, which on V1 reaches the P4
 * through the XL9535 at ~1 ms of I2C an acknowledgement (board_lora_iq.cpp).
 * Priority 2 on core 1: the probe ran that way for minutes beside the UI, and
 * at 5 a busy task on core 1
 * starved the touch read (ESPECTRO §8.4). */
#include "board.h"

#include <string.h>

#include "sdkconfig.h"

#include "board_lora_iq.h"
#include "board_lora_lend.h"
#include "board_lora_pram.h"

/* V1 can carry an SX1262 instead, and then its own receiver takes over
 * (board_sx1262_adsb.cpp, built for V1 only). */
#if defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4) && !defined(CONFIG_LILYGO_DEVICE_DRIVER_DEVICE_VERSION_V2)
#define HAS_SX1262 1
#include "board_sx1262_adsb.h"
#else
#define HAS_SX1262 0
#endif
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lilygo_device_driver.h"

extern "C" {
#include "lr20xx_radio_common.h"
#include "lr20xx_radio_fifo.h"
#include "lr20xx_radio_ook.h"
#include "lr20xx_system.h"
#include "lr2021_iq.h"
}

static const char *TAG = "lora_adsb";

static constexpr uint32_t kHz = 1090000000u;
static constexpr uint32_t kChipRate = 2000000u;
static constexpr uint16_t kPacket = 30;
static constexpr int64_t kSliceUs = 20000;
static constexpr uint8_t kEntry = 6;                 /* radio.c: adsb_cmd */
static constexpr uint32_t kRing = 0x807A00;          /* radio.c: ARING */
static constexpr unsigned kRingN = 24;               /* packets of 32 bytes */
static constexpr uint32_t kPollMs = 50;              /* the ring holds 24: 480 a second */
static constexpr int64_t kAliveUs = 1000000;         /* noise alone fires hundreds a second */
static constexpr int kChipTries = 3;

static TaskHandle_t s_task;
static volatile bool s_stop;
static bool s_on;
static volatile bool s_listening;   /* holds the radio, not waiting for it */
static board_adsb_sink s_sink;
static void *s_ctx;
static volatile uint32_t s_detections;

static bool ok(lr20xx_status_t s)
{
    return s == LR20XX_STATUS_OK;
}

static bool configure(usp_cpp_bus_driver::Lr20xx &r, bool rx = true)
{
    lr20xx_radio_ook_mod_params_t m = {};
    m.br = kChipRate;                                   /* MSB 0: bits per second */
    m.pulse_shape = LR20XX_RADIO_OOK_PULSE_SHAPE_OFF;
    m.bw = LR20XX_RADIO_FSK_COMMON_RX_BW_3_076_000_HZ;
    m.mag_depth = LR20XX_RADIO_OOK_MAG_DEPTH_FULL;

    lr20xx_radio_ook_pkt_params_t p = {};
    p.pbl_length_in_bit = 16;
    p.address_filtering = LR20XX_RADIO_OOK_ADDRESS_FILTERING_DISABLED;
    p.header_mode = LR20XX_RADIO_OOK_HEADER_IMPLICIT;
    p.payload_length = kPacket;
    p.crc = LR20XX_RADIO_OOK_CRC_OFF;
    p.encoding = LR20XX_RADIO_OOK_ENCODING_OFF;

    lr20xx_radio_ook_rx_detector_t d = {};
    d.pattern = 0xA140;                                 /* the Mode S preamble, as chips */
    d.pattern_length_in_bit = 16 - 1;
    d.pattern_repeat_nb = 0;
    d.sfd_type = LR20XX_RADIO_OOK_RX_DETECTOR_SFD_TYPE_FALLING_EDGE;
    d.sfd_length_in_bit = 0;
    d.is_syncword_encoded = false;
    const uint8_t no_sync[4] = {0, 0, 0, 0};

    const lr20xx_radio_common_front_end_calibration_value_t cal = {LR20XX_RADIO_COMMON_RX_PATH_LF, kHz};
    r.Invoke(lr20xx_system_clear_errors);
    const bool good =
        ok(r.Invoke(lr20xx_system_set_standby_mode, LR20XX_SYSTEM_STANDBY_MODE_XOSC)) &&
        ok(r.Invoke(lr20xx_system_set_dio_irq_cfg, LR20XX_SYSTEM_DIO_11, LR20XX_SYSTEM_IRQ_NONE)) &&
        ok(r.Invoke(lr20xx_radio_common_set_pkt_type, LR20XX_RADIO_COMMON_PKT_TYPE_OOK)) &&
        ok(r.Invoke(lr20xx_radio_common_set_rx_path, LR20XX_RADIO_COMMON_RX_PATH_LF,
            LR20XX_RADIO_COMMON_RX_PATH_BOOST_MODE_7)) &&
        ok(r.Invoke(lr20xx_radio_common_calibrate_front_end_helper, &cal, (uint8_t)1)) &&
        ok(r.Invoke(lr20xx_radio_common_set_rf_freq, kHz)) &&
        ok(r.Invoke(lr20xx_radio_ook_set_modulation_params, &m)) &&
        ok(r.Invoke(lr20xx_radio_ook_set_packet_params, &p)) &&
        ok(r.Invoke(lr20xx_radio_ook_set_rx_detector, &d)) &&
        ok(r.Invoke(lr20xx_radio_ook_set_syncword, no_sync, (uint8_t)0, LR20XX_RADIO_OOK_SYNCWORD_MSBF)) &&
        ok(r.Invoke(lr20xx_radio_common_set_agc_gain, LR20XX_RADIO_COMMON_GAIN_STEP_G13)) &&
        ok(r.Invoke(lr20xx_radio_fifo_clear_rx)) &&
        ok(r.Invoke(lr20xx_system_clear_irq_status, LR20XX_SYSTEM_IRQ_ALL_MASK)) &&
        (!rx || ok(r.Invoke(lr20xx_radio_common_set_rx_with_timeout_in_rtc_step, (uint32_t)0xFFFFFF)));
    lr20xx_system_errors_t err = 0;
    r.Invoke(lr20xx_system_get_errors, &err);
    if (!good || err) {
        ESP_LOGW(TAG, "configure: %s, chip errors 0x%04X", good ? "ok" : "FAILED", err);
    }
    return good;
}

/* Poll until stopped, an app wants the radio, or the chip stops answering.
 * False on a fault. */
static bool listen(usp_cpp_bus_driver::Lr20xx &r)
{
    uint8_t buf[kPacket];
    int64_t slice = esp_timer_get_time();
    board_lora_lend_lock();
    bool good = configure(r);
    while (good && !s_stop && !board_lora_lend_yield_wanted()) {
        if (esp_timer_get_time() - slice > kSliceUs) {
            board_lora_lend_unlock();
            vTaskDelay(1);
            board_lora_lend_lock();
            slice = esp_timer_get_time();
        }
        lr20xx_system_stat1_t s1 = {};
        lr20xx_system_stat2_t s2 = {};
        lr20xx_system_irq_mask_t irq = LR20XX_SYSTEM_IRQ_NONE;
        if (!ok(r.Invoke(lr20xx_system_get_status, &s1, &s2, &irq))) {
            good = false;
            break;
        }
        if (!(irq & LR20XX_SYSTEM_IRQ_RX_DONE)) {
            continue;
        }
        r.Invoke(lr20xx_system_clear_irq_status, irq);
        s_detections = s_detections + 1;

        uint16_t level = 0;
        r.Invoke(lr20xx_radio_fifo_get_rx_level, &level);
        lr20xx_radio_ook_packet_status_t ps = {};
        r.Invoke(lr20xx_radio_ook_get_packet_status, &ps);
        const int16_t rssi_x2 = (int16_t)(ps.rssi_on_in_dbm * 2 - ps.rssi_on_half_dbm_count);
        /* Continuous receive keeps queueing packets while we read: take them
         * in packet-sized pieces, and drop a partial one rather than let the
         * FIFO drift out of step with the packet boundaries. */
        while (level >= kPacket && !s_stop) {
            if (!ok(r.Invoke(lr20xx_radio_fifo_read_rx, buf, kPacket))) {
                break;
            }
            level = (uint16_t)(level - kPacket);
            if (s_sink) {
                s_sink(s_ctx, buf, kPacket, rssi_x2);
            }
        }
        if (level) {
            r.Invoke(lr20xx_radio_fifo_clear_rx);
        }
    }
    r.Invoke(lr20xx_system_set_standby_mode, LR20XX_SYSTEM_STANDBY_MODE_RC);
    r.Invoke(lr20xx_system_clear_irq_status, LR20XX_SYSTEM_IRQ_ALL_MASK);
    board_lora_lend_unlock();
    return good;
}

/* The chip's answer to entry 6, in order. */
struct ChipStatus {
    uint32_t head, tail, events, packets, passed, dropped, short_pkts, base, size, ram, hooked, on;
};

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static int chip_op(uint8_t op, uint32_t tail, ChipStatus *st)
{
    const uint8_t p[5] = {
        op, (uint8_t)(tail >> 24), (uint8_t)(tail >> 16), (uint8_t)(tail >> 8), (uint8_t)tail};
    uint8_t r[48];
    const int e = lr_pram_call(kEntry, p, op == 2 ? 5 : 1, r, sizeof r);
    if (!e && st) {
        uint32_t w[12];
        for (unsigned i = 0; i < 12; i++) {
            w[i] = le32(r + 4 * i);
        }
        static_assert(sizeof(ChipStatus) == sizeof w, "ChipStatus is the answer's 12 words");
        memcpy(st, w, sizeof w);
    }
    return e;
}

/* The OOK receiver configured with the program loaded (it loads in standby,
 * after the calibration), receiving, and the handler in. */
static int chip_setup_locked(usp_cpp_bus_driver::Lr20xx &r)
{
    int e = lr_radio_clear();
    if (!e && !configure(r, false)) {
        e = LR2021_IQ_DATA;
    }
    if (!e) {
        e = lr_radio_load();
    }
    if (!e && !(ok(r.Invoke(lr20xx_radio_fifo_clear_rx)) &&
                  ok(r.Invoke(lr20xx_system_clear_irq_status, LR20XX_SYSTEM_IRQ_ALL_MASK)) &&
                  ok(r.Invoke(lr20xx_radio_common_set_rx_with_timeout_in_rtc_step, (uint32_t)0xFFFFFF)))) {
        e = LR2021_IQ_DATA;
    }
    ChipStatus st = {};
    if (!e) {
        e = chip_op(1, 0, &st);
    }
    if (!e && (!st.hooked || !st.on)) {
        e = LR2021_IQ_DATA;
    }
    return e;
}

/* Read what the chip passed until stopped, an app wants the radio, or the
 * program fails. 0 when it ended for the first two reasons. */
static int chip_listen(usp_cpp_bus_driver::Lr20xx &r)
{
    board_lora_lend_lock();
    int e = chip_setup_locked(r);
    board_lora_lend_unlock();
    uint32_t tail = 0;
    uint32_t packets = 0;
    uint32_t polls = 0;
    int64_t bus_us = 0;
    const int64_t t0 = esp_timer_get_time();
    ChipStatus st = {};
    while (!e && !s_stop && !board_lora_lend_yield_wanted()) {
        vTaskDelay(pdMS_TO_TICKS(kPollMs));
        uint32_t pk[kRingN * 8];
        const int64_t b0 = esp_timer_get_time();
        board_lora_lend_lock();
        e = chip_op(2, tail, &st);
        uint32_t n = 0;
        if (!e && st.head - tail > kRingN) {
            e = LR2021_IQ_DATA;
        }
        if (!e) {
            n = st.head - tail;
            /* Contiguous runs of the ring, 32 words (4 packets) a read. */
            for (uint32_t i = 0; !e && i < n;) {
                const uint32_t idx = (tail + i) % kRingN;
                uint32_t m = n - i;
                if (m > kRingN - idx) {
                    m = kRingN - idx;
                }
                if (m > 4) {
                    m = 4;
                }
                e = lr_pram_read(kRing + 32 * idx, pk + 8 * i, 8 * m);
                i += m;
            }
        }
        board_lora_lend_unlock();
        bus_us += esp_timer_get_time() - b0;
        polls++;
        if (e) {
            break;
        }
        s_detections = s_detections + (st.packets - packets);
        packets = st.packets;
        tail += n;
        for (uint32_t i = 0; i < n && s_sink; i++) {
            const uint8_t *b = (const uint8_t *)(pk + 8 * i);
            const int16_t rssi_x2 = (int16_t)(b[kPacket] | b[kPacket + 1] << 8);
            s_sink(s_ctx, b, kPacket, rssi_x2);
        }
        /* Noise alone makes hundreds of packets a second: none is a dead handler. */
        if (!st.packets && esp_timer_get_time() - t0 > kAliveUs) {
            e = LR2021_IQ_DATA;
        }
    }
    board_lora_lend_lock();
    chip_op(0, 0, nullptr);
    r.Invoke(lr20xx_system_set_standby_mode, LR20XX_SYSTEM_STANDBY_MODE_RC);
    board_lora_iq_reset_locked();                        /* the program goes */
    board_lora_lend_unlock();
    /* One line a session: what the detector handed over, what the filter
     * passed, what the ring dropped, and the bus time a poll held the radio. */
    ESP_LOGI(TAG,
        "chip %lld ms: %lu packets (%lu short), %lu passed, %lu dropped, "
        "FIFO 0x%lx/%lu/%lu, bus %lld us/poll%s",
        (long long)((esp_timer_get_time() - t0) / 1000), (unsigned long)st.packets,
        (unsigned long)st.short_pkts, (unsigned long)st.passed, (unsigned long)st.dropped,
        (unsigned long)st.base, (unsigned long)st.size, (unsigned long)st.ram,
        (long long)(polls ? bus_us / polls : 0), e ? ", failed" : "");
    return e;
}

/* A background borrower (board_lora_lend.h): it waits while an app has the
 * radio, gives it back the moment one asks, and takes it again once free. */
static void adsb_task(void *)
{
    uint32_t faults = 0;
    int chip_failed = 0;                                 /* past kChipTries: polling for good */
    bool waiting_said = false;
    while (!s_stop) {
        if (!board_lora_lend_take_background()) {
            if (!waiting_said) {
                ESP_LOGI(TAG, "waiting for the LR2021");
            }
            waiting_said = true;
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        waiting_said = false;
        auto &r = *board_lora_lend_chip();
        ESP_LOGI(TAG, "listening on 1090 MHz, %s antenna",
            board_lora_antenna() == BOARD_ANT_EXTERNAL ? "external" : "internal");
        s_listening = true;
        while (!s_stop && !board_lora_lend_yield_wanted() && chip_failed < kChipTries) {
            if (!chip_listen(r)) {
                break;
            }
            chip_failed++;
            ESP_LOGW(TAG, "the chip's handler failed (%d of %d)", chip_failed, kChipTries);
            vTaskDelay(pdMS_TO_TICKS(50));
        }
        if (chip_failed == kChipTries) {
            ESP_LOGW(TAG, "the chip's program did not run; the P4 polls the packets instead");
            chip_failed++;
        }
        while (chip_failed > kChipTries && !s_stop && !board_lora_lend_yield_wanted()) {
            if (listen(r)) {
                break;
            }
            faults++;
            ESP_LOGW(TAG, "receiver fault, reconfiguring (%lu)", (unsigned long)faults);
            vTaskDelay(pdMS_TO_TICKS(50));
        }
        s_listening = false;
        board_lora_lend_give();
        if (!s_stop) {
            ESP_LOGI(TAG, "yielded the LR2021 to an app");
        }
    }
    ESP_LOGI(TAG, "stopped: %lu detections", (unsigned long)s_detections);
    s_task = NULL;
    vTaskDelete(NULL);
}

extern "C" bool board_lora_adsb_available(void)
{
#if HAS_SX1262
    return board_lora_spectrum_available() || board_lora_kind() == BOARD_LORA_SX1262;
#else
    return board_lora_spectrum_available();
#endif
}

extern "C" bool board_lora_adsb_start(board_adsb_sink sink, void *ctx)
{
#if HAS_SX1262
    if (board_lora_kind() == BOARD_LORA_SX1262) {
        return sx1262_adsb_start(sink, ctx);
    }
#endif
    if (s_on) {
        return true;
    }
    if (s_task || !sink || !board_lora_adsb_available() || !board_lora_lend_chip()) {
        return false;
    }
    s_sink = sink;
    s_ctx = ctx;
    s_detections = 0;
    s_stop = false;
    s_on = true;
    if (xTaskCreatePinnedToCore(adsb_task, "lora_adsb", 4096, NULL, 2, &s_task, 1) != pdPASS) {
        s_task = NULL;
        s_on = false;
        return false;
    }
    return true;
}

extern "C" void board_lora_adsb_stop(void)
{
#if HAS_SX1262
    sx1262_adsb_stop();
#endif
    if (!s_on) {
        return;
    }
    s_on = false;
    s_stop = true;
    /* A slice is 20 ms, a poll of the chip 50 ms and a wait for the radio 100 ms. */
    for (int i = 0; i < 200 && s_task; i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    if (s_task) {
        ESP_LOGW(TAG, "receiver task did not stop");
    }
    s_sink = nullptr;
}

extern "C" bool board_lora_adsb_running(void)
{
#if HAS_SX1262
    return s_on || sx1262_adsb_running();
#else
    return s_on;
#endif
}
extern "C" bool board_lora_adsb_listening(void)
{
#if HAS_SX1262
    return s_listening || sx1262_adsb_listening();
#else
    return s_listening;
#endif
}
extern "C" uint32_t board_lora_adsb_detections(void)
{
#if HAS_SX1262
    return board_lora_kind() == BOARD_LORA_SX1262 ? sx1262_adsb_detections() : s_detections;
#else
    return s_detections;
#endif
}
