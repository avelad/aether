/* V2/AIR only. GNU ld wrapping keeps the vendor tree untouched and protects
 * every caller of the expander's read/modify/write operations, including the
 * driver callbacks that switch radio, display, card and amplifier signals. */
#include "board.h"
#include "lilygo_device_driver.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#if defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4_AIR)
using FrontLedDriver = lilygo_device_driver::TDisplayP4AirDriver;
#else
using FrontLedDriver = lilygo_device_driver::TDisplayP4Driver;
#endif

static SemaphoreHandle_t expander_mutex()
{
    /* First used during single-task board initialization, before LED/radio
     * workers start. Static storage cannot fail for lack of heap. */
    static StaticSemaphore_t storage;
    static const auto mutex = xSemaphoreCreateRecursiveMutexStatic(&storage);
    return mutex;
}

static void expander_lock()
{
    xSemaphoreTakeRecursive(expander_mutex(), portMAX_DELAY);
}
static void expander_unlock()
{
    xSemaphoreGiveRecursive(expander_mutex());
}
static bool s_quiesced;

extern "C" bool __real__ZN14cpp_bus_driver6Xl95x59GpioWriteENS0_3PinEh(
    cpp_bus_driver::Xl95x5 *, cpp_bus_driver::Xl95x5::Pin, uint8_t);
extern "C" bool __wrap__ZN14cpp_bus_driver6Xl95x59GpioWriteENS0_3PinEh(
    cpp_bus_driver::Xl95x5 *chip, cpp_bus_driver::Xl95x5::Pin pin, uint8_t value)
{
    expander_lock();
    const bool ok = __real__ZN14cpp_bus_driver6Xl95x59GpioWriteENS0_3PinEh(chip, pin, value);
    expander_unlock();
    return ok;
}

extern "C" bool __real__ZN14cpp_bus_driver6Xl95x511SetGpioModeENS0_3PinENS0_4ModeE(
    cpp_bus_driver::Xl95x5 *, cpp_bus_driver::Xl95x5::Pin, cpp_bus_driver::Xl95x5::Mode);
extern "C" bool __wrap__ZN14cpp_bus_driver6Xl95x511SetGpioModeENS0_3PinENS0_4ModeE(
    cpp_bus_driver::Xl95x5 *chip, cpp_bus_driver::Xl95x5::Pin pin, cpp_bus_driver::Xl95x5::Mode mode)
{
    expander_lock();
    const bool ok = __real__ZN14cpp_bus_driver6Xl95x511SetGpioModeENS0_3PinENS0_4ModeE(chip, pin, mode);
    expander_unlock();
    return ok;
}

extern "C" bool board_front_led_available(void)
{
    expander_lock();
    const bool available = !s_quiesced && FrontLedDriver::GetInstance().IsXl9535Ready();
    expander_unlock();
    return available;
}

extern "C" bool board_front_led_set(bool on)
{
    expander_lock();
    auto &driver = FrontLedDriver::GetInstance();
    const bool ok = !s_quiesced && driver.IsXl9535Ready() && driver.SetLedEnabled(on);
    expander_unlock();
    return ok;
}

extern "C" void board_front_led_quiesce(void)
{
    expander_lock();
    s_quiesced = true;
    auto &driver = FrontLedDriver::GetInstance();
    if (driver.IsXl9535Ready()) {
        driver.SetLedEnabled(false);
    }
    expander_unlock();
}
