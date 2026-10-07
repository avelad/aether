/* The CC1101's register-level control, private to the component.
 * See flipper_subghz_chip.c. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "flipper_subghz.h"

#ifdef __cplusplus
extern "C" {
#endif

bool flipper_subghz_chip_begin(void);
void flipper_subghz_chip_end(void);
bool flipper_subghz_chip_is_connected(void);
uint8_t flipper_subghz_chip_version(void);

void flipper_subghz_chip_load_preset(flipper_subghz_preset_t preset);
uint32_t flipper_subghz_chip_set_frequency(uint32_t hz);

void flipper_subghz_chip_rx(void);
void flipper_subghz_chip_tx(void);
void flipper_subghz_chip_idle(void);
float flipper_subghz_chip_rssi(void);

bool flipper_subghz_chip_spectrum_begin(uint8_t chanbw);
bool flipper_subghz_chip_calibrate(uint32_t hz, uint8_t fscal[3]);
bool flipper_subghz_chip_hop(uint32_t hz, const uint8_t fscal[3]);

#ifdef __cplusplus
}
#endif
