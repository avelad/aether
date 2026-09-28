#include "mesh_presets.h"

#include <string.h>

/* ==========================================================================
 * THE TABLE. Edit here and nowhere else.
 *
 * Parameters transcribed from modemPresetToParams() in src/mesh/MeshRadio.h at
 * meshtastic/firmware v2.7.26.54e0d8d — the non-wideLora column, since wideLora
 * is the 2.4 GHz SX1280 and neither of our boards carries one.
 *
 * TWO STOCK PRESETS ARE DELIBERATELY ABSENT. ShortTurbo and LongTurbo are
 * 500 kHz, and EU868's whole span is 250 kHz. The firmware checks exactly this
 * — `if ((freqEnd - freqStart) < bw / 1000)` in applyModemConfig() — and
 * responds by refusing the setting and falling back to LongFast. Offering them
 * would be offering a choice that silently becomes a different choice.
 * ========================================================================== */
const mesh_preset_t mesh_presets[] = {
    /* name              bw Hz     sf  cr  slot  community */
    {"ShortFast",        250000,    7,  5,  0,   false},
    {"ShortSlow",        250000,    8,  5,  0,   false},
    {"MediumFast",       250000,    9,  5,  0,   false},
    {"MediumSlow",       250000,   10,  5,  0,   false},
    {"LongFast",         250000,   11,  5,  0,   false},  /* Meshtastic's default */
    {"LongMod",          125000,   11,  8,  0,   false},  /* the firmware's own name */
    /* LONG_SLOW = 1 is marked [deprecated = true] in config.proto, but
     * modemPresetToParams() still carries its case, so a node configured with it
     * still interoperates. Kept for that reason and no other — do not offer it
     * as a suggestion. */
    {"LongSlow",         125000,   12,  8,  0,   false},

    /* The Spanish community configuration. Not a Meshtastic preset — it is
     * use_preset=false with these parameters and an explicit slot, which is
     * exactly why this table carries full parameters instead of an enum.
     *
     * Slot 4 at 62.5 kHz is 869.61875 MHz, which is the 869.618 quoted in the
     * community document. The frequency is not arbitrary: it is where the
     * fourth 62.5 kHz channel of EU868 falls. */
    {"SFNarrow",          62500,    7,  5,  4,   true},
};

const size_t mesh_preset_count = sizeof mesh_presets / sizeof *mesh_presets;

uint32_t mesh_preset_slots(uint32_t bandwidth_hz)
{
    if (bandwidth_hz == 0) return 0;
    const uint32_t step = MESH_EU868_SPACING_HZ + bandwidth_hz;
    const uint32_t span = MESH_EU868_END_HZ - MESH_EU868_START_HZ;
    return span / step;                 /* integer division is the floor() */
}

uint32_t mesh_preset_freq_hz(uint32_t bandwidth_hz, uint8_t slot)
{
    const uint32_t n = mesh_preset_slots(bandwidth_hz);
    if (slot == 0 || slot > n) return 0;
    /* The firmware's formula, in Hz rather than MHz floats:
     *   freqStart + bw/2 + (slot - 1) * bw
     * Integer arithmetic throughout, because 62500/2 is exact and a float MHz
     * value would land on 869.618750001 and print wrong. */
    return MESH_EU868_START_HZ + bandwidth_hz / 2 + (uint32_t)(slot - 1) * bandwidth_hz;
}

uint32_t mesh_preset_name_hash(const char *name)
{
    uint32_t h = 5381;
    if (name == NULL) return h;
    for (const unsigned char *s = (const unsigned char *)name; *s; s++)
        h = ((h << 5) + h) + *s;
    return h;
}

uint8_t mesh_preset_slot(const mesh_preset_t *p, const char *primary_name)
{
    if (p == NULL) return 0;
    const uint32_t n = mesh_preset_slots(p->bandwidth_hz);
    if (n == 0) return 0;
    if (p->slot) return p->slot;
    const char *name = (primary_name && primary_name[0]) ? primary_name : p->name;
    return (uint8_t)(mesh_preset_name_hash(name) % n + 1u);
}

const mesh_preset_t *mesh_preset_by_name(const char *name)
{
    if (name == NULL) return NULL;
    for (size_t i = 0; i < mesh_preset_count; i++) {
        if (strcmp(mesh_presets[i].name, name) == 0) return &mesh_presets[i];
    }
    return NULL;
}
