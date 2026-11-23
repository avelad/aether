/* The chip-agnostic half of Flipper's HAL: GPIO, and the SPI bus ceremony.
 * Shared by both ports.
 *
 * A GpioPin here is either a real ESP-IDF pin number or a NEGATIVE sentinel.
 * The sentinels exist because Flipper's chip drivers drive chip-select by hand
 * around a burst of SPI ops, while our bus (cpp_bus_driver) drives CS in
 * hardware, once per transfer. A port that needs to turn those bare CS writes
 * into transactions registers a marker handler and gets told about every write
 * to a sentinel pin; flipper_nfc does exactly that for the ST25R3916, where the
 * window between CS-low and CS-high accumulates into one transfer. The sub-GHz
 * port needs no handler: every CC1101 access is already a single trx.
 *
 * Reading a sentinel answers false. For the CC1101 that is the right answer and
 * not a fallback: Flipper's driver polls MISO for CHIP_RDYn while CS is low,
 * which a hardware-CS bus cannot expose, and false means "ready". The chip is
 * ready within ~150 us of a wake, which board_subghz waits out before its first
 * access. See docs/apps/SUBGHZ.md and docs/apps/NFC.md. */
#include "furi.h"

#include "driver/gpio.h"

/* Upstream acquires a bus before a burst and releases it after, which on the
 * STM32 configures the peripheral and drops CS. Our buses are configured once,
 * by the LILYGO driver, and drive CS per transfer -- so both are no-ops, and
 * they live here rather than in either chip's bridge because neither chip owns
 * the idea. */
void furi_hal_spi_acquire(const FuriHalSpiBusHandle *handle)
{
    (void)handle;
}

void furi_hal_spi_release(const FuriHalSpiBusHandle *handle)
{
    (void)handle;
}

static FuriHalGpioMarkerHandler s_marker;

void furi_hal_gpio_set_marker_handler(FuriHalGpioMarkerHandler handler)
{
    s_marker = handler;
}

void furi_hal_gpio_write(const GpioPin *gpio, bool level)
{
    if (!gpio) {
        return;
    }
    if (gpio->pin < 0) {
        if (s_marker) {
            s_marker(gpio, level);
        }
        return;
    }
    gpio_set_level((gpio_num_t)gpio->pin, level ? 1 : 0);
}

bool furi_hal_gpio_read(const GpioPin *gpio)
{
    if (!gpio || gpio->pin < 0) {
        return false;
    }
    return gpio_get_level((gpio_num_t)gpio->pin) != 0;
}
