#include "mesh_presets.h"

#include <string.h>

/* Modem names, enum ids and PHY values mirror Meshtastic's MeshRadio.h. */
const mesh_preset_t mesh_presets[] = {
    /* name             sub-GHz  2.4 GHz   SF  CR  slot community enum */
    {"LongFast", 250000, 812500, 11, 5, 0, false, 0},
    {"LongSlow", 125000, 406250, 12, 8, 0, false, 1},
    {"MediumSlow", 250000, 812500, 10, 5, 0, false, 3},
    {"MediumFast", 250000, 812500, 9, 5, 0, false, 4},
    {"ShortSlow", 250000, 812500, 8, 5, 0, false, 5},
    {"ShortFast", 250000, 812500, 7, 5, 0, false, 6},
    {"LongMod", 125000, 406250, 11, 8, 0, false, 7},
    {"ShortTurbo", 500000, 1625000, 7, 5, 0, false, 8},
    {"LongTurbo", 500000, 1625000, 11, 8, 0, false, 9},
    {"LiteFast", 125000, 0, 9, 5, 0, false, 10},
    {"LiteSlow", 125000, 0, 10, 5, 0, false, 11},
    {"NarrowFast", 62500, 0, 7, 6, 0, false, 12},
    {"NarrowSlow", 62500, 0, 8, 6, 0, false, 13},
    {"MediumTurbo", 500000, 1625000, 9, 5, 0, false, 16},
};
const size_t mesh_preset_count = sizeof mesh_presets / sizeof *mesh_presets;

/* Frequencies, spacing, padding, default slots and per-region modem lists are
 * copied from Meshtastic's operational regions table. EU_874 and EU_917 are
 * protocol codes only; neither has an operational entry in that table. */
const mesh_region_t mesh_regions[] = {
    {MESH_REGION_EU_433, "EU_433", 433000000u, 434000000u, 0, 0, 100, 10, MESH_POWER_ERP, false, false, 0,
        "LongFast"},
    {MESH_REGION_EU_868, "EU_868", 869400000u, 869650000u, 0, 0, 100, 27, MESH_POWER_ERP, false, false, 0,
        "LongFast"},
    {MESH_REGION_EU_866, "EU_866", 865600000u, 867600000u, 400000u, 37500u, 25, 27, MESH_POWER_ERP, false,
        true, 0, "LiteFast"},
    {MESH_REGION_EU_N_868, "EU_N_868", 869400000u, 869650000u, 0, 10400u, 100, 27, MESH_POWER_ERP, false,
        false, 1, "NarrowSlow"},
    {MESH_REGION_LORA_24, "LORA_24", 2400000000u, 2483500000u, 0, 0, 1000, 10, MESH_POWER_EIRP, true, false,
        0, "LongFast"},
};
const size_t mesh_region_count = sizeof mesh_regions / sizeof *mesh_regions;

const mesh_community_profile_t mesh_community_profiles[] = {
    {"SFNarrow", MESH_REGION_EU_868, "LongFast", false, 62500, 7, 5, 4, 0, "SFNarrow", 0x01, 0},
    {"Medium24", MESH_REGION_LORA_24, "MediumSlow", true, 0, 0, 0, 0, 2482000000u, "Medium24", 0x01, 3},
};
const size_t mesh_community_profile_count = sizeof mesh_community_profiles / sizeof *mesh_community_profiles;

static uint32_t round_ratio(uint64_t numerator, uint32_t denominator)
{
    if (!denominator) {
        return 0;
    }
    return (uint32_t)((numerator + denominator / 2u) / denominator);
}

const mesh_region_t *mesh_region_by_code(uint8_t code)
{
    for (size_t i = 0; i < mesh_region_count; i++) {
        if ((uint8_t)mesh_regions[i].code == code) {
            return &mesh_regions[i];
        }
    }
    return NULL;
}

const mesh_region_t *mesh_region_by_name(const char *name)
{
    if (!name) {
        return NULL;
    }
    for (size_t i = 0; i < mesh_region_count; i++) {
        if (strcmp(mesh_regions[i].name, name) == 0) {
            return &mesh_regions[i];
        }
    }
    return NULL;
}

const mesh_preset_t *mesh_preset_by_name(const char *name)
{
    if (!name) {
        return NULL;
    }
    for (size_t i = 0; i < mesh_preset_count; i++) {
        if (strcmp(mesh_presets[i].name, name) == 0) {
            return &mesh_presets[i];
        }
    }
    return NULL;
}

const mesh_community_profile_t *mesh_community_profile_by_name(const char *name)
{
    if (!name || !name[0]) {
        return NULL;
    }
    for (size_t i = 0; i < mesh_community_profile_count; i++) {
        if (strcmp(mesh_community_profiles[i].name, name) == 0) {
            return &mesh_community_profiles[i];
        }
    }
    return NULL;
}

const mesh_preset_t *mesh_region_default_preset(uint8_t region)
{
    const mesh_region_t *r = mesh_region_by_code(region);
    return r ? mesh_preset_by_name(r->default_preset) : NULL;
}

