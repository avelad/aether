/* FLARM, ADS-L and FANET on the LR2021 at 868.2 MHz: board.h has the contract.
 *
 * Two receivers, never both at once: the LR2021 has one packet engine, and
 * set to FSK it hears nothing a LoRa transmitter sends (measured on V1 with a
 * T-Deck beaconing LoRa at 868.2 MHz: 11-15 packets per 40 s held in LoRa,
 * 0-1 held in FSK, the same as with the beacon off).
 *
 * - FSK, for FLARM and ADS-L together: 100 kchip/s, ±50 kHz, BT 0.5, a
 *   307 kHz filter. The sync word is 0x5599, the Manchester of 0xF5 that both
 *   send before their own sync, so one detector hears both; the 58 chip bytes
 *   after it go to the sink, and air868 tells the two apart by the next three
 *   decoded bytes. No CRC, no whitening, no preamble detector: the chip only
 *   matches the word. It matched noise about once in 40 s on V1.
 * - LoRa, for FANET: SF7, 250 kHz, CR 4/5, sync 0xF1, explicit header with
 *   CRC. Only packets whose CRC passed reach the sink.
 *
 * A background borrower, as the ADS-B receiver is (board_lora_adsb.cpp): it
 * waits while an app has the radio, gives it back the moment one asks, and
 * takes it again once free. The task polls the status over SPI with the lock
 * held and lets go every tick: priority 2 on core 1, as the probe ran it for
 * an hour beside the UI. */
#include "board.h"

#include <string.h>

#include "sdkconfig.h"

#include "board_lora_lend.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lilygo_device_driver.h"

extern "C" {
#include "lr20xx_radio_common.h"
#include "lr20xx_radio_fifo.h"
#include "lr20xx_radio_fsk.h"
#include "lr20xx_radio_lora.h"
#include "lr20xx_system.h"
}

static const char *TAG = "lora_air";

static constexpr uint32_t kHz = 868200000u;
static constexpr uint16_t kChips = BOARD_AIR868_FSK_CHIPS;
static constexpr uint16_t kLoraMax = 255;

static TaskHandle_t s_task;
static volatile bool s_stop;
static bool s_on;
static volatile bool s_listening;
static board_air868_mode_t s_mode;
static board_air868_sink s_sink;
static void *s_ctx;
static volatile uint32_t s_detections;

static bool ok(lr20xx_status_t s)
{
    return s == LR20XX_STATUS_OK;
}

static bool configure_fsk(usp_cpp_bus_driver::Lr20xx &r)
{
    lr20xx_radio_fsk_mod_params_t m = {};
    m.bitrate_unit = LR20XX_RADIO_FSK_MOD_PARAMS_BR_IN_BPS;
    m.bitrate = 100000;
    m.pulse_shape = LR20XX_RADIO_FSK_PULSE_SHAPE_GAUSSIAN_BT_0_5;
    m.bw = LR20XX_RADIO_FSK_COMMON_RX_BW_307_000_HZ;
    m.fdev_in_hz = 50000;

    lr20xx_radio_fsk_pkt_params_t p = {};
    p.pbl_length_in_bit = 8;
    p.preamble_detector = LR20XX_RADIO_FSK_PREAMBLE_DETECTOR_DISABLED;
    p.long_preamble_enabled = false;
    p.address_filtering = LR20XX_RADIO_FSK_ADDRESS_FILTERING_DISABLED;
    p.header_mode = LR20XX_RADIO_FSK_HEADER_IMPLICIT;
    p.payload_length_unit = LR20XX_RADIO_FSK_PAYLOAD_LENGTH_IN_BYTE;
    p.payload_length = kChips;
    p.crc = LR20XX_RADIO_FSK_CRC_OFF;
    p.whitening = LR20XX_RADIO_FSK_WHITENING_OFF;
    /* The word sits at the end of the eight bytes; 16 bits of it are used. */
    const uint8_t sync[LR20XX_RADIO_FSK_SYNCWORD_LENGTH] = {0, 0, 0, 0, 0, 0, 0x55, 0x99};

    const lr20xx_radio_common_front_end_calibration_value_t cal = {LR20XX_RADIO_COMMON_RX_PATH_LF, kHz};
    r.Invoke(lr20xx_system_clear_errors);
    const bool good =
        ok(r.Invoke(lr20xx_system_set_standby_mode, LR20XX_SYSTEM_STANDBY_MODE_XOSC)) &&
        ok(r.Invoke(lr20xx_system_set_dio_irq_cfg, LR20XX_SYSTEM_DIO_11, LR20XX_SYSTEM_IRQ_NONE)) &&
        ok(r.Invoke(lr20xx_radio_common_set_pkt_type, LR20XX_RADIO_COMMON_PKT_TYPE_FSK)) &&
        ok(r.Invoke(lr20xx_radio_common_set_rx_path, LR20XX_RADIO_COMMON_RX_PATH_LF,
            LR20XX_RADIO_COMMON_RX_PATH_BOOST_MODE_7)) &&
        ok(r.Invoke(lr20xx_radio_common_calibrate_front_end_helper, &cal, (uint8_t)1)) &&
        ok(r.Invoke(lr20xx_radio_common_set_rf_freq, kHz)) &&
        ok(r.Invoke(lr20xx_radio_fsk_set_modulation_params, &m)) &&
        ok(r.Invoke(lr20xx_radio_fsk_set_packet_params, &p)) &&
        ok(r.Invoke(lr20xx_radio_fsk_set_syncword, sync, (uint8_t)16, LR20XX_RADIO_FSK_SYNCWORD_MSBF)) &&
        ok(r.Invoke(lr20xx_radio_fifo_clear_rx)) &&
        ok(r.Invoke(lr20xx_system_clear_irq_status, LR20XX_SYSTEM_IRQ_ALL_MASK)) &&
        ok(r.Invoke(lr20xx_radio_common_set_rx_with_timeout_in_rtc_step, (uint32_t)0xFFFFFF));
    lr20xx_system_errors_t err = 0;
    r.Invoke(lr20xx_system_get_errors, &err);
    if (!good || err) {
        ESP_LOGW(TAG, "fsk: %s, chip errors 0x%04X", good ? "ok" : "FAILED", err);
    }
    return good;
}

