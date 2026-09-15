/* Furi SPI, shimmed to the ST25R3916's cpp_bus_driver bus. See
 * docs/FLIPPER-NFC-PORT.md and flipper_hal_spi.cpp.
 *
 * The vendored st25r3916 driver only reads handle->cs; everything else about a
 * Flipper bus handle is irrelevant to us. tx/rx buffer into a window opened by
 * the cs marker and flushed as one hardware-CS transaction. */
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#include "furi_hal_gpio.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const GpioPin* cs; /* the chip-select marker (see flipper_hal_spi.cpp) */
} FuriHalSpiBusHandle;

bool furi_hal_spi_bus_tx(
    const FuriHalSpiBusHandle* handle,
    const uint8_t* buffer,
    size_t size,
    uint32_t timeout_ms);

bool furi_hal_spi_bus_rx(
    const FuriHalSpiBusHandle* handle,
    uint8_t* buffer,
    size_t size,
    uint32_t timeout_ms);

void furi_hal_spi_acquire(const FuriHalSpiBusHandle* handle);
void furi_hal_spi_release(const FuriHalSpiBusHandle* handle);

/* The ST25R3916 bus handle the HAL passes to the driver. Defined by the shim. */
extern FuriHalSpiBusHandle furi_hal_spi_bus_handle_nfc;

#ifdef __cplusplus
}
#endif
