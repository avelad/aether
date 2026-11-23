/* 2.4 GHz spectrum scan on the nRF24L01+: the sweep, and a plain-C surface for
 * the app. The arithmetic is components/rfscan_acc (pure C, host-tested); this
 * file is what stands between it and the hardware.
 *
 * THE CHIP IS ON THE KEYBOARD ACCESSORY, like NFC and the CC1101, so everything
 * here is gated on it and nothing is woken until an app asks.
 *
 * FOUR THINGS ONLY THIS LAYER KNOWS:
 *
 * 1. THE RPD IS ONE BIT. "Above -64 dBm, or not." No magnitude, nothing below
 *    the threshold. Every number that leaves this file is occupancy over time,
 *    never power, and board.h says so where the app can read it.
 *
 * 2. THE LATCH, AND WHY THE ORDER OF FOUR LINES MATTERS. RPD is set while the
 *    receiver is on and cleared when the chip leaves RX. So a reading belongs
 *    to one channel only if CE went low, the channel changed, CE went high and
 *    the receiver settled -- in that order. Read it in any other and you are
 *    reporting the previous channel's energy under this channel's name.
 *
 * 3. CE IS OURS, NOT THE DRIVER'S. cpp_bus_driver keeps SetCe private and
 *    offers StartReceive/StopReceive, which are correct and cost the 130 us
 *    settling TWICE per channel -- measured at 16 Hz on hardware. CE is a real
 *    SoC pin, so this file toggles it directly, exactly as flipper_subghz owns
 *    GDO0, and pays the settling once. StartReceive() still runs ONCE at the
 *    start to put PWR_UP and PRIM_RX where they belong; after that the chip
 *    never leaves RX mode and only CE moves.
 *
 * 4. THE SPI DEVICE IS LILYGO'S. Stopping means idle and PowerDown, never
 *    Deinit -- the same trap the NFC port hit (docs/apps/NFC.md).
 */
#include "radio_bus.h"
#include "board.h"
#include "sdkconfig.h"

/* The accessory, and therefore the radio, rides the keyboard expansion, which
 * both T-Display-P4 revisions take. Same CONFIG as
 * board_nfc.cpp and board_subghz.cpp. */
#if defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4)
#define BOARD_HAS_EXPANSION 1
#else
#define BOARD_HAS_EXPANSION 0
#endif

#if BOARD_HAS_EXPANSION

#include <string.h>

#include "driver/gpio.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lilygo_device_driver.h"

extern "C" {
#include "rfscan_acc.h"
}

using Driver = lilygo_device_driver::TDisplayP4Driver;
using Nrf = cpp_bus_driver::Nrf24l01x;

static const char *TAG = "board_nrf";

namespace kbd_gpio = lilygo_device_driver::t_display_p4::keyboard_expansion::gpio;

/* The CE this file drives directly: 53 on V1, 33 on V2. Read from the driver's
 * own pin map, so it cannot drift from the one the driver configured. */
static constexpr int NRF_CE_GPIO = kbd_gpio::t_mix_rf::nrf24l01::kCe;

/* Datasheet worst case from Standby-I to a settled receiver. Not a number to
 * trim: cut it and the RPD reports a channel the synthesiser had not reached. */
#define SETTLE_US 130

/* The dwell each cadence listens for, on top of the settling.
 *
 * MEASURED ON HARDWARE, with the app open and the keyboard attached:
 * 29.5 Hz, 22.1 Hz and 8.9 Hz. All three fit one line -- about 229 us of fixed
 * cost per channel plus the dwell -- of which 130 us is the datasheet's settling
 * and the remaining ~99 us is two cpp_bus_driver SPI transactions and the loop.
 * That overhead is the headroom left in this file: raw SPI would buy roughly
 * another third of the rate, and is not worth the second driver today. */
#define DWELL_FAST_US      40
#define DWELL_BALANCED_US  130
#define DWELL_SENSITIVE_US 600

/* Beyond this dwell a whole sweep is tens of milliseconds of busy-wait, so the
 * task hands core 1 back mid-sweep as well as at the end of one. */
