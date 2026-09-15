/* Furi core, shimmed to ESP-IDF/FreeRTOS. See docs/FLIPPER-NFC-PORT.md.
 *
 * LAYER 1 covers only what the st25r3916 driver needs: the check/assert/crash
 * family. The concurrency, string and record pieces the lib/nfc framework wants
 * are added as later layers pull them in. Kept deliberately small so the seam
 * stays legible. */
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>

#include "furi_hal_gpio.h"
#include "furi_hal_spi.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Aborts with a message, logged over the ESP console, like Furi's own crash. */
void furi_crash_impl(const char* message);

#ifdef __cplusplus
}
#endif

/* Flipper's furi_check/assert take an optional trailing message; swallow it. */
#define furi_check(cond, ...)                          \
    do {                                               \
        if(!(cond)) furi_crash_impl("furi_check: " #cond); \
    } while(0)

#define furi_assert(cond, ...)                          \
    do {                                                \
        if(!(cond)) furi_crash_impl("furi_assert: " #cond); \
    } while(0)

#define furi_crash(...) furi_crash_impl("furi_crash")
