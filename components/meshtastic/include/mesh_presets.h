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

/* The slot a preset actually tunes to.
 *
 * ONE RULE, IN ONE PLACE. Settings resolved `slot ? slot : 1` to draw the
 * frequency and svc_mesh was about to resolve it differently to tune the radio,
 * which is how a screen ends up showing one number while the antenna is on
 * another. A caught-in-review bug, and only caught because a negative control
 * asked what LongFast resolves to: `slot == 0` fed straight to
 * mesh_preset_freq_hz() returns 0 Hz, so every stock preset would have tuned
 * the radio to nothing.
 *
 * KNOWN GAP, recorded rather than papered over: the stock firmware derives the
 * slot for these from a hash of the CHANNEL NAME, and this returns 1. That is
 * correct for the community presets, which pin a slot explicitly -- SFNarrow is
 * slot 4 -- and it is a guess for the rest. Interoperating on LongFast needs
 * the real hash, and needs it pinned against a named firmware version, because
 * a wrong slot does not fail loudly: it just never hears anybody. */
uint8_t mesh_preset_slot(const mesh_preset_t *p);

#ifdef __cplusplus
}
#endif
