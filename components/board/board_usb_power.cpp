#include "board_usb_power.h"
#include "board_usb_power_policy.h"
#include "lilygo_device_driver.h"
#include "freertos/FreeRTOS.h"
#include "esp_timer.h"

#if !defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4) || \
    !defined(CONFIG_LILYGO_DEVICE_DRIVER_DEVICE_VERSION_V2)
#error "USB power control is exclusive to T-Display-P4 V2"
#endif

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static board_usb_power_status_t s_status;
static bool s_stopping;
static BoardUsbPowerPolicy s_policy;
static int64_t s_retry_at;
static bool (*s_shutdown)(void);

extern "C" void board_usb_power_set_shutdown(bool (*stop)(void))
{
    s_shutdown = stop;
}
extern "C" bool board_usb_power_shutdown(void)
{
    return !s_shutdown || s_shutdown();
}

struct Hardware {
    lilygo_device_driver::TDisplayP4Driver &driver;
    bool type_a(bool on)
    {
        return driver.IsXl9535Ready() &&
               driver.chip().xl9535->GpioWrite(
                   lilygo_device_driver::t_display_p4::gpio::xl9535::kTypeAUsbPowerEn, on ? 1 : 0);
    }
    bool boost(bool on)
    {
        return driver.IsAxp517Ready() && driver.chip().axp517->SetBoostEnable(on);
    }
};

extern "C" bool board_usb_power_request(uint8_t user, bool enabled)
{
    if (user != BOARD_USB_ETH && user != BOARD_USB_TYPE_A) {
        return false;
    }
    portENTER_CRITICAL(&s_mux);
    const bool allowed = !s_stopping;
    if (allowed) {
        if (enabled) {
            s_status.requested |= user;
        } else {
            s_status.requested &= ~user;
        }
    }
    portEXIT_CRITICAL(&s_mux);
    return allowed;
}

extern "C" void board_usb_power_status(board_usb_power_status_t *out)
{
    if (!out) {
        return;
    }
    portENTER_CRITICAL(&s_mux);
    *out = s_status;
    portEXIT_CRITICAL(&s_mux);
}

void board_usb_power_poll()
{
    board_usb_power_status_t status;
    board_usb_power_status(&status);
    const int64_t now = esp_timer_get_time();
    /* Turning off is immediate; failed turn-on requests retry without flooding
     * the PMU or stealing the sink's 2 ms service cadence. */
    if (status.requested && now < s_retry_at) {
        return;
    }
    Hardware hw{lilygo_device_driver::TDisplayP4Driver::GetInstance()};
    const bool ok = s_policy.apply(hw, status.requested);
    s_retry_at = ok ? 0 : now + 1000000;
    portENTER_CRITICAL(&s_mux);
    s_status.applied = s_policy.applied();
    s_status.known = s_policy.known();
    s_status.failed = !ok;
    portEXIT_CRITICAL(&s_mux);
}

void board_usb_power_reset()
{
    /* InitAxp517 restores boost off. Re-apply outstanding consumers instead
     * of trusting the rail state cached before a PMU reinitialization. */
    s_policy.invalidate();
    s_retry_at = 0;
    portENTER_CRITICAL(&s_mux);
    s_status.applied = 0;
    s_status.known = false;
    s_status.failed = false;
    portEXIT_CRITICAL(&s_mux);
}

bool board_usb_power_stop()
{
    portENTER_CRITICAL(&s_mux);
    s_stopping = true;
    s_status.requested = 0;
    portEXIT_CRITICAL(&s_mux);
    board_usb_power_poll();
    board_usb_power_status_t status;
    board_usb_power_status(&status);
    return status.known && !status.failed && status.applied == 0;
}