#define YIELD_EVERY_CH 16

static SemaphoreHandle_t s_mutex;
static TaskHandle_t s_task;
static volatile bool s_running;
static volatile bool s_stop;
static volatile board_nrf_cadence_t s_cadence = BOARD_NRF_BALANCED;
static volatile uint16_t s_window = RFSCAN_WIN_DEFAULT;
static volatile bool s_window_dirty;
static volatile bool s_clear_req;
static volatile uint16_t s_rate_x10;

/* ~48 KB of ring and history. PSRAM, like every buffer of this size in the OS:
 * internal .bss is what the boot DMA pool competes for (AGENTS.md's landmine,
 * met in person by the sub-GHz app on its first flash). */
static rfscan_acc_t *s_acc;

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

static uint32_t dwell_us(board_nrf_cadence_t c)
{
    switch (c) {
    case BOARD_NRF_FAST:
        return DWELL_FAST_US;
    case BOARD_NRF_SENSITIVE:
        return DWELL_SENSITIVE_US;
    default:
        return DWELL_BALANCED_US;
    }
}

extern "C" bool board_nrf_available(void)
{
    return board_keyboard_present() && Driver::GetInstance().IsNrf24l01Ready();
}

/* One pass over all 126 channels, leaving the result in `bits`. See note 2 at
 * the top for why these four steps are in this order. */
static void sweep(Nrf &n, uint8_t *bits, uint32_t dwell, bool yield_midway)
{
    memset(bits, 0, RFSCAN_BYTES);
    for (uint8_t ch = 0; ch < RFSCAN_CHANNELS; ch++) {
        /* The bus only around the two transfers: the nRF24 selects itself by
         * hand and shares SPI2 with the LoRa radio (radio_bus.h), but holding
         * it through the dwell would stall LoRa for a whole sweep. */
        gpio_set_level((gpio_num_t)NRF_CE_GPIO, 0);   /* leaves RX: clears RPD */
        radio_bus_lock();
        n.SetRfChannel(ch);
        radio_bus_unlock();
        gpio_set_level((gpio_num_t)NRF_CE_GPIO, 1);   /* back into RX          */
        esp_rom_delay_us(SETTLE_US + dwell);

        bool detected = false;
        radio_bus_lock();
        const bool read = n.GetCarrierDetect(&detected);
        radio_bus_unlock();
        if (read && detected) {
            bits[ch >> 3] |= (uint8_t)(1u << (ch & 7));
        }

        if (yield_midway && (ch % YIELD_EVERY_CH) == (YIELD_EVERY_CH - 1)) {
            vTaskDelay(1);
        }
    }
}

static void scan_task(void *arg)
{
    (void)arg;
    auto &d = Driver::GetInstance();
    auto &n = *d.chip().nrf24l01;

    uint8_t bits[RFSCAN_BYTES];
    uint32_t sweeps_in_second = 0;
    int64_t t0 = esp_timer_get_time();

    while (!s_stop) {
        if (s_window_dirty || s_clear_req) {
            if (lock()) {
                if (s_window_dirty) {
                    rfscan_acc_set_window(s_acc, s_window);
                } else {
                    rfscan_acc_clear(s_acc);
                }
                s_window_dirty = false;
                s_clear_req = false;
                unlock();
            }
        }

        const board_nrf_cadence_t cadence = s_cadence;
        const uint32_t dwell = dwell_us(cadence);
        sweep(n, bits, dwell, cadence == BOARD_NRF_SENSITIVE);

        if (lock()) {
            rfscan_acc_push(s_acc, bits);
            unlock();
        }

        sweeps_in_second++;
        const int64_t now = esp_timer_get_time();
        const int64_t elapsed = now - t0;
        if (elapsed >= 1000000) {
            s_rate_x10 = (uint16_t)((sweeps_in_second * 10000000ULL) / (uint64_t)elapsed);
            sweeps_in_second = 0;
            t0 = now;
        }

        /* Core 1 also carries GNSS, audio, alarms and the tile fetcher. One
         * tick back per sweep is the difference between a scan and a hog. */
        vTaskDelay(1);
    }

    /* CE low and the chip out of RX before the task that owns them goes away. */
    gpio_set_level((gpio_num_t)NRF_CE_GPIO, 0);
    radio_bus_lock();
    n.StopReceive();
    d.SetNrf24l01OperatingMode(Driver::Nrf24l01OperatingMode::kSleep);
    radio_bus_unlock();

    s_running = false;
    s_task = NULL;
    vTaskDelete(NULL);
}

