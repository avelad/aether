/* The LR2021 as a sampled receiver: board_lora_iq.h has the contract.
 *
 * lr2021-sdr's capture loop (libraries/lr2021-iq, verbatim) runs here behind
 * its board hooks. Measured on V1 (docs/apps/SUBGHZ.md §8) before any of this
 * was written:
 *
 * - 125,000 pairs a second is 500 KB/s through a FIFO of 1 KiB: 2 ms of slack.
 *   Through LrContext as it is (the bus taken per transaction, buffers the DMA
 *   must bounce) a loop costs 313 us; on the same spi_device with the bus held
 *   for the stream, DMA-capable buffers, 16 MHz -- the chip's maximum -- and
 *   BUSY read from its GPIO, 185 us. That is the path below.
 * - THE LOOP CANNOT SLEEP. Tick sleeps outlast the FIFO, and on V1 the chip's
 *   FIFO IRQ reaches the P4 only through the XL9535, whose INT needs ~1 ms of
 *   I2C to acknowledge. So the task runs at priority 1 on core 1, below
 *   everything else there, and owns that core's idle time while it streams:
 *   125 kS/s ran 30 s clean that way (gaps <= 590 us). Core 1's idle task
 *   leaves the watchdog for the duration and this task joins it instead
 *   (core1_owned()).
 * - One open-ended session per listen (lr2021_iq_stream_session): FIFO reads
 *   of up to kFifoRead bytes, the FIFO's level read on one pass in
 *   kLevelEvery and, in between, 90 % of what the nominal rate delivered
 *   since -- a wrong guess is a FIFO underflow, which the checked stream
 *   catches before the block is published. Measured on V1 at 125 kS/s, 6 s
 *   each: 256-byte reads with a level read in eight passes, 3,926 level reads
 *   and gaps <= 0.87 ms; in four passes, 7,667 and 0.88 ms; 512-byte reads in
 *   four, 7,709 and 1.31 ms; 1,020-byte reads (lr2021-sdr's figure on its
 *   register-level bus at 26.67 MHz) left ~1.9 ms between passes through this
 *   driver at 16 MHz and overflowed the FIFO. The session ends with a hard reset
 *   (the raw routing must not survive into anything else); one that fails is
 *   re-armed here and counted as a restart.
 * - The receive configuration is the library's own (lr2021_iq_configure): LoRa
 *   SF7 at 31.25 kHz, which makes the routed source 125 kS/s, on the LF path
 *   below 1.5 GHz and the HF path above: measured clean on V1 from 104 MHz to
 *   2.74 GHz, and from 85 MHz with the synthesizer's word written by hand
 *   (board_lora_low.h).
 */
#include "board_lora_iq.h"

#include "sdkconfig.h"

#include <string.h>

#include "board.h"
#include "board_iq.h"
#include "board_lora_fsk.h"
#include "board_lora_lend.h"
#include "board_lora_low.h"
#include "board_lora_subghz.h"
#include "lora_fsk_iq.h"
#include "lora_iq_params.h"
#include "radio_bus.h"
#include "driver/gpio.h"
#include "driver/gptimer.h"
#include "driver/spi_master.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lilygo_device_driver.h"
#include "bus/spi/hardware_spi.h"
#include "common/lr_context.h"

extern "C" {
#include "lr2021_iq.h"
#include "lr2021_iq_dev.h"
#include "lr2021_iq_tx.h"
#include "lr20xx_hal.h"
#include "lr20xx_radio_common.h"
#include "lr20xx_radio_fifo.h"
#include "lr20xx_radio_ook.h"
#include "lr20xx_system.h"
}

static const char *TAG = "lora_iq";

/* THE DEVICE HANDLE IS PRIVATE TO LILYGO'S HardwareSpi, and the fast path
 * needs it: the same device, so CS and the bus stay the driver's. A pointer to
 * member named in an explicit instantiation is the standard-conforming way to
 * reach it; a rename in the driver fails this at compile time, not at run time. */
template <typename Tag, typename Tag::type M>
struct PrivateMember {
    friend typename Tag::type get(Tag)
    {
        return M;
    }
};
struct SpiDeviceOf {
    typedef spi_device_handle_t cpp_bus_driver::HardwareSpi::*type;
    friend type get(SpiDeviceOf);
};
template struct PrivateMember<SpiDeviceOf, &cpp_bus_driver::HardwareSpi::spi_device_>;

static constexpr uint32_t kSpiHz = 16000000;          /* the LR2021's maximum */
#if defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4_AIR)
static constexpr gpio_num_t kBusy = (gpio_num_t)lilygo_device_driver::t_display_p4_air::gpio::lr2021::kBusy;
#else
static constexpr gpio_num_t kBusy = (gpio_num_t)lilygo_device_driver::t_display_p4::gpio::lr2021::kBusy;
#endif
/* The session's FIFO reads and level checks: see the top of this file. */
static constexpr unsigned kFifoRead = LORA_IQ_FIFO_READ;
static constexpr unsigned kCheckBytes = LORA_IQ_CHECK_BYTES;
static constexpr unsigned kLevelEvery = LORA_IQ_LEVEL_EVERY;
static constexpr size_t kFrameMax = 1020;             /* FIFO data in one frame (lr2021_iq_hal) */
static constexpr size_t kXferBytes = kFrameMax + 4;   /* and its command or status bytes */
static constexpr uint32_t kRssiPeriodUs = 10000;

static TaskHandle_t s_task;
static TaskHandle_t volatile s_st_task;                /* the paced stream's, below */
static volatile bool s_stop;
static bool s_on;
static uint32_t s_hz;
static board_lora_iq_sink s_sink;
static void *s_ctx;
static volatile float s_rssi = -127.0f;
static volatile uint32_t s_restarts;

static spi_device_handle_t s_dev;
static uint8_t *s_tx, *s_rx;                           /* DMA-capable, internal */
static uint8_t *s_staging;                             /* the session's blocks */
static bool s_fast;
static int64_t s_rssi_at;
static volatile uint32_t s_rssi_period = kRssiPeriodUs;
static lr2021_iq_profile s_prof;
static uint16_t s_chip_errors;                         /* GetErrors after configure() */

static inline int64_t now_us(void)
{
    return esp_timer_get_time();
}
static const void *ctx(void)
{
    auto *r = board_lora_lend_chip();
    return r ? r->context() : nullptr;
}

/* --- the fast path ----------------------------------------------------------- */

static bool busy_wait(void)
{
    const int64_t end = now_us() + 100000;
    while (gpio_get_level(kBusy)) {
        if (now_us() > end) {
            return false;
        }
    }
    return true;
}

static bool xfer(size_t n)
{
    spi_transaction_t t = {};
    t.length = n * 8;
    t.tx_buffer = s_tx;
    t.rx_buffer = s_rx;
    t.override_freq_hz = kSpiHz;
    return spi_device_polling_transmit(s_dev, &t) == ESP_OK;
}

