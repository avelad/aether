/* <furi_hal.h>: umbrella shim. Upstream Flipper's furi_hal.h pulls in the whole
 * HAL; the ported NFC stack only needs a handful of pieces (the Ultralight
 * listener uses furi_hal_random for its 3DES challenge). Include just the shims
 * we provide. See docs/FLIPPER-NFC-PORT.md. */
#pragma once

#include "furi_hal_random.h"
#include "furi_hal_nfc.h"
#include "furi_hal_gpio.h"
#include "furi_hal_spi.h"