static bool configure_lora(usp_cpp_bus_driver::Lr20xx &r)
{
    usp_cpp_bus_driver::Lr20xx::LoraConfig lc;
    lc.frequency_hz = kHz;
    lc.modulation.sf = LR20XX_RADIO_LORA_SF7;
    lc.modulation.bw = LR20XX_RADIO_LORA_BW_250;
    lc.modulation.cr = LR20XX_RADIO_LORA_CR_4_5;
    lc.modulation.ppm = LR20XX_RADIO_LORA_NO_PPM;
    lc.packet.preamble_len_in_symb = 8;
    lc.packet.pkt_mode = LR20XX_RADIO_LORA_PKT_EXPLICIT;
    lc.packet.pld_len_in_bytes = kLoraMax;
    lc.packet.crc = LR20XX_RADIO_LORA_CRC_ENABLED;
    lc.packet.iq = LR20XX_RADIO_LORA_IQ_STANDARD;
    lc.sync_word = 0xF1;                            /* FANET's */
    lc.rx_path = LR20XX_RADIO_COMMON_RX_PATH_LF;
    lc.rx_boost_mode = LR20XX_RADIO_COMMON_RX_PATH_BOOST_MODE_7;
    /* Never transmits; Configure() wants a valid PA anyway. */
    lc.pa.pa_sel = LR20XX_RADIO_COMMON_PA_SEL_LF;
    lc.pa.pa_lf_mode = LR20XX_RADIO_COMMON_PA_LF_MODE_FSM;
    lc.pa.pa_lf_duty_cycle = 7;
    lc.pa.pa_lf_slices = 6;
    lc.pa.pa_hf_duty_cycle = 16;
    lc.output_power_half_dbm = 20;
    const bool good =
        r.Configure(lc) &&
        ok(r.Invoke(lr20xx_system_set_dio_irq_cfg, LR20XX_SYSTEM_DIO_11, LR20XX_SYSTEM_IRQ_NONE)) &&
        ok(r.Invoke(lr20xx_system_clear_irq_status, LR20XX_SYSTEM_IRQ_ALL_MASK)) &&
        ok(r.Invoke(lr20xx_radio_fifo_clear_rx)) && r.StartReceive(0);
    if (!good) {
        ESP_LOGW(TAG, "lora: FAILED");
    }
    return good;
}

/* One status poll in FSK. False when the chip stopped answering. */
static bool poll_fsk(usp_cpp_bus_driver::Lr20xx &r, uint8_t *buf)
{
    lr20xx_system_stat1_t s1 = {};
    lr20xx_system_stat2_t s2 = {};
    lr20xx_system_irq_mask_t irq = LR20XX_SYSTEM_IRQ_NONE;
    if (!ok(r.Invoke(lr20xx_system_get_status, &s1, &s2, &irq))) {
        return false;
    }
    if (!(irq & LR20XX_SYSTEM_IRQ_RX_DONE)) {
        /* Sync and preamble flags pile up between packets; clear what is not ours. */
        if (irq) {
            r.Invoke(lr20xx_system_clear_irq_status, irq);
        }
        return true;
    }
    r.Invoke(lr20xx_system_clear_irq_status, irq);
    lr20xx_radio_fsk_packet_status_t ps = {};
    r.Invoke(lr20xx_radio_fsk_get_packet_status, &ps);
    const int16_t rssi_x2 = (int16_t)(ps.rssi_sync_in_dbm * 2 - ps.rssi_sync_half_dbm_count);
    uint16_t level = 0;
    r.Invoke(lr20xx_radio_fifo_get_rx_level, &level);
    /* Continuous receive queues packets while we read: take them whole, and
     * drop a partial one rather than drift out of step with the boundaries. */
    while (level >= kChips && !s_stop) {
        if (!ok(r.Invoke(lr20xx_radio_fifo_read_rx, buf, kChips))) {
            break;
        }
        level = (uint16_t)(level - kChips);
        s_detections = s_detections + 1;
        if (s_sink) {
            s_sink(s_ctx, BOARD_AIR868_FSK, buf, kChips, rssi_x2, 0);
        }
    }
    if (level) {
        r.Invoke(lr20xx_radio_fifo_clear_rx);
    }
    return true;
}