/* A read command: the command frame, then the response after BUSY falls. */
static int fast_read(uint16_t op, uint8_t *out, size_t n)
{
    if (!busy_wait()) {
        return LR2021_IQ_TIMEOUT;
    }
    s_tx[0] = (uint8_t)(op >> 8);
    s_tx[1] = (uint8_t)op;
    if (!xfer(2)) {
        return LR2021_IQ_IO;
    }
    if (!busy_wait()) {
        return LR2021_IQ_TIMEOUT;
    }
    memset(s_tx, 0, n + 2);
    if (!xfer(n + 2)) {
        return LR2021_IQ_IO;
    }
    memcpy(out, s_rx + 2, n);
    return 0;
}

/* The RX FIFO: one frame, the data after its two status bytes. */
static int fast_fifo(uint8_t *out, size_t n)
{
    if (n > kFrameMax) {
        return LR2021_IQ_ARGUMENT;
    }
    if (!busy_wait()) {
        return LR2021_IQ_TIMEOUT;
    }
    memset(s_tx, 0, n + 2);
    s_tx[1] = 0x01;
    if (!xfer(n + 2)) {
        return LR2021_IQ_IO;
    }
    memcpy(out, s_rx + 2, n);
    return 0;
}

/* The TX FIFO (command 0x0002): the data in the same frame. */
static int fast_fifo_write(const uint8_t *in, size_t n)
{
    if (!n || n > kFrameMax) {
        return LR2021_IQ_ARGUMENT;
    }
    if (!busy_wait()) {
        return LR2021_IQ_TIMEOUT;
    }
    s_tx[0] = 0x00;
    s_tx[1] = 0x02;
    memcpy(s_tx + 2, in, n);
    return xfer(n + 2) ? 0 : LR2021_IQ_IO;
}

/* --- a paced reader (board_iq.h, the end of this file) --------------------
 *
 * With s_paced set, the loop sleeps at every level read until the timer's next
 * tick, instead of owning core 1. */
static bool s_paced;
static TaskHandle_t s_paced_task;

static bool IRAM_ATTR paced_tick(gptimer_handle_t, const gptimer_alarm_event_data_t *, void *)
{
    BaseType_t woken = pdFALSE;
    if (s_paced_task) {
        vTaskNotifyGiveFromISR(s_paced_task, &woken);
    }
    return woken == pdTRUE;
}

/* --- the library's hooks ----------------------------------------------------- */

static int status_ok(void)
{
    lr20xx_system_stat1_t s1 = {};
    lr20xx_system_stat2_t s2 = {};
    lr20xx_system_irq_mask_t irq;
    if (lr20xx_system_get_status(ctx(), &s1, &s2, &irq) != LR20XX_STATUS_OK) {
        return LR2021_IQ_IO;
    }
    return (s1.command_status == LR20XX_SYSTEM_CMD_STATUS_OK ||
               s1.command_status == LR20XX_SYSTEM_CMD_STATUS_DATA)
               ? 0
               : LR2021_IQ_DATA;
}

static int command(uint16_t op, const uint8_t *a, size_t n)
{
    const uint8_t cmd[2] = {(uint8_t)(op >> 8), (uint8_t)op};
    if (lr20xx_hal_write(ctx(), cmd, 2, a, (uint16_t)n) != LR20XX_HAL_STATUS_OK) {
        return LR2021_IQ_IO;
    }
    return status_ok();
}

/* THE FRONT END'S CALIBRATION HEARS THE ANTENNA, and the chip refuses it where
 * a strong station is on: beside a town's cells, nearly every time from 936 to
 * 952 MHz (measured on V1). So where it is refused it is done lower, 16 MHz at
 * a time -- in that band, where only phones send -- and, refused there too,
 * left as the reset had it. */
static constexpr uint16_t kOpCalibFe = 0x0123;         /* first argument: the frequency / 4 MHz, bit 15 the HF path */
static constexpr uint16_t kOpClearErrors = 0x0111;
static constexpr unsigned kCalStep = 4, kCalSteps = 3;
static constexpr unsigned kCalLowest = 150 / 4;

static int calibrate_fe(const uint8_t *a, size_t n)
{
    uint8_t b[6];
    if (n != sizeof b) {
        return LR2021_IQ_ARGUMENT;
    }
    memcpy(b, a, n);
    const unsigned cell = ((a[0] & 0x7Fu) << 8) | a[1];
    int e = command(kOpCalibFe, b, n);
    for (unsigned k = 1; e == LR2021_IQ_DATA && k <= kCalSteps && cell >= kCalLowest + k * kCalStep; k++) {
        const unsigned lower = cell - k * kCalStep;
        if (const int c = command(kOpClearErrors, nullptr, 0)) { /* the refusal stays among them */
            return c;
        }
        b[0] = (uint8_t)((a[0] & 0x80u) | (lower >> 8));
        b[1] = (uint8_t)lower;
        e = command(kOpCalibFe, b, n);
    }
    return e == LR2021_IQ_DATA ? command(kOpClearErrors, nullptr, 0) : e;
}

static int h_write(void *, uint16_t op, const uint8_t *a, size_t n)
{
    return op == kOpCalibFe ? calibrate_fe(a, n) : command(op, a, n);
}

static int read_args(const uint8_t *cmd, size_t n, uint8_t *out, size_t m)
{
    return lr20xx_hal_read(ctx(), cmd, (uint16_t)n, out, (uint16_t)m) == LR20XX_HAL_STATUS_OK ? 0
                                                                                              : LR2021_IQ_IO;
}

static int h_read(void *, uint16_t op, uint8_t *out, size_t n)
{
    /* The level and flag polls are the loop's hot path. Between them, every
     * s_rssi_period, the chip's own RSSI: the only reading of signal strength
     * the screen gets while streaming. */
    if (s_fast && (op == 0x011C || op == 0x011B)) {
        if (s_paced && op == 0x011C) {
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(5));
        }
        const int e = fast_read(op, out, n);
        if (!e && op == 0x011C && s_prof.receiving && now_us() - s_rssi_at >= s_rssi_period) {
            uint8_t raw[2] = {};
            if (!fast_read(0x020B, raw, 2) && raw[0]) {
                s_rssi = -(float)raw[0] - 0.5f * (float)(raw[1] & 1);
            }
            s_rssi_at = now_us();
        }
        return e;
    }
    const uint8_t cmd[2] = {(uint8_t)(op >> 8), (uint8_t)op};
    return read_args(cmd, 2, out, n);
}

