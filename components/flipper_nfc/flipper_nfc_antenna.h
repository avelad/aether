#pragma once
#include <stdint.h>
typedef uint8_t (*flipper_antenna_read_t)(const void *, uint8_t);
typedef void (*flipper_antenna_write_t)(const void *, uint8_t, uint8_t);
typedef void (*flipper_antenna_reset_t)(const void *);
/* Preserve the board driver's antenna matching settings across SET_DEFAULT.
 * No search/tuning algorithm or increase in transmitter power is performed. */
void flipper_nfc_antenna_reset(
    const void *, flipper_antenna_read_t, flipper_antenna_write_t, flipper_antenna_reset_t, uint8_t);
