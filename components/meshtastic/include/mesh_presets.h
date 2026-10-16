/* Canonical Meshtastic radio regions, modem presets, and community profiles. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Canonical meshtastic_Config_LoRaConfig_RegionCode values. */
typedef enum {
    MESH_REGION_UNSET = 0,
    MESH_REGION_EU_433 = 2,
    MESH_REGION_EU_868 = 3,
    MESH_REGION_LORA_24 = 13,
    MESH_REGION_EU_866 = 29,
    MESH_REGION_EU_N_868 = 32,
} mesh_region_code_t;

/* Regulatory power limits use the unit named by power_unit. Board PA limits
 * are conducted power; keep those separate from ERP/EIRP. */
typedef enum {
    MESH_POWER_EIRP = 0,
    MESH_POWER_ERP = 1,
} mesh_power_unit_t;

typedef struct {
    mesh_region_code_t code;
    const char *name;
    uint32_t start_hz;
    uint32_t end_hz;
    uint32_t spacing_hz;
    uint32_t padding_hz;
    uint16_t duty_cycle_permille;
    int8_t power_limit_dbm;
    mesh_power_unit_t power_unit;
    bool wide_lora;
    bool tx_requires_mitigation;
    uint8_t default_slot; /* 1-based; zero means channel-name hash */
    const char *default_preset;
} mesh_region_t;

typedef struct {
    const char *name;           /* canonical Meshtastic modem name, or community name */
    uint32_t bandwidth_hz;      /* sub-GHz bandwidth */
    uint32_t wide_bandwidth_hz; /* LORA_24 bandwidth; zero when unavailable */
    uint8_t spread_factor;
    uint8_t coding_rate;
    uint8_t slot;               /* pinned community slot, zero means hash */
    bool community;
    int8_t modem_enum;          /* -1 for community profiles */
} mesh_preset_t;

typedef struct {
    const char *name;
    mesh_region_code_t region;
    const char *modem_preset;
    bool use_preset;
    uint32_t bandwidth_hz;
    uint8_t spread_factor;
    uint8_t coding_rate;
    uint8_t slot;
    uint32_t override_freq_hz;
    const char *primary_channel;
    uint8_t primary_psk;
    uint8_t hop_limit;
} mesh_community_profile_t;

extern const mesh_preset_t mesh_presets[];
extern const size_t mesh_preset_count;
extern const mesh_region_t mesh_regions[];
extern const size_t mesh_region_count;
extern const mesh_community_profile_t mesh_community_profiles[];
extern const size_t mesh_community_profile_count;

const mesh_region_t *mesh_region_by_code(uint8_t code);
const mesh_region_t *mesh_region_by_name(const char *name);
bool mesh_region_preset_allowed(uint8_t region, const mesh_preset_t *preset);
const mesh_preset_t *mesh_region_default_preset(uint8_t region);
const mesh_community_profile_t *mesh_community_profile_by_name(const char *name);
uint32_t mesh_region_slot_count(uint8_t region, uint32_t bandwidth_hz);
uint32_t mesh_region_freq_hz(uint8_t region, uint32_t bandwidth_hz, uint8_t slot);
bool mesh_region_channel_fits(uint8_t region, uint32_t bandwidth_hz, uint32_t frequency_hz);
uint32_t mesh_region_duty_limit_ms(uint8_t region);

/* Compatibility helpers retained for existing call sites. */
#define MESH_EU868_START_HZ    869400000u
#define MESH_EU868_END_HZ      869650000u
#define MESH_EU868_SPACING_HZ  0u
#define MESH_EU868_DUTY_PCT    10
#define MESH_EU868_POWER_DBM   27
uint32_t mesh_preset_slots(uint32_t bandwidth_hz);
uint32_t mesh_preset_freq_hz(uint32_t bandwidth_hz, uint8_t slot);
const mesh_preset_t *mesh_preset_by_name(const char *name);
uint32_t mesh_preset_name_hash(const char *name);
uint8_t mesh_preset_slot(const mesh_preset_t *preset, const char *primary_name);
uint32_t mesh_preset_bandwidth_for_region(const mesh_preset_t *preset, uint8_t region);

#ifdef __cplusplus
}
#endif