static int h_read32(void *, uint32_t addr, uint32_t *v)
{
    const uint8_t cmd[6] = {0x01, 0x06, (uint8_t)(addr >> 16), (uint8_t)(addr >> 8), (uint8_t)addr, 1};
    uint8_t b[4];
    const int e = read_args(cmd, 6, b, 4);
    if (!e) {
        *v = ((uint32_t)b[0] << 24) | ((uint32_t)b[1] << 16) | ((uint32_t)b[2] << 8) | b[3];
    }
    return e;
}

static int h_write32(void *c, uint32_t addr, uint32_t v)
{
    const uint8_t a[11] = {(uint8_t)(addr >> 16), (uint8_t)(addr >> 8), (uint8_t)addr, 255, 255, 255, 255,
        (uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v};
    return h_write(c, 0x0105, a, sizeof a);
}

static int h_standby(void *c)
{
    const uint8_t a = 0;
    s_prof.receiving = false;
    return h_write(c, 0x0128, &a, 1);
}

static int h_receive(void *c)
{
    const uint8_t a[3] = {255, 255, 255};
    if (!lr_low_word_put(ctx(), s_prof.frequency_hz)) {
        return LR2021_IQ_IO;
    }
    const int e = h_write(c, 0x020C, a, 3);
    if (!e && !lr_low_locked(ctx(), s_prof.frequency_hz)) {
        h_standby(c);
        return LR2021_IQ_DATA;
    }
    s_prof.receiving = !e;
    return e;
}

static int h_clear_fifo(void *c)
{
    return h_write(c, 0x011E, nullptr, 0);
}

static int h_read_fifo(void *, uint8_t *out, size_t n)
{
    if (s_fast) {
        return fast_fifo(out, n);
    }
    return lr20xx_radio_fifo_read_rx(ctx(), out, (uint16_t)n) == LR20XX_STATUS_OK ? 0 : LR2021_IQ_IO;
}

static int h_write_fifo(void *, const uint8_t *in, size_t n)
{
    if (s_fast) {
        return fast_fifo_write(in, n);
    }
    return lr20xx_radio_fifo_write_tx(ctx(), in, (uint16_t)n) == LR20XX_STATUS_OK ? 0 : LR2021_IQ_IO;
}

static int h_fast(void *, bool on)
{
    if (on) {
        if (spi_device_acquire_bus(s_dev, portMAX_DELAY) != ESP_OK) {
            return LR2021_IQ_IO;
        }
        s_fast = true;
    } else if (s_fast) {
        s_fast = false;
        spi_device_release_bus(s_dev);
    }
    return 0;
}

/* A hard reset clears the raw routing and everything else: put back what
 * LILYGO's InitLr2021() configures (the same on V1, V2 and the AIR), minus its
 * sleep. */
static int reinit(void)
{
    const void *c = ctx();
    auto ok = [](lr20xx_status_t st) { return st == LR20XX_STATUS_OK; };
    auto rf_switch = [&](lr20xx_system_dio_t dio, uint8_t cfg) {
        return ok(lr20xx_system_set_dio_function(
                   c, dio, LR20XX_SYSTEM_DIO_FUNC_RF_SWITCH, LR20XX_SYSTEM_DIO_DRIVE_NONE)) &&
               ok(lr20xx_system_set_dio_rf_switch_cfg(c, dio, (lr20xx_system_dio_rf_switch_cfg_t)cfg));
    };
    const auto mask =
        (lr20xx_system_calibration_mask_t)(LR20XX_SYSTEM_CALIB_LF_RC_MASK | LR20XX_SYSTEM_CALIB_HF_RC_MASK |
                                           LR20XX_SYSTEM_CALIB_PLL_MASK | LR20XX_SYSTEM_CALIB_AAF_MASK |
                                           LR20XX_SYSTEM_CALIB_MU_MASK | LR20XX_SYSTEM_CALIB_PA_OFF_MASK);
    const bool r = ok(lr20xx_system_set_standby_mode(c, LR20XX_SYSTEM_STANDBY_MODE_RC)) &&
                   ok(lr20xx_system_set_tcxo_mode(c, LR20XX_SYSTEM_TCXO_CTRL_3_3V, 32768U)) &&
                   ok(lr20xx_system_set_reg_mode(c, LR20XX_SYSTEM_REG_MODE_DCDC)) &&
                   ok(lr20xx_radio_common_set_rx_tx_fallback_mode(c, LR20XX_RADIO_FALLBACK_STDBY_RC)) &&
                   ok(lr20xx_system_clear_irq_status(c, LR20XX_SYSTEM_IRQ_ALL_MASK)) &&
                   ok(lr20xx_system_calibrate(c, mask)) &&
                   rf_switch(LR20XX_SYSTEM_DIO_6, LR20XX_SYSTEM_DIO_RF_SWITCH_WHEN_RX_HF) &&
                   rf_switch(LR20XX_SYSTEM_DIO_7, LR20XX_SYSTEM_DIO_RF_SWITCH_WHEN_TX_HF) &&
                   rf_switch(LR20XX_SYSTEM_DIO_8,
                       LR20XX_SYSTEM_DIO_RF_SWITCH_WHEN_RX_LF | LR20XX_SYSTEM_DIO_RF_SWITCH_WHEN_TX_LF) &&
                   rf_switch(LR20XX_SYSTEM_DIO_10,
                       LR20XX_SYSTEM_DIO_RF_SWITCH_WHEN_RX_HF | LR20XX_SYSTEM_DIO_RF_SWITCH_WHEN_TX_HF) &&
                   ok(lr20xx_system_set_dio_function(
                       c, LR20XX_SYSTEM_DIO_11, LR20XX_SYSTEM_DIO_FUNC_IRQ, LR20XX_SYSTEM_DIO_DRIVE_NONE)) &&
                   ok(lr20xx_system_set_dio_irq_cfg(c, LR20XX_SYSTEM_DIO_11, LR20XX_SYSTEM_IRQ_NONE));
    return r ? 0 : LR2021_IQ_STATE;
}

static int h_reset(void *)
{
    if (lr20xx_system_reset(ctx()) != LR20XX_STATUS_OK) {
        return LR2021_IQ_IO;
    }
    vTaskDelay(pdMS_TO_TICKS(20));
    return reinit();
}

static int h_snapshot(void *, lr2021_iq_profile *p)
{
    *p = s_prof;
    return 0;
}
/* The next stream configures again; Meshtastic's comes back with the radio. */
static int h_restore(void *, const lr2021_iq_profile *)
{
    return 0;
}
static void h_nop(void *)
{
}
static uint64_t h_now(void *)
{
    return (uint64_t)now_us();
}
static void h_sleep(void *, unsigned us)
{
    esp_rom_delay_us(us);
}

static const lr2021_iq_hal HAL = {
    nullptr,
    h_nop,
    h_nop,
    h_snapshot,
    h_read32,
    h_write32,
    h_write,
    h_read,
    h_standby,
    h_receive,
    h_reset,
    h_restore,
    h_fast,
    h_clear_fifo,
    h_read_fifo,
    h_now,
    h_sleep,
    h_write_fifo,
};

/* lr2021-sdr's receive configuration (lr2021_iq_configure): LoRa SF7 at
 * `bw_hz`, which makes the routed source four times that -- the stream uses
 * 31.25 kHz, 125 kS/s -- the path the frequency selects, and the gain step
 * (0 = the AGC). The stream fixes it: the samples are after the AGC, and
 * with it a carrier stood 15 dB over the floor instead of 37 (V1). Below
 * 100 MHz the library leaves the chip at 100 and h_receive() does the rest.
 * The library lets an IMG_CAL error through; any other error, or a refused
 * command, fails the configuration. */
static int configure(uint32_t hz, uint32_t bw_hz, uint8_t gain_step)
{
    lr2021_iq_rx rx = {};
    rx.frequency_hz = hz;
    rx.bandwidth_hz = bw_hz;
    rx.gain_step = gain_step;
    rx.path = LR2021_IQ_PATH_AUTO;
    rx.route = LR2021_IQ_ROUTE_SOURCE2;
    uint16_t errors = 0;
    int e = lr2021_iq_configure(&HAL, &rx, &errors);
    s_chip_errors = errors;
    if (!e) {
        e = lr20xx_system_set_dio_irq_cfg(ctx(), LR20XX_SYSTEM_DIO_11, LR20XX_SYSTEM_IRQ_NONE) ==
                    LR20XX_STATUS_OK
                ? 0
                : LR2021_IQ_IO;
    }
    lr20xx_system_version_t v = {};
    lr20xx_system_get_version(ctx(), &v);
    s_prof = {};
    s_prof.lr2021 = v.major == 1;
    s_prof.fw_major = v.major;
    s_prof.fw_minor = v.minor;
    s_prof.configured = !e;
    s_prof.exclusive_lora = true;
    s_prof.spreading_factor = 7;
    s_prof.frequency_hz = hz;
    s_prof.bandwidth_hz = rx.bandwidth_hz;
    s_prof.rx_path = (uint8_t)lr2021_iq_path(hz, rx.path);
    s_prof.gain_step = rx.gain_step;
    s_prof.rx_boost = rx.boost;
    return e;
}

static bool sink(void *, const uint8_t *d, size_t n, uint64_t)
{
    esp_task_wdt_reset();
    if (s_sink) {
        s_sink(d, n, s_ctx);
    }
    return !s_stop;
}

/* --- the task ------------------------------------------------------------- */

/* A busy-polling task owns core 1: the task watchdog stops watching that
 * core's idle task, which cannot run, and the caller subscribes itself instead.
 * Through esp_task_wdt_reconfigure, because it also removes the idle hook --
 * esp_task_wdt_delete alone leaves the hook feeding a task the watchdog no
 * longer knows, and each time the idle task got in (any wait of the streaming
 * task) it printed an error line, ~6 ms of UART that overflowed the FIFO. */
static void core1_owned(bool owned)
{
    esp_task_wdt_config_t c = {};
    c.timeout_ms = CONFIG_ESP_TASK_WDT_TIMEOUT_S * 1000;
#if CONFIG_ESP_TASK_WDT_CHECK_IDLE_TASK_CPU0
    c.idle_core_mask |= 1u << 0;
#endif
#if CONFIG_ESP_TASK_WDT_CHECK_IDLE_TASK_CPU1
    if (!owned) {
        c.idle_core_mask |= 1u << 1;
    }
#endif
#if CONFIG_ESP_TASK_WDT_PANIC
    c.trigger_panic = true;
#endif
    esp_task_wdt_reconfigure(&c);
    if (owned) {
        esp_task_wdt_add(NULL);
    } else {
        esp_task_wdt_delete(NULL);
    }
}

/* The SPI device, asked for on every loan: LILYGO's driver removes it when the
 * radio sleeps and adds a new one when it wakes, so there is none before a loan
 * from a sleeping radio, and the handle of the last loan may be gone. */
static bool device(void)
{
    auto *lr = static_cast<usp_cpp_bus_driver::LrContext *>(const_cast<void *>(ctx()));
    s_dev = lr && lr->bus ? static_cast<cpp_bus_driver::HardwareSpi *>(lr->bus.get())->*get(SpiDeviceOf()) : nullptr;
    return s_dev;
}

static void iq_task(void *)
{
    bool lent = board_lora_lend_take(&s_stop);
    if (lent && !device()) {
        board_lora_lend_give();
        lent = false;
    }
    if (!lent) {
        ESP_LOGW(TAG, "the LR2021 could not be borrowed");
        s_task = NULL;
        vTaskDelete(NULL);
        return;
    }
    core1_owned(true);
    /* What a sweep left set, its receive filter above all, outlives configure(). */
    radio_bus_lock();
    h_reset(nullptr);
    radio_bus_unlock();

    while (!s_stop) {
        radio_bus_lock();
        int e = configure(s_hz, 31250, LR20XX_RADIO_COMMON_GAIN_STEP_G10);
        lr2021_iq_result r = {};
        lr2021_iq_session ses = {};
        ses.duration_ms = 0;                             /* until the sink stops it */
        ses.fifo_capacity = 1024;
        ses.max_read = kFifoRead;
        ses.check_bytes = kCheckBytes;
        ses.buffer = s_staging;
        ses.buffer_size = kCheckBytes + kFifoRead;
        ses.level_every = kLevelEvery;
        s_rssi_at = 0;
        if (!e) {
            e = lr2021_iq_stream_session(&HAL, &ses, sink, nullptr, &r);
        } else {
            h_reset(nullptr);
        }
        radio_bus_unlock();
        /* UART output costs ~87 us a character on this task: one line a
         * session, and a failed one is the warning below. */
        if (!e) {
            ESP_LOGI(TAG,
                "session %lu Hz: %llu pairs in %llu ms, %lu level reads, FIFO peak %lu, "
                "longest gap %llu us",
                (unsigned long)s_hz, (unsigned long long)(r.validated_bytes / 4),
                (unsigned long long)(r.elapsed_us / 1000), (unsigned long)r.polls,
                (unsigned long)r.max_fifo_level, (unsigned long long)r.max_service_gap_us);
        }
        if (e && !s_stop && !r.stopped_by_sink) {
            s_restarts = s_restarts + 1;
            if (s_restarts < 4 || (s_restarts % 32) == 0) {
                ESP_LOGW(TAG,
                    "stream ended (%d, FIFO flags 0x%02X, chip errors 0x%04X, longest gap %llu us); "
                    "restarted %lu times",
                    e, r.fifo_flags, s_chip_errors, (unsigned long long)r.max_service_gap_us,
                    (unsigned long)s_restarts);
            }
            esp_task_wdt_reset();                        /* no block reached the sink */
            vTaskDelay(pdMS_TO_TICKS(5));
        }
    }

    core1_owned(false);
    s_rssi = -127.0f;
    board_lora_lend_give();
    s_task = NULL;
    vTaskDelete(NULL);
}

int board_lora_iq_configure_locked(uint32_t hz, uint32_t bw_hz, uint8_t gain_step)
{
    return configure(hz, bw_hz, gain_step);
}

int board_lora_iq_reset_locked(void)
{
    return h_reset(nullptr);
}

/* The SPI device behind LILYGO's driver, and the buffers the fast path uses. */
static bool buffers(void)
{
    if (!s_tx) {
        s_tx = (uint8_t *)heap_caps_malloc(kXferBytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    }
    if (!s_rx) {
        s_rx = (uint8_t *)heap_caps_malloc(kXferBytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    }
    if (!s_staging) {
        s_staging = (uint8_t *)heap_caps_malloc(kCheckBytes + kFifoRead, MALLOC_CAP_SPIRAM);
    }
    return s_tx && s_rx && s_staging;
}

bool board_lora_iq_start(uint32_t frequency_hz, board_lora_iq_sink sink_fn, void *sink_ctx)
{
    if (s_on) {
        board_lora_iq_stop();
    }
    if (s_task || s_st_task || !board_lora_spectrum_available() || !board_lora_lend_chip()) {
        return false;
    }
    if (!buffers()) {
        return false;
    }

    s_hz = frequency_hz;
    s_sink = sink_fn;
    s_ctx = sink_ctx;
    s_restarts = 0;
    s_rssi = -127.0f;
    s_rssi_period = kRssiPeriodUs;
    s_stop = false;
    /* Priority 1 on core 1: see the top of this file. */
    if (xTaskCreatePinnedToCore(iq_task, "lora_iq", 6144, NULL, 1, &s_task, 1) != pdPASS) {
        s_task = NULL;
        return false;
    }
    s_on = true;
    return true;
}

void board_lora_iq_stop(void)
{
    if (!s_on) {
        return;
    }
    s_on = false;
    s_stop = true;
    /* The sink returns false on the next FIFO block, the library resets the
     * chip, and the task gives the radio back. */
    for (int i = 0; i < 100 && s_task; i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    s_sink = nullptr;
}

bool board_lora_iq_running(void)
{
    return s_on;
}
float board_lora_iq_rssi(void)
{
    return s_on ? s_rssi : -127.0f;
}
uint32_t board_lora_iq_restarts(void)
{
    return s_restarts;
}

/* --- OOK transmit: a pulse list on the OOK modem ------------------------------
 *
 * The LR2021's OOK packet engine keys the carrier from the payload bits at a
 * fixed bitrate. A remote's runs (signed microseconds, positive = on) are
 * quantised to that grid -- kBitUs per bit -- and packed MSB first, with no
 * preamble, sync, CRC, encoding or header, so what goes on air is the envelope
 * the CC1101 would have transmitted. The FIFO is fed as it drains, as the
 * walkie's packet TX does; the radio is borrowed for the burst and given back.
 * The band's legality and the per-shot confirmation are the app's (board.h). */
static constexpr uint32_t kBitUs = 10;                 /* 100 kbps grid */
static constexpr uint32_t kOokMaxBytes = 8192;         /* ~650 ms at 10 us/bit */
static constexpr uint16_t kTxFifoBytes = 256;
static uint8_t *s_ook_bits;

static size_t ook_pack(const int32_t *pulses, size_t count)
{
    if (!s_ook_bits) {
        s_ook_bits = (uint8_t *)heap_caps_malloc(kOokMaxBytes, MALLOC_CAP_SPIRAM);
    }
    if (!s_ook_bits) {
        return 0;
    }
    memset(s_ook_bits, 0, kOokMaxBytes);
    size_t bit = 0;
    const size_t max_bits = kOokMaxBytes * 8;
    for (size_t i = 0; i < count && bit < max_bits; i++) {
        const int32_t run = pulses[i];
        if (!run) {
            continue;
        }
        const uint32_t us = run > 0 ? (uint32_t)run : (uint32_t)(-(int64_t)run);
        uint32_t nbits = (us + kBitUs / 2) / kBitUs;
        if (!nbits) {
            nbits = 1;
        }
        if (run > 0) {
            for (uint32_t k = 0; k < nbits && bit < max_bits; k++, bit++) {
                s_ook_bits[bit >> 3] |= (uint8_t)(0x80u >> (bit & 7));
            }
        } else {
            bit += nbits;                               /* zeros: carrier off */
            if (bit > max_bits) {
                bit = max_bits;
            }
        }
    }
    return (bit + 7) >> 3;                               /* payload bytes */
}

static bool ook_configure(usp_cpp_bus_driver::Lr20xx &r, uint32_t hz, int8_t dbm, uint16_t payload)
{
    lr20xx_radio_ook_mod_params_t m = {};
    m.br = 1000000u / kBitUs;                            /* MSB 0: bits per second */
    m.pulse_shape = LR20XX_RADIO_OOK_PULSE_SHAPE_OFF;
    m.bw = LR20XX_RADIO_FSK_COMMON_RX_BW_476_000_HZ;     /* TX ignores the RX filter */
    m.mag_depth = LR20XX_RADIO_OOK_MAG_DEPTH_FULL;

    lr20xx_radio_ook_pkt_params_t p = {};
    p.pbl_length_in_bit = 0;
    p.address_filtering = LR20XX_RADIO_OOK_ADDRESS_FILTERING_DISABLED;
    p.header_mode = LR20XX_RADIO_OOK_HEADER_IMPLICIT;
    p.payload_length = payload;
    p.crc = LR20XX_RADIO_OOK_CRC_OFF;
    p.encoding = LR20XX_RADIO_OOK_ENCODING_OFF;

    lr20xx_radio_common_pa_cfg_t pa = {};
    pa.pa_sel = LR20XX_RADIO_COMMON_PA_SEL_LF;
    pa.pa_lf_mode = LR20XX_RADIO_COMMON_PA_LF_MODE_FSM;
    pa.pa_lf_duty_cycle = 4;
    pa.pa_lf_slices = 2;
    pa.pa_hf_duty_cycle = 16;
    const lr20xx_radio_common_front_end_calibration_value_t cal = {LR20XX_RADIO_COMMON_RX_PATH_LF, hz};

    auto ok = [](lr20xx_status_t s) { return s == LR20XX_STATUS_OK; };
    return ok(r.Invoke(lr20xx_system_set_standby_mode, LR20XX_SYSTEM_STANDBY_MODE_XOSC)) &&
           ok(r.Invoke(lr20xx_system_set_dio_irq_cfg, LR20XX_SYSTEM_DIO_11, LR20XX_SYSTEM_IRQ_NONE)) &&
           ok(r.Invoke(lr20xx_radio_common_set_pkt_type, LR20XX_RADIO_COMMON_PKT_TYPE_OOK)) &&
           ok(r.Invoke(lr20xx_radio_common_calibrate_front_end_helper, &cal, (uint8_t)1)) &&
           ok(r.Invoke(lr20xx_radio_common_set_rf_freq, hz)) &&
           ok(r.Invoke(lr20xx_radio_ook_set_modulation_params, &m)) &&
           ok(r.Invoke(lr20xx_radio_ook_set_packet_params, &p)) &&
           ok(r.Invoke(lr20xx_radio_common_set_pa_cfg, &pa)) &&
           ok(r.Invoke(lr20xx_radio_common_select_pa, LR20XX_RADIO_COMMON_PA_SEL_LF)) &&
           ok(r.Invoke(lr20xx_radio_common_set_tx_params, (int8_t)(dbm * 2), LR20XX_RADIO_COMMON_RAMP_48_US));
}

bool board_lora_ook_tx(uint32_t hz, int8_t dbm, const int32_t *pulses, size_t count)
{
    if (!pulses || count < 2 || !board_lora_spectrum_available()) {
        return false;
    }
    const size_t n = ook_pack(pulses, count);
    if (n < 1) {
        return false;
    }

    board_lora_iq_stop();                                /* in case it was listening */
    if (!board_lora_lend_take(nullptr)) {
        return false;
    }
    auto &r = *board_lora_lend_chip();
    auto inv = [&](auto fn, auto... a) { return r.Invoke(fn, a...) == LR20XX_STATUS_OK; };

    board_lora_lend_lock();
    bool ok = ook_configure(r, hz, dbm, (uint16_t)(n > 65535 ? 65535 : n)) &&
              inv(lr20xx_system_clear_irq_status, LR20XX_SYSTEM_IRQ_ALL_MASK) &&
              inv(lr20xx_radio_fifo_clear_tx);
    size_t sent = 0;
    if (ok) {
        const uint16_t first = (uint16_t)(n < kTxFifoBytes ? n : kTxFifoBytes);
        ok = inv(lr20xx_radio_fifo_write_tx, s_ook_bits, first) &&
             inv(lr20xx_radio_common_set_tx, (uint32_t)0);
        sent = first;
    }
    board_lora_lend_unlock();

    const int64_t deadline = now_us() + 4000000;         /* a frame is tens of ms */
    bool done = false;
    while (ok && !done && now_us() < deadline) {
        vTaskDelay(1);
        board_lora_lend_lock();
        uint16_t level = 0;
        if (r.Invoke(lr20xx_radio_fifo_get_tx_level, &level) != LR20XX_STATUS_OK) {
            ok = false;
        }
        if (ok && sent < n && level < kTxFifoBytes) {
            size_t room = kTxFifoBytes - level;
            size_t owed = n - sent;
            size_t m = room < owed ? room : owed;
            if (m &&
                r.Invoke(lr20xx_radio_fifo_write_tx, s_ook_bits + sent, (uint16_t)m) == LR20XX_STATUS_OK) {
                sent += m;
            }
        }
        lr20xx_system_stat1_t s1 = {};
        lr20xx_system_stat2_t s2 = {};
        lr20xx_system_irq_mask_t irq = LR20XX_SYSTEM_IRQ_NONE;
        if (ok && r.Invoke(lr20xx_system_get_status, &s1, &s2, &irq) == LR20XX_STATUS_OK &&
            (irq & LR20XX_SYSTEM_IRQ_TX_DONE)) {
            done = true;
        }
        board_lora_lend_unlock();
    }

    board_lora_lend_lock();
    r.Invoke(lr20xx_system_set_standby_mode, LR20XX_SYSTEM_STANDBY_MODE_RC);
    r.Invoke(lr20xx_system_clear_irq_status, LR20XX_SYSTEM_IRQ_ALL_MASK);
    board_lora_lend_unlock();
    board_lora_lend_give();
    ESP_LOGI(TAG, "OOK TX %u Hz %d dBm: %u bytes, %s", (unsigned)hz, dbm, (unsigned)n,
        done ? "done" : "no TX_DONE");
    return ok && done;
}

/* --- FSK transmit: a pulse list as I/Q -----------------------------------------
 *
 * The OOK modem keys a carrier on and off; an FSK preset's list needs the
 * carrier moved instead, which none of the chip's documented modems take as a
 * timing list. lr2021-sdr's I/Q transmit (lr2021_iq_tx, ROM 1.24 command
 * 0x0293) plays baseband pairs, so the list becomes a phasor turning at +dev or
 * -dev (lora_fsk_iq.h) at 125,000 pairs a second -- the rate lr2021-sdr
 * measured to keep a 2-FSK deviation; 76,800 halves it and 38,400 inverts it.
 * Inside the tested contract only (LR2021_IQ_TX_CHECKED): the LF PA, 150-960
 * MHz, at most +10 dBm, |IQ| below the PA's saturation, 900 ms a burst.
 *
 * The library feeds the 1 KiB TX FIFO by polling it, 4 ms from empty at this
 * rate, so the burst runs as the stream does: on core 1 at priority 1, owning
 * that core's idle time (the top of this file). The caller blocks until it is
 * done. A list longer than one burst (32,767 pairs, 262 ms) goes out as
 * several, each ended on a run boundary and its last tone held 8 pairs more
 * (lora_fsk_iq.h), with the chip's reset between them. A deviation past
 * LORA_FSK_MAX_DEV_HZ is refused rather than sent compressed: FM476 goes
 * only through the synthesizer (board_lora_subghz.h). */
static constexpr uint32_t kFskRate = LORA_FSK_RATE;
static constexpr int kFskRadius = LORA_FSK_RADIUS;     /* lr2021-sdr: saturation near 64 */
static constexpr uint32_t kFskMaxDev = LORA_FSK_MAX_DEV_HZ; /* past it the chip compresses the tone */
static constexpr int8_t kFskMaxDbm = LR2021_IQ_TX_MAX_POWER / 2;

struct FskJob {
    uint32_t hz, dev_hz;
    int8_t dbm;
    const int32_t *pulses;
    size_t count;
    TaskHandle_t waiter;
    bool ok;
};
static int8_t *s_fsk_iq;                               /* one burst, PSRAM */

static void fsk_task(void *arg)
{
    auto *job = static_cast<FskJob *>(arg);
    job->ok = false;
    const bool lent = board_lora_lend_take(nullptr);
    if (lent && !device()) {
        board_lora_lend_give();
    } else if (lent) {
        core1_owned(true);

        radio_bus_lock();
        int e = configure(job->hz, 31250, LR20XX_RADIO_COMMON_GAIN_STEP_G10);
        lora_fsk_iq_cursor cur = {};
        unsigned bursts = 0;
        lr2021_iq_tx_result r = {};
        while (!e) {
            const size_t n = lora_fsk_iq_fill(job->pulses, job->count, kFskRate, job->dev_hz, kFskRadius,
                &cur, s_fsk_iq, LR2021_IQ_TX_MAX_SAMPLES);
            if (!n) {
                break;
            }
            lr2021_iq_tx tx = {};
            tx.samples = s_fsk_iq;
            tx.pairs = n;
            tx.repeats = 1;
            tx.rate_hz = kFskRate;
            tx.frequency_hz = job->hz;
            tx.power_half_db = job->dbm * 2;
            tx.pa = LR2021_IQ_PA_LF;
            tx.flags = LR2021_IQ_TX_CHECKED;
            e = lr2021_iq_transmit(&HAL, nullptr, &tx, &r);
            esp_task_wdt_reset();
            bursts++;
        }
        radio_bus_unlock();
        job->ok = !e && bursts > 0;
        ESP_LOGI(TAG,
            "FSK TX %lu Hz +/-%lu Hz %d dBm: %u bursts, %s (%d, flags 0x%02X, FIFO low %u, "
            "longest gap %llu us)",
            (unsigned long)job->hz, (unsigned long)job->dev_hz, job->dbm, bursts, job->ok ? "done" : "failed",
            e, r.tx_flags, r.min_level, (unsigned long long)r.max_service_gap_us);

        core1_owned(false);
        board_lora_lend_give();
    }
    xTaskNotifyGive(job->waiter);
    vTaskDelete(NULL);
}

bool board_lora_fsk_tx(uint32_t hz, int8_t dbm, uint32_t dev_hz, const int32_t *pulses, size_t count)
{
    if (!pulses || count < 2 || !dev_hz || !board_lora_spectrum_available()) {
        return false;
    }
    /* The synthesizer first (board_lora_subghz.h): this path is for a list
     * its table cannot hold, or a chip whose program does not load. */
    const board_lora_pll_result pll = board_lora_pll_fsk_tx(hz, dbm, dev_hz, pulses, count);
    if (pll != BOARD_LORA_PLL_UNTRIED) {
        return pll == BOARD_LORA_PLL_SENT;
    }
    if (dev_hz > kFskMaxDev) {
        ESP_LOGW(TAG, "FSK TX +/-%lu Hz: past the I/Q transmit's %lu Hz, not sent", (unsigned long)dev_hz,
            (unsigned long)kFskMaxDev);
        return false;
    }
    board_lora_iq_stop();                                /* in case it was listening */
    if (s_task || !buffers()) {
        return false;
    }
    if (!s_fsk_iq) {
        s_fsk_iq = (int8_t *)heap_caps_malloc(2 * LR2021_IQ_TX_MAX_SAMPLES, MALLOC_CAP_SPIRAM);
    }
    if (!s_fsk_iq) {
        return false;
    }

    FskJob job = {
        hz, dev_hz, dbm < kFskMaxDbm ? dbm : kFskMaxDbm, pulses, count, xTaskGetCurrentTaskHandle(), false};
    TaskHandle_t t = NULL;
    if (xTaskCreatePinnedToCore(fsk_task, "lora_fsk", 6144, &job, 1, &t, 1) != pdPASS) {
        return false;
    }
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    return job.ok;
}

/* --- the stream beside the system: board_iq.h --------------------------------
 *
 * The chip's routed source 0 behind an FSK receive filter, one byte each of I
 * and Q (docs/apps/FM.md §2 has the figures). 250,000 pairs a second is 500 KB/s,
 * the same as the narrow stream above: 2 ms of FIFO. What differs is the
 * company it keeps: this one runs for hours beside the shell and the audio, and
 * a priority 1 loop on core 1 lost the FIFO twice in 20 s of an idle system,
 * 23 times with the screen redrawing. So it reads at priority 22 and sleeps
 * between reads on a timer of its own, which leaves core 1 close to half its
 * time and its idle task fed: no cut in the same conditions, the FIFO never
 * past 616 bytes. */
static constexpr uint32_t kStFilterHz = 250000;        /* 200 kHz loses 13 dB or more on some stations */
static constexpr uint32_t kStPaceUs = 640;             /* 320 bytes */
static constexpr UBaseType_t kStPrio = 22;
static constexpr size_t kStSettle = BOARD_IQ_RATE_HZ * 2 * 40 / 1000; /* 40 ms that are the filters filling */
static constexpr int kStTries = 5;

static_assert(kCheckBytes + kFifoRead <= BOARD_IQ_BLOCK_MAX, "a sink block outgrows board_iq.h");

static volatile bool s_st_stop;
static volatile uint32_t s_st_want;
static uint32_t s_st_hz;
static uint8_t s_st_gain;
static volatile board_iq_state_t s_st_state;
static board_iq_sink s_st_sink;
static void *s_st_ctx;
static size_t s_st_skip;
static bool s_st_first;
static int s_st_failed;                                /* sessions in a row without a block */
static volatile uint32_t s_st_restarts;

static bool st_stream_sink(void *, const uint8_t *d, size_t n, uint64_t)
{
    if (s_st_skip >= n) {
        s_st_skip -= n;
    } else {
        s_st_skip = 0;
        s_st_failed = 0;
        s_st_state = BOARD_IQ_RUNNING;
        s_st_sink((const int8_t *)d, n, s_st_hz, s_st_first, s_st_ctx);
        s_st_first = false;
    }
    return !s_st_stop && s_st_want == s_st_hz;
}

/* Lock held, the chip fresh from a reset. */
static int st_configure(uint32_t hz)
{
    lr20xx_radio_fsk_common_bw_t code;
    if (lr20xx_radio_fsk_get_rx_bandwidth(kStFilterHz, &code) != LR20XX_STATUS_OK) {
        return LR2021_IQ_ARGUMENT;
    }
    lr2021_iq_rx rx = {};
    rx.frequency_hz = hz;
    rx.bandwidth_hz = 62500;
    rx.path = LR2021_IQ_PATH_AUTO;
    rx.route = LR2021_IQ_ROUTE_SOURCE0;
    rx.input_code = (uint8_t)code;
    rx.rate_hz = BOARD_IQ_RATE_HZ;
    rx.gain_step = s_st_gain;                          /* 0: the AGC, which pumps */
    uint16_t errors = 0;
    const int e = lr2021_iq_configure(&HAL, &rx, &errors);
    s_chip_errors = errors;
    if (e) {
        return e;
    }
    s_prof = {};
    s_prof.lr2021 = true;
    s_prof.fw_major = 1;
    s_prof.fw_minor = 24;
    s_prof.configured = true;
    s_prof.exclusive_lora = true;
    s_prof.spreading_factor = 7;
    s_prof.frequency_hz = hz;
    s_prof.bandwidth_hz = rx.bandwidth_hz;
    s_prof.rx_path = (uint8_t)lr2021_iq_path(hz, rx.path);
    s_prof.gain_step = rx.gain_step;
    s_prof.route = rx.route;
    s_prof.input_code = rx.input_code;
    s_prof.route_rate_hz = lr2021_iq_rx_rate(&rx);
    return 0;
}

/* One frequency, until the sink ends it or the stream breaks. */
static int st_session(gptimer_handle_t pace, lr2021_iq_result *r)
{
    s_st_hz = s_st_want;
    s_st_skip = kStSettle;
    s_st_first = true;
    s_rssi = -127.0f;
    s_rssi_at = 0;
    radio_bus_lock();
    int e = st_configure(s_st_hz);
    if (!e) {
        lr2021_iq_session ses = {};
        ses.fifo_capacity = 1024;
        ses.max_read = kFifoRead;
        ses.check_bytes = kCheckBytes;
        ses.buffer = s_staging;
        ses.buffer_size = kCheckBytes + kFifoRead;
        ses.level_every = 1;
        s_paced = true;
        gptimer_start(pace);
        e = lr2021_iq_stream_session(&HAL, &ses, st_stream_sink, nullptr, r);
        gptimer_stop(pace);
        s_paced = false;
    } else {
        h_reset(nullptr);
    }
    radio_bus_unlock();
    return e;
}

static gptimer_handle_t st_pace_new(void)
{
    gptimer_handle_t t = nullptr;
    gptimer_config_t c = {};
    c.clk_src = GPTIMER_CLK_SRC_DEFAULT;
    c.direction = GPTIMER_COUNT_UP;
    c.resolution_hz = 1000000;
    if (gptimer_new_timer(&c, &t) != ESP_OK) {
        return nullptr;
    }
    gptimer_event_callbacks_t cb = {};
    cb.on_alarm = paced_tick;
    gptimer_alarm_config_t a = {};
    a.alarm_count = kStPaceUs;
    a.flags.auto_reload_on_alarm = true;
    if (gptimer_register_event_callbacks(t, &cb, nullptr) != ESP_OK || gptimer_enable(t) != ESP_OK) {
        gptimer_del_timer(t);
        return nullptr;
    }
    if (gptimer_set_alarm_action(t, &a) != ESP_OK) {
        gptimer_disable(t);
        gptimer_del_timer(t);
        return nullptr;
    }
    return t;
}

/* Until it is stopped, or the chip has refused kStTries times in a row. */
static void st_receive(gptimer_handle_t pace)
{
    radio_bus_lock();
    h_reset(nullptr);
    radio_bus_unlock();
    while (!s_st_stop) {
        lr2021_iq_result r = {};
        s_st_failed++;                                 /* the first block takes it back */
        const int e = st_session(pace, &r);
        if (!e || r.stopped_by_sink) {
            s_st_failed = 0;                           /* also a tune before the first block */
            continue;
        }
        s_st_restarts = s_st_restarts + 1;
        if (s_st_restarts < 4 || (s_st_restarts % 32) == 0) {
            ESP_LOGW(TAG, "stream ended (%d, FIFO flags 0x%02X, chip errors 0x%04X, longest gap %llu us), %lu so far",
                e, r.fifo_flags, s_chip_errors, (unsigned long long)r.max_service_gap_us, (unsigned long)s_st_restarts);
        }
        if (s_st_failed >= kStTries) {
            return;
        }
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}

static void st_task(void *)
{
    bool ok = board_lora_lend_take(&s_st_stop);
    if (ok) {
        gptimer_handle_t pace = device() ? st_pace_new() : nullptr;
        ok = pace != nullptr;
        if (ok) {
            s_paced_task = xTaskGetCurrentTaskHandle();
            st_receive(pace);
            s_paced_task = nullptr;
            gptimer_disable(pace);
            gptimer_del_timer(pace);
            ok = s_st_stop;
        }
        board_lora_lend_give();
    }
    if (!ok && !s_st_stop) {
        ESP_LOGW(TAG, "stream: the LR2021 did not answer or could not be borrowed");
    }
    s_st_state = s_st_stop ? BOARD_IQ_OFF : BOARD_IQ_FAILED;
    s_st_task = NULL;
    vTaskDeleteWithCaps(NULL);
}

extern "C" bool board_iq_available(void)
{
    return board_lora_spectrum_available();
}

extern "C" bool board_fm_available(void)
{
    return board_iq_available() && board_audio_ready();
}

extern "C" bool board_iq_start(uint32_t hz, uint8_t gain, board_iq_sink sink_fn, void *sink_ctx)
{
    if (board_lora_fsk_rx_holds(sink_fn)) {
        return false;
    }
    board_iq_stop();
    s_rssi_period = kRssiPeriodUs;
    if (s_task || s_st_task || !sink_fn || !board_iq_available() || !board_lora_lend_chip() || !buffers()) {
        return false;
    }
    s_st_want = hz;
    s_st_gain = gain <= BOARD_IQ_GAIN_MAX ? gain : BOARD_IQ_GAIN_MAX;
    s_st_sink = sink_fn;
    s_st_ctx = sink_ctx;
    s_st_restarts = 0;
    s_st_failed = 0;
    s_st_stop = false;
    s_st_state = BOARD_IQ_STARTING;
    /* The stack out of LP RAM, where a plain xTaskCreate may put it and each
     * access is many times slower. */
    TaskHandle_t *const task = const_cast<TaskHandle_t *>(&s_st_task);
    if (xTaskCreatePinnedToCoreWithCaps(
            st_task, "lora_iqs", 6144, NULL, kStPrio, task, 1, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA) != pdPASS &&
        xTaskCreatePinnedToCoreWithCaps(st_task, "lora_iqs", 6144, NULL, kStPrio, task, 1, MALLOC_CAP_SPIRAM) !=
            pdPASS) {
        s_st_task = NULL;
        s_st_state = BOARD_IQ_OFF;
        return false;
    }
    return true;
}

extern "C" void board_iq_tune(uint32_t hz)
{
    s_st_want = hz;
}

extern "C" void board_iq_stop(void)
{
    s_st_stop = true;
    for (int i = 0; i < 300 && s_st_task; i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    s_st_state = BOARD_IQ_OFF;
}

extern "C" board_iq_state_t board_iq_state(void)
{
    return s_st_state;
}

extern "C" float board_iq_rssi(void)
{
    return s_st_state == BOARD_IQ_RUNNING ? s_rssi : -127.0f;
}

extern "C" void board_iq_rssi_period(uint32_t us)
{
    s_rssi_period = us;
}

extern "C" uint32_t board_iq_restarts(void)
{
    return s_st_restarts;
}
