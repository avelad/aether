#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Validate the fitted module and initialize it when necessary. Region ids are
 * Meshtastic's canonical LoRaConfig RegionCode values. */
bool board_lora_prepare_region(uint8_t region_code);
bool board_lora_supports_region(uint8_t region_code);
bool board_lora_supports_frequency(uint32_t freq_hz, uint32_t bandwidth_hz);
bool board_lora_supports_bandwidth(uint32_t freq_hz, uint32_t bandwidth_hz);
int8_t board_lora_max_power_dbm_for_frequency(uint32_t freq_hz);

#ifdef __cplusplus
}
#endif