uint32_t mesh_preset_bandwidth_for_region(const mesh_preset_t *preset, uint8_t region)
{
    if (!preset) {
        return 0;
    }
    const mesh_region_t *r = mesh_region_by_code(region);
    if (!r) {
        return 0;
    }
    return r->wide_lora ? preset->wide_bandwidth_hz : preset->bandwidth_hz;
}

bool mesh_region_preset_allowed(uint8_t region, const mesh_preset_t *preset)
{
    if (!preset || preset->community) {
        return false;
    }
    const uint8_t id = region ? region : MESH_REGION_EU_868;
    const mesh_region_t *r = mesh_region_by_code(id);
    if (!r || !mesh_preset_bandwidth_for_region(preset, id)) {
        return false;
    }
    switch (r->code) {
    case MESH_REGION_EU_868:
        if (preset->modem_enum == 8 || preset->modem_enum == 9 || preset->modem_enum == 10 ||
            preset->modem_enum == 11 || preset->modem_enum == 12 || preset->modem_enum == 13 ||
            preset->modem_enum == 16) {
            return false;
        }
        break;
    case MESH_REGION_EU_866:
        if (preset->modem_enum != 10 && preset->modem_enum != 11) {
            return false;
        }
        break;
    case MESH_REGION_EU_N_868:
        if (preset->modem_enum != 12 && preset->modem_enum != 13) {
            return false;
        }
        break;
    case MESH_REGION_EU_433:
    case MESH_REGION_LORA_24:
        if (preset->modem_enum == 10 || preset->modem_enum == 11 || preset->modem_enum == 12 ||
            preset->modem_enum == 13) {
            return false;
        }
        break;
    default:
        return false;
    }
    const uint32_t bw = mesh_preset_bandwidth_for_region(preset, id);
    const uint32_t width = r->spacing_hz + 2u * r->padding_hz + bw;
    return (r->end_hz - r->start_hz) >= width;
}

uint32_t mesh_region_slot_count(uint8_t region, uint32_t bandwidth_hz)
{
    const mesh_region_t *r = mesh_region_by_code(region ? region : MESH_REGION_EU_868);
    if (!r || !bandwidth_hz) {
        return 0;
    }
    const uint32_t step = r->spacing_hz + 2u * r->padding_hz + bandwidth_hz;
    return round_ratio((uint64_t)(r->end_hz - r->start_hz) + r->spacing_hz, step);
}

uint32_t mesh_region_freq_hz(uint8_t region, uint32_t bandwidth_hz, uint8_t slot)
{
    const mesh_region_t *r = mesh_region_by_code(region ? region : MESH_REGION_EU_868);
    const uint32_t count = mesh_region_slot_count(region, bandwidth_hz);
    if (!r || !slot || slot > count) {
        return 0;
    }
    const uint64_t step = (uint64_t)r->spacing_hz + 2ull * r->padding_hz + bandwidth_hz;
    return r->start_hz + bandwidth_hz / 2u + r->padding_hz + (uint32_t)(slot - 1u) * (uint32_t)step;
}

bool mesh_region_channel_fits(uint8_t region, uint32_t bandwidth_hz, uint32_t frequency_hz)
{
    const mesh_region_t *r = mesh_region_by_code(region ? region : MESH_REGION_EU_868);
    if (!r || !bandwidth_hz || !frequency_hz) {
        return false;
    }
    const uint64_t low = (uint64_t)frequency_hz - bandwidth_hz / 2u;
    const uint64_t high = (uint64_t)frequency_hz + (bandwidth_hz - bandwidth_hz / 2u);
    uint32_t legal_start = r->start_hz;
    if (r->code == MESH_REGION_EU_433) {
        legal_start = 433050000u;
    }
    return low >= legal_start && high <= r->end_hz;
}

uint32_t mesh_region_duty_limit_ms(uint8_t region)
{
    const mesh_region_t *r = mesh_region_by_code(region ? region : MESH_REGION_EU_868);
    return r ? (3600000u * r->duty_cycle_permille) / 1000u : 0;
}

uint32_t mesh_preset_name_hash(const char *name)
{
    uint32_t h = 5381;
    if (name) {
        for (const unsigned char *s = (const unsigned char *)name; *s; s++) {
            h = ((h << 5) + h) + *s;
        }
    }
    return h;
}

uint8_t mesh_preset_slot(const mesh_preset_t *preset, const char *primary_name)
{
    if (!preset) {
        return 0;
    }
    const uint32_t count = mesh_region_slot_count(MESH_REGION_EU_868, preset->bandwidth_hz);
    if (!count) {
        return 0;
    }
    if (preset->slot) {
        return preset->slot;
    }
    const char *name = primary_name && primary_name[0] ? primary_name : preset->name;
    return (uint8_t)(mesh_preset_name_hash(name) % count + 1u);
}

uint32_t mesh_preset_slots(uint32_t bandwidth_hz)
{
    return mesh_region_slot_count(MESH_REGION_EU_868, bandwidth_hz);
}

uint32_t mesh_preset_freq_hz(uint32_t bandwidth_hz, uint8_t slot)
{
    return mesh_region_freq_hz(MESH_REGION_EU_868, bandwidth_hz, slot);
}