extern "C" bool board_nrf_start(board_nrf_cadence_t cadence)
{
    if (!board_nrf_available()) {
        return false;
    }
    if (s_running) {
        board_nrf_stop();
    }

    if (!s_mutex) {
        s_mutex = xSemaphoreCreateMutex();
    }
    if (!s_acc) {
        s_acc = (rfscan_acc_t *)heap_caps_malloc(sizeof(rfscan_acc_t), MALLOC_CAP_SPIRAM);
    }
    if (!s_mutex || !s_acc) {
        ESP_LOGE(TAG, "alloc failed");
        return false;
    }
    rfscan_acc_init(s_acc, s_window);

    auto &d = Driver::GetInstance();
    /* Held through the bring-up, released before every return below. */
    radio_bus_lock();
    if (!d.SetNrf24l01OperatingMode(Driver::Nrf24l01OperatingMode::kStandby)) {
        radio_bus_unlock();
        ESP_LOGE(TAG, "nRF24 wake failed");
        return false;
    }
    auto &n = *d.chip().nrf24l01;

    /* RX ONLY, and auto_ack_pipe_mask = 0 is what makes that a guarantee rather
     * than an intention: with EN_AA set the chip answers a matching packet with
     * an acknowledgement, which is a transmission. 2 Mbps for the widest
     * receive filter -- this is energy detection, not a link. */
    Nrf::Config cfg{};
    cfg.operation_mode = Nrf::OperationMode::kPrimaryReceiver;
    cfg.power_mode = Nrf::PowerMode::kPowerUp;
    cfg.crc_mode = Nrf::CrcMode::kDisabled;
    cfg.data_rate = Nrf::DataRate::k2Mbps;
    cfg.output_power = Nrf::OutputPower::kZeroDbm;
    cfg.rf_channel = 0;
    cfg.enabled_pipe_mask = 0x01;
    cfg.auto_ack_pipe_mask = 0x00;
    cfg.rx_payload_width[0] = 32;
    cfg.rx_data_ready_irq = false;
    cfg.tx_data_sent_irq = false;
    cfg.maximum_retransmit_irq = false;
    if (!n.Configure(cfg)) {
        ESP_LOGE(TAG, "nRF24 configure failed");
        d.SetNrf24l01OperatingMode(Driver::Nrf24l01OperatingMode::kSleep);
        radio_bus_unlock();
        return false;
    }

    /* Once, to put PWR_UP and PRIM_RX where they belong and leave CE high. From
     * here the sweep owns CE and the chip never leaves RX mode. */
    if (!n.StartReceive()) {
        ESP_LOGE(TAG, "nRF24 receive failed");
        d.SetNrf24l01OperatingMode(Driver::Nrf24l01OperatingMode::kSleep);
        radio_bus_unlock();
        return false;
    }
    radio_bus_unlock();

    s_cadence = cadence;
    s_rate_x10 = 0;
    s_stop = false;
    s_running = true;

    /* STACK IN BYTES on ESP-IDF, not words. Core 1: core 0 draws (os_ui.c). */
    if (xTaskCreatePinnedToCore(scan_task, "board_nrf", 4096, NULL, 5, &s_task, 1) != pdPASS) {
        ESP_LOGE(TAG, "task create failed");
        s_running = false;
        radio_bus_lock();
        n.StopReceive();
        d.SetNrf24l01OperatingMode(Driver::Nrf24l01OperatingMode::kSleep);
        radio_bus_unlock();
        return false;
    }

    ESP_LOGI(TAG, "scanning 126 channels, dwell %lu us", (unsigned long)dwell_us(cadence));
    return true;
}

