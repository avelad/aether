/* Furi SPI, shimmed to the cpp_bus_driver buses. Two chips ride this header --
 * the ST25R3916 (components/flipper_nfc/flipper_hal_spi.cpp) and the CC1101
 * (components/flipper_subghz/flipper_subghz_spi.cpp) -- and each owns its own
 * handle and its own implementation of the calls its driver makes.
 *
 * NFC uses tx/rx, which buffer into a window opened by the cs marker and flush
 * as one hardware-CS transaction. Sub-GHz uses trx, because every CC1101 access
 * is a single full-duplex burst of 1-9 bytes and needs no window at all.
 * See docs/FLIPPER-NFC-PORT.md and docs/SUBGHZ-PORT.md. */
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
    const GpioPin* miso; /* CC1101 polls it for CHIP_RDYn; a sentinel reads ready */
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

/* Full duplex, one hardware-CS transaction. Flipper's CC1101 driver uses only
 * this form. */
bool furi_hal_spi_bus_trx(
    const FuriHalSpiBusHandle* handle,
    uint8_t* tx_buffer,
    uint8_t* rx_buffer,
    size_t size,
    uint32_t timeout_ms);

void furi_hal_spi_acquire(const FuriHalSpiBusHandle* handle);
void furi_hal_spi_release(const FuriHalSpiBusHandle* handle);

/* The bus handles each port's HAL passes to its driver, defined by that port. */
extern FuriHalSpiBusHandle furi_hal_spi_bus_handle_nfc;
extern FuriHalSpiBusHandle furi_hal_spi_bus_handle_subghz;

#ifdef __cplusplus
}
#endif
