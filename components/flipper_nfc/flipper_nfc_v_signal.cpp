/* Transparent NFC-V RX uses the demodulated IRQ route used by Flipper.
 * A dedicated GPIO ISR timestamps pause edges; the protocol decoder never
 * allocates or logs. RMT supplies the TX envelope and 423.75 kHz carrier.
 * The worker owns the shared SPI bus for the transparent session, so another
 * radio's MOSI traffic cannot modulate the emulated card. */
#include "sdkconfig.h"
#include "flipper_nfc_v_signal.h"
#include "flipper_nfc_signal.h"
#include "furi_hal_nfc_i.h"
#if !defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4_AIR)
#include "driver/gpio.h"
#include "driver/gptimer.h"
#include "esp_timer.h"
#include "radio_bus.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#if defined(CONFIG_LILYGO_DEVICE_DRIVER_DEVICE_VERSION_V2)
static constexpr gpio_num_t kIrq = GPIO_NUM_27;
#else
static constexpr gpio_num_t kIrq = GPIO_NUM_26;
#endif
static flipper_nfc_v_decoder_t s_decoder;
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static gptimer_handle_t s_timer;
static bool s_entered, s_receiving, s_slow;
static uint64_t s_deadline;
static void edge(void *)
{
    bool ready = false;
    portENTER_CRITICAL_ISR(&s_lock);
    if (s_receiving) {
        ready = flipper_nfc_v_decoder_edge(&s_decoder, gpio_get_level(kIrq), esp_timer_get_time());
    }
    if (ready) {
        s_receiving = false;
    }
    portEXIT_CRITICAL_ISR(&s_lock);
    if (ready) {
        furi_hal_nfc_event_set(FuriHalNfcEventInternalTypeTransparentDataReceived);
    }
}
static bool idle(gptimer_handle_t, const gptimer_alarm_event_data_t *, void *)
{
    bool ready = false;
    portENTER_CRITICAL_ISR(&s_lock);
    if (s_receiving) {
        ready = flipper_nfc_v_decoder_idle(&s_decoder, esp_timer_get_time());
    }
    if (ready) {
        s_receiving = false;
    }
    portEXIT_CRITICAL_ISR(&s_lock);
    if (ready) {
        furi_hal_nfc_event_set(FuriHalNfcEventInternalTypeTransparentDataReceived);
    }
    return false;
}
extern "C" bool flipper_nfc_v_signal_init(void)
{
    if (!flipper_nfc_signal_init()) {
        return false;
    }
    gptimer_config_t config = {};
    config.clk_src = GPTIMER_CLK_SRC_DEFAULT;
    config.direction = GPTIMER_COUNT_UP;
    config.resolution_hz = 1000000;
    gptimer_event_callbacks_t callbacks = {};
    callbacks.on_alarm = idle;
    gptimer_alarm_config_t alarm = {};
    alarm.alarm_count = 100;
    alarm.flags.auto_reload_on_alarm = true;
    bool ok = gptimer_new_timer(&config, &s_timer) == ESP_OK;
    if (ok) {
        ok = gptimer_register_event_callbacks(s_timer, &callbacks, nullptr) == ESP_OK &&
             gptimer_set_alarm_action(s_timer, &alarm) == ESP_OK && gptimer_enable(s_timer) == ESP_OK;
    }
    if (!ok) {
        flipper_nfc_v_signal_deinit();
    }
    return ok;
}
extern "C" void flipper_nfc_v_signal_deinit(void)
{
    if (s_timer) {
        gptimer_disable(s_timer);
        gptimer_del_timer(s_timer);
        s_timer = nullptr;
    }
    flipper_nfc_signal_deinit();
}
extern "C" bool flipper_nfc_v_signal_enter(void)
{
    if (s_entered) {
        return true;
    }
    if (!s_timer) {
        return false;
    }
    radio_bus_lock();
    s_entered = true;
    s_slow = false;
    furi_hal_nfc_deinit_gpio_isr();
    gpio_set_intr_type(kIrq, GPIO_INTR_ANYEDGE);
    if (gpio_isr_handler_add(kIrq, edge, nullptr) != ESP_OK) {
        flipper_nfc_v_signal_exit();
        return false;
    }
    gpio_intr_disable(kIrq);
    if (gptimer_start(s_timer) != ESP_OK) {
        flipper_nfc_v_signal_exit();
        return false;
    }
    return true;
}
extern "C" void flipper_nfc_v_signal_exit(void)
{
    if (!s_entered) {
        return;
    }
    portENTER_CRITICAL(&s_lock);
    s_receiving = false;
    portEXIT_CRITICAL(&s_lock);
    gpio_intr_disable(kIrq);
    gpio_isr_handler_remove(kIrq);
    gptimer_stop(s_timer);
    st25r3916_direct_cmd(&furi_hal_spi_bus_handle_nfc, ST25R3916_CMD_UNMASK_RECEIVE_DATA);
    furi_hal_nfc_init_gpio_isr();
    s_entered = false;
    radio_bus_unlock();
}
extern "C" bool flipper_nfc_v_signal_arm(void)
{
    if (!s_entered) {
        return false;
    }
    gpio_intr_disable(kIrq);
    portENTER_CRITICAL(&s_lock);
    flipper_nfc_v_decoder_reset(&s_decoder);
    s_receiving = true;
    portEXIT_CRITICAL(&s_lock);
    st25r3916_direct_cmd(&furi_hal_spi_bus_handle_nfc, ST25R3916_CMD_TRANSPARENT_MODE);
    gpio_intr_enable(kIrq);
    return true;
}
/* Called only after the RX event: stop interrupts before copying the frame. */
extern "C" bool flipper_nfc_v_signal_read(uint8_t *data, size_t cap, size_t *length)
{
    gpio_intr_disable(kIrq);
    portENTER_CRITICAL(&s_lock);
    s_receiving = false;
    bool ok = s_decoder.ready && s_decoder.length <= cap;
    if (ok) {
        s_deadline = s_decoder.last + 366;
        *length = s_decoder.length;
        memcpy(data, s_decoder.data, *length);
        if (*length) {
            s_slow = !(data[0] & 2);
        }
    }
    portEXIT_CRITICAL(&s_lock);
    return ok;
}
extern "C" uint64_t flipper_nfc_v_signal_deadline(void)
{
    return s_deadline;
}
extern "C" bool flipper_nfc_v_signal_transmit(const uint8_t *data, size_t length, bool sof_only)
{
    return s_entered && flipper_nfc_signal_tx_v(data, length, s_slow, sof_only);
}
#else
extern "C" bool flipper_nfc_v_signal_init(void)
{
    return false;
}
extern "C" void flipper_nfc_v_signal_deinit(void)
{
}
extern "C" bool flipper_nfc_v_signal_enter(void)
{
    return false;
}
extern "C" void flipper_nfc_v_signal_exit(void)
{
}
extern "C" bool flipper_nfc_v_signal_arm(void)
{
    return false;
}
extern "C" bool flipper_nfc_v_signal_read(uint8_t *, size_t, size_t *)
{
    return false;
}
extern "C" uint64_t flipper_nfc_v_signal_deadline(void)
{
    return 0;
}
extern "C" bool flipper_nfc_v_signal_transmit(const uint8_t *, size_t, bool)
{
    return false;
}
#endif
