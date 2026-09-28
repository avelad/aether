/*
 * The radio presets, in one table.
 *
 * ONE FILE ON PURPOSE. A preset is nine numbers that have to match another
 * project's numbers exactly, and a wrong coding rate does not fail — it just
 * never decodes, on both ends, silently. Keeping them in a single table means a
 * correction is one diff and a host test can assert the invariants a table
 * invites.
 *
 * WHY OUR OWN LIST RATHER THAN MESHTASTIC'S ENUM. Because **SFNarrow is not a
 * preset**. It is `use_preset = false` with hand-entered bandwidth, spreading
 * factor and coding rate, plus a frequency slot. A UI built around the enum
 * cannot express it, so every entry here carries its full parameter set and
 * SFNarrow is an ordinary row.
 *
 * EVERY NUMBER IS FROM THE FIRMWARE, at tag v2.7.26.54e0d8d:
 * `modemPresetToParams()` in src/mesh/MeshRadio.h for the parameters, and the
 * `RDEF(EU_868, ...)` line in src/mesh/RadioInterface.cpp for the region.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* EU_868, from RDEF(EU_868, 869.4f, 869.65f, 10, 0, 27, false, false, false).
 *
 * A 250 kHz span, which is narrower than people expect and is the reason two
 * stock presets are missing from the table below. The 27 dBm limit is real —
 * this sub-band permits it at a 10 % duty cycle — but no chip we ship reaches
 * it; see docs/PHASE6-MESHTASTIC.md §2. */
#define MESH_EU868_START_HZ    869400000u
#define MESH_EU868_END_HZ      869650000u
#define MESH_EU868_SPACING_HZ  0u
#define MESH_EU868_DUTY_PCT    10
#define MESH_EU868_POWER_DBM   27

typedef struct {
    const char *name;           /* shown, and hashed to a slot when slot == 0 */
    uint32_t    bandwidth_hz;
    uint8_t     spread_factor;  /* 7-12 */
    uint8_t     coding_rate;    /* 5-8, meaning 4/5 .. 4/8 */
    uint8_t     slot;           /* 1-based frequency slot; 0 = from the name */
    bool        community;      /* not a stock Meshtastic preset */
} mesh_preset_t;

extern const mesh_preset_t mesh_presets[];
extern const size_t        mesh_preset_count;

/* How many frequency slots EU868 has at this bandwidth.
 *
 *   floor((freqEnd - freqStart) / (spacing + bandwidth))
 *
 * Zero means the band is narrower than one channel, and the firmware's own
 * response to that is to refuse the setting and fall back to LongFast. That is
 * why the 500 kHz presets — ShortTurbo and LongTurbo — are not in the table:
 * EU868's span is 250 kHz, so they cannot be used here at all. */
uint32_t mesh_preset_slots(uint32_t bandwidth_hz);

/* The centre frequency of a slot, in Hz.
 *
 *   freqStart + bandwidth/2 + (slot - 1) * bandwidth
 *
 * `slot` is 1-based, as it is shown to a person and as the community configs
 * write it. Returns 0 if the slot does not exist at that bandwidth.
 *
 * This is what makes SFNarrow's frequency comprehensible rather than magic:
 * 62.5 kHz gives EU868 four slots, and slot 4 lands on 869.61875 MHz. */
uint32_t mesh_preset_freq_hz(uint32_t bandwidth_hz, uint8_t slot);

/* Look one up by name, or NULL. Case-sensitive: these names go on the air as
 * channel names and are hashed byte for byte. */
const mesh_preset_t *mesh_preset_by_name(const char *name);

/* djb2, byte for byte as the firmware's hash() in src/mesh/RadioInterface.cpp
 * (v2.7.26.54e0d8d): 5381, then hash * 33 + (unsigned char)c. */
uint32_t mesh_preset_name_hash(const char *name);

/* The 1-based slot a preset actually tunes to.
 *
 * ONE RULE, IN ONE PLACE, so Settings and the radio cannot disagree. It is
 * applyModemConfig()'s rule:
 *
 *   channel_num = (channel_num ? channel_num - 1 : hash(primaryName)) % numChannels
 *
 * A preset that pins a slot (SFNarrow: 4) uses it. Every other preset hashes
 * the PRIMARY CHANNEL'S EFFECTIVE NAME -- its stored name, or the preset's own
 * name when that is empty, exactly as Channels::getName() substitutes. Pass
 * the stored name; NULL or "" means "empty, use the preset's name".
 *
 * At 250 kHz EU868 has one slot and the answer is always 1. At 125 kHz
 * (LongMod, LongSlow) there are two, and a guess lands a stock node on the
 * other one half the time -- silence, not an error. Returns 0 when the
 * bandwidth does not fit the band at all. */
uint8_t mesh_preset_slot(const mesh_preset_t *p, const char *primary_name);

#ifdef __cplusplus
}
#endif