extern "C" void board_nrf_stop(void)
{
    if (!s_running) {
        return;
    }
    s_stop = true;
    /* The task owns the chip and the pin, so it is the task that must put both
     * away. Wait for it rather than racing it. */
    for (int i = 0; i < 100 && s_running; i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    if (s_running) {
        ESP_LOGW(TAG, "scan task did not stop");
    }
}

extern "C" bool board_nrf_running(void)
{
    return s_running;
}

/* A sweep is continuous and there is nothing discrete in it to wink about, so
 * the count stays at zero: the LED says the scanner is on, and the graph says
 * what it is hearing. */
extern "C" board_radio_state_t board_nrf_activity(uint32_t *events)
{
    if (events) {
        *events = 0;
    }
    return s_running ? BOARD_RADIO_LISTENING : BOARD_RADIO_IDLE;
}

extern "C" void board_nrf_set_cadence(board_nrf_cadence_t cadence)
{
    s_cadence = cadence;
}
extern "C" board_nrf_cadence_t board_nrf_cadence(void)
{
    return s_cadence;
}

extern "C" void board_nrf_set_window(uint16_t sweeps)
{
    if (sweeps == s_window) {
        return;
    }
    s_window = sweeps;
    s_window_dirty = true;
    /* Nobody is scanning, so there is no task to notice the flag. */
    if (!s_running && s_acc) {
        rfscan_acc_set_window(s_acc, sweeps);
    }
}
extern "C" uint16_t board_nrf_window(void)
{
    return s_window;
}

extern "C" void board_nrf_clear(void)
{
    s_clear_req = true;
    if (!s_running && s_acc) {
        rfscan_acc_clear(s_acc);
    }
}

extern "C" bool board_nrf_read(board_nrf_snapshot_t *out)
{
    if (!out) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    out->running = s_running;
    out->rate_x10 = s_rate_x10;
    if (!s_acc || !lock(20)) {
        return false;
    }

    for (uint8_t ch = 0; ch < RFSCAN_CHANNELS; ch++) {
        out->permille[ch] = rfscan_acc_permille(s_acc, ch);
        if (rfscan_acc_last(s_acc, ch)) {
            out->last[ch >> 3] |= (uint8_t)(1u << (ch & 7));
        }
    }
    out->peak_ch = rfscan_acc_peak(s_acc);
    out->max_permille = rfscan_acc_permille(s_acc, out->peak_ch);
    out->denom = rfscan_acc_denom(s_acc);
    out->sweeps = s_acc->total;
    unlock();
    return true;
}

extern "C" size_t board_nrf_read_rows(uint8_t *dst, size_t max)
{
    if (!dst || max == 0 || !s_acc || !lock(20)) {
        return 0;
    }
    const size_t n = rfscan_acc_rows(s_acc, dst, max);
    unlock();
    return n;
}

#else  /* !BOARD_HAS_EXPANSION -- no accessory on this board */

extern "C" bool board_nrf_available(void)
{
    return false;
}
extern "C" bool board_nrf_start(board_nrf_cadence_t c)
{
    (void)c;
    return false;
}
extern "C" void board_nrf_stop(void)
{
}
extern "C" bool board_nrf_running(void)
{
    return false;
}
extern "C" board_radio_state_t board_nrf_activity(uint32_t *e)
{
    if (e) {
        *e = 0;
    }
    return BOARD_RADIO_IDLE;
}
extern "C" void board_nrf_set_cadence(board_nrf_cadence_t c)
{
    (void)c;
}
extern "C" board_nrf_cadence_t board_nrf_cadence(void)
{
    return BOARD_NRF_BALANCED;
}
extern "C" void board_nrf_set_window(uint16_t s)
{
    (void)s;
}
extern "C" uint16_t board_nrf_window(void)
{
    return 100;
}
extern "C" void board_nrf_clear(void)
{
}
extern "C" bool board_nrf_read(board_nrf_snapshot_t *out)
{
    (void)out;
    return false;
}
extern "C" size_t board_nrf_read_rows(uint8_t *d, size_t m)
{
    (void)d;
    (void)m;
    return 0;
}

#endif
