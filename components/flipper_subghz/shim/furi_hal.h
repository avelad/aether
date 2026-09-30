/* <furi_hal.h> for the sub-GHz port. Upstream's umbrella header pulls in the
 * whole Flipper HAL; lib/subghz reaches it only through types.h, and wants
 * nothing from it but the GPIO/SPI types. This shadows flipper_nfc's copy of
 * the same header (our shim/ comes first on the include path) so a sub-GHz
 * translation unit does not drag the NFC HAL in behind it.
 * See docs/apps/SUBGHZ.md. */
#pragma once

#include "furi_hal_gpio.h"
#include "furi_hal_spi.h"
#include "furi_hal_cortex.h"