static bool poll_lora(usp_cpp_bus_driver::Lr20xx &r, uint8_t *buf)
{
    static constexpr lr20xx_system_irq_mask_t kBad =
        (lr20xx_system_irq_mask_t)(LR20XX_SYSTEM_IRQ_CRC_ERROR | LR20XX_SYSTEM_IRQ_LEN_ERROR |
                                   LR20XX_SYSTEM_IRQ_LORA_HEADER_ERROR);
    lr20xx_system_stat1_t s1 = {};
    lr20xx_system_stat2_t s2 = {};
    lr20xx_system_irq_mask_t irq = LR20XX_SYSTEM_IRQ_NONE;
    if (!ok(r.Invoke(lr20xx_system_get_status, &s1, &s2, &irq))) {
        return false;
    }
    if (!(irq & (LR20XX_SYSTEM_IRQ_RX_DONE | kBad))) {
        return true;
    }
    s_detections = s_detections + 1;
    lr20xx_radio_lora_packet_status_t ps = {};
    const bool got = (irq & LR20XX_SYSTEM_IRQ_RX_DONE) && !(irq & kBad) &&
                     ok(r.Invoke(lr20xx_radio_lora_get_packet_status, &ps)) && ps.packet_length_bytes &&
                     r.ReadBuffer(buf, ps.packet_length_bytes);
    if (got && s_sink) {
        const int16_t rssi_x2 = (int16_t)(ps.rssi_pkt_in_dbm * 2 - ps.rssi_pkt_half_dbm_count);
        s_sink(s_ctx, BOARD_AIR868_LORA, buf, ps.packet_length_bytes, rssi_x2, (int8_t)ps.snr_pkt_raw);
    }
    r.Invoke(lr20xx_system_clear_irq_status, LR20XX_SYSTEM_IRQ_ALL_MASK);
    r.Invoke(lr20xx_radio_fifo_clear_rx);
    return r.StartReceive(0);
}

/* Poll until stopped, an app wants the radio, or the chip stops answering.
 * False on a fault. */
static bool listen(usp_cpp_bus_driver::Lr20xx &r)
{
    static uint8_t buf[kLoraMax];
    board_lora_lend_lock();
    bool good = s_mode == BOARD_AIR868_FSK ? configure_fsk(r) : configure_lora(r);
    board_lora_lend_unlock();
    while (good && !s_stop && !board_lora_lend_yield_wanted()) {
        board_lora_lend_lock();
        good = s_mode == BOARD_AIR868_FSK ? poll_fsk(r, buf) : poll_lora(r, buf);
        board_lora_lend_unlock();
        vTaskDelay(1);
    }
    board_lora_lend_lock();
    r.Invoke(lr20xx_system_set_standby_mode, LR20XX_SYSTEM_STANDBY_MODE_RC);
    r.Invoke(lr20xx_system_clear_irq_status, LR20XX_SYSTEM_IRQ_ALL_MASK);
    board_lora_lend_unlock();
    return good;
}

static void air_task(void *)
{
    uint32_t faults = 0;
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
        ESP_LOGI(TAG, "listening on 868.2 MHz (%s), %s antenna",
            s_mode == BOARD_AIR868_FSK ? "FLARM + ADS-L" : "FANET",
            board_lora_antenna() == BOARD_ANT_EXTERNAL ? "external" : "internal");
        s_listening = true;
        while (!s_stop && !board_lora_lend_yield_wanted()) {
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

extern "C" bool board_lora_air868_available(void)
{
    return board_lora_spectrum_available();
}

extern "C" bool board_lora_air868_start(board_air868_mode_t mode, board_air868_sink sink, void *ctx)
{
    if (s_on) {
        return s_mode == mode;
    }
    if (s_task || !sink || !board_lora_air868_available() || !board_lora_lend_chip()) {
        return false;
    }
    s_mode = mode;
    s_sink = sink;
    s_ctx = ctx;
    s_detections = 0;
    s_stop = false;
    s_on = true;
    if (xTaskCreatePinnedToCore(air_task, "lora_air", 4096, NULL, 2, &s_task, 1) != pdPASS) {
        s_task = NULL;
        s_on = false;
        return false;
    }
    return true;
}

extern "C" void board_lora_air868_stop(void)
{
    if (!s_on) {
        return;
    }
    s_on = false;
    s_stop = true;
    /* A poll is a tick, a wait for the radio 100 ms. */
    for (int i = 0; i < 200 && s_task; i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    if (s_task) {
        ESP_LOGW(TAG, "receiver task did not stop");
    }
    s_sink = nullptr;
}

extern "C" bool board_lora_air868_running(void)
{
    return s_on;
}
extern "C" bool board_lora_air868_listening(void)
{
    return s_listening;
}
extern "C" uint32_t board_lora_air868_detections(void)
{
    return s_detections;
}
