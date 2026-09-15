/* Furi GPIO, shimmed to ESP-IDF. See docs/FLIPPER-NFC-PORT.md.
 *
 * Flipper's st25r3916 driver toggles the chip-select by hand around a burst of
 * SPI ops: furi_hal_gpio_write(handle->cs, false) ... furi_hal_gpio_write(cs,
 * true). Our SPI bus (cpp_bus_driver) drives CS in hardware, one assertion per
 * transfer, so the shim treats the cs "pin" as a marker that opens and closes a
 * buffered window (see flipper_hal_spi.cpp) rather than a real line. Any other
 * pin maps to a real ESP-IDF GPIO. */
#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Opaque pin token. A real pin carries its GPIO number; the ST25R3916 cs is a
 * distinguished sentinel the SPI shim recognises. */
typedef struct {
    int pin; /* ESP-IDF gpio number, or a negative sentinel */
} GpioPin;

void furi_hal_gpio_write(const GpioPin* gpio, bool level);
bool furi_hal_gpio_read(const GpioPin* gpio);

#ifdef __cplusplus
}
#endif
