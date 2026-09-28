/*
 * The preset table.
 *
 * A table invites two kinds of mistake: a number transcribed wrong, and a
 * number that is internally consistent but impossible on the air. The first is
 * caught by spot-checking against the firmware; the second by asserting the
 * invariants over the whole table, which is the part that keeps working when
 * somebody adds a row.
 */
#include <stdio.h>
#include <string.h>

#include "mesh_presets.h"

static int fails;

#define CHECK(cond, ...)                                                      \
    do {                                                                      \
        if (!(cond)) {                                                        \
            printf("  FAIL %s:%d: ", __FILE__, __LINE__);                     \
            printf(__VA_ARGS__);                                              \
            printf("\n");                                                     \
            fails++;                                                          \
        }                                                                     \
    } while (0)

/* Spot checks straight out of modemPresetToParams(), v2.7.26.54e0d8d. If any of
 * these is wrong the radio configures cleanly and decodes nothing. */
static void test_against_firmware(void)
{
    printf("presets: parameters match the firmware\n");

    const struct { const char *name; uint32_t bw; uint8_t sf, cr; } want[] = {
        {"ShortFast",    250000,  7, 5},
        {"ShortSlow",    250000,  8, 5},
        {"MediumFast",   250000,  9, 5},
        {"MediumSlow",   250000, 10, 5},
        {"LongFast",     250000, 11, 5},
        {"LongMod",      125000, 11, 8},   /* NOT "LongModerate" — see below */
        {"LongSlow",     125000, 12, 8},
        {"SFNarrow",      62500,  7, 5},
    };

    for (size_t i = 0; i < sizeof want / sizeof *want; i++) {
        const mesh_preset_t *p = mesh_preset_by_name(want[i].name);
        CHECK(p != NULL, "%s is missing from the table", want[i].name);
        if (!p) continue;
        CHECK(p->bandwidth_hz == want[i].bw, "%s bandwidth %u, expected %u",
              p->name, p->bandwidth_hz, want[i].bw);
        CHECK(p->spread_factor == want[i].sf, "%s SF%u, expected SF%u",
              p->name, p->spread_factor, want[i].sf);
        CHECK(p->coding_rate == want[i].cr, "%s CR 4/%u, expected 4/%u",
              p->name, p->coding_rate, want[i].cr);
    }
    CHECK(mesh_preset_count == 8, "the table has %zu rows, expected 8",
          mesh_preset_count);

    /* The names are not ours to choose. DisplayFormatters::getModemPresetDisplayName()
     * calls LONG_MODERATE "LongMod", and that exact string is what an empty
     * channel name resolves to — which feeds both the frequency slot and the
     * channel hash. "LongModerate" would be a different channel. */
    CHECK(mesh_preset_by_name("LongModerate") == NULL,
          "the firmware calls it LongMod; LongModerate would hash differently");
}

/* The two that must NOT be there, and the reason is not taste. */
static void test_500khz_presets_absent(void)
{
    printf("presets: the 500 kHz presets are absent, because EU868 is 250 kHz wide\n");

    CHECK(mesh_preset_by_name("ShortTurbo") == NULL,
          "ShortTurbo is 500 kHz and cannot work in EU868");
    CHECK(mesh_preset_by_name("LongTurbo") == NULL,
          "LongTurbo is 500 kHz and cannot work in EU868");

    /* The reason, asserted rather than asserted-in-a-comment: at 500 kHz the
     * band holds no channels at all, which is what makes the firmware fall
     * back to LongFast. */
    CHECK(mesh_preset_slots(500000) == 0,
          "500 kHz should yield no slots in a 250 kHz band, got %u",
          mesh_preset_slots(500000));
}

/* Slot counts and frequencies, computed from the firmware's own formulas. */
static void test_slots_and_frequencies(void)
{
    printf("presets: slot counts and centre frequencies\n");

    CHECK(mesh_preset_slots(250000) == 1, "250 kHz should give 1 slot, got %u",
          mesh_preset_slots(250000));
    CHECK(mesh_preset_slots(125000) == 2, "125 kHz should give 2 slots, got %u",
          mesh_preset_slots(125000));
    CHECK(mesh_preset_slots(62500) == 4, "62.5 kHz should give 4 slots, got %u",
          mesh_preset_slots(62500));

    /* SFNarrow: the number the community document quotes as 869.618 MHz.
     * freqStart + bw/2 + 3*bw = 869400000 + 31250 + 187500 = 869618750 */
    CHECK(mesh_preset_freq_hz(62500, 4) == 869618750u,
          "SFNarrow slot 4 is %u Hz, expected 869618750",
          mesh_preset_freq_hz(62500, 4));

    /* The other three 62.5 kHz slots, spaced exactly one bandwidth apart. */
    CHECK(mesh_preset_freq_hz(62500, 1) == 869431250u, "slot 1");
    CHECK(mesh_preset_freq_hz(62500, 2) == 869493750u, "slot 2");
    CHECK(mesh_preset_freq_hz(62500, 3) == 869556250u, "slot 3");

    /* LongFast's single slot sits in the middle of the band. */
    CHECK(mesh_preset_freq_hz(250000, 1) == 869525000u,
          "250 kHz slot 1 is %u Hz, expected 869525000",
          mesh_preset_freq_hz(250000, 1));

    /* Out of range, both ends. Slot 0 does not exist — these are 1-based
     * because that is how a person and a community config write them. */
    CHECK(mesh_preset_freq_hz(62500, 0) == 0, "slot 0 should not exist");
    CHECK(mesh_preset_freq_hz(62500, 5) == 0, "62.5 kHz has only 4 slots");
    CHECK(mesh_preset_freq_hz(250000, 2) == 0, "250 kHz has only 1 slot");
}

/* The invariants, over the whole table, so a future row cannot be illegal. */
static void test_table_invariants(void)
{
    printf("presets: every row is legal and unique\n");

    for (size_t i = 0; i < mesh_preset_count; i++) {
        const mesh_preset_t *p = &mesh_presets[i];

        CHECK(p->name != NULL && p->name[0] != '\0', "row %zu has no name", i);
        /* Channel names are capped at 12 bytes including the terminator, and a
         * preset's name becomes one. */
        CHECK(strlen(p->name) < 12, "%s is too long for a channel name", p->name);

        CHECK(p->spread_factor >= 7 && p->spread_factor <= 12,
              "%s: SF%u is outside 7-12", p->name, p->spread_factor);
        CHECK(p->coding_rate >= 5 && p->coding_rate <= 8,
              "%s: CR 4/%u is outside 4/5-4/8", p->name, p->coding_rate);

        /* Every bandwidth must fit the band at least once, or the firmware
         * rejects it and silently uses LongFast instead. */
        const uint32_t slots = mesh_preset_slots(p->bandwidth_hz);
        CHECK(slots > 0, "%s: %u Hz does not fit in EU868 at all",
              p->name, p->bandwidth_hz);

        /* A fixed slot must exist at that bandwidth. */
        if (p->slot != 0) {
            CHECK(p->slot <= slots, "%s: slot %u but only %u exist at %u Hz",
                  p->name, p->slot, slots, p->bandwidth_hz);
            const uint32_t f = mesh_preset_freq_hz(p->bandwidth_hz, p->slot);
            CHECK(f != 0, "%s: slot %u has no frequency", p->name, p->slot);
            /* And the whole channel, not just its centre, must sit inside the
             * band — a centre frequency near the edge puts half the signal
             * outside it. */
            CHECK(f - p->bandwidth_hz / 2 >= MESH_EU868_START_HZ,
                  "%s: the channel runs below the band", p->name);
            CHECK(f + p->bandwidth_hz / 2 <= MESH_EU868_END_HZ,
                  "%s: the channel runs above the band", p->name);
        }

        for (size_t j = i + 1; j < mesh_preset_count; j++) {
            CHECK(strcmp(p->name, mesh_presets[j].name) != 0,
                  "duplicate name %s at rows %zu and %zu", p->name, i, j);
        }
    }

    CHECK(mesh_preset_by_name("LongFast") != NULL,
          "LongFast must exist — it is what the firmware falls back to");
    CHECK(mesh_preset_by_name("longfast") == NULL,
          "lookup must be case-sensitive; names are hashed byte for byte");
    CHECK(mesh_preset_by_name(NULL) == NULL, "NULL name");
}

/* The frequency slot of a preset that does not pin one: djb2 of the primary
 * channel's effective name, modulo the slots, as applyModemConfig() does. */
static void test_slot_from_name(void)
{
    printf("presets: the slot comes from the primary channel's name\n");

    /* A foreign vector, not our own arithmetic: LongFast's default in the US
     * (902-928 MHz, 104 slots of 250 kHz) is slot 20, 906.875 MHz -- the
     * number every Meshtastic user in the US sees. */
    CHECK(mesh_preset_name_hash("LongFast") % 104 == 19,
          "LongFast should land on US slot 20, got %u",
          (unsigned)(mesh_preset_name_hash("LongFast") % 104 + 1));

    /* Bytes are unsigned, as upstream casts them. Signed chars would change
     * every name with an accent or an emoji. 5381*33+0xC3, *33+0xB1. */
    CHECK(mesh_preset_name_hash("\xc3\xb1") == 5866521u,
          "hash must treat bytes as unsigned");

    const mesh_preset_t *fast = mesh_preset_by_name("LongFast");
    const mesh_preset_t *mod  = mesh_preset_by_name("LongMod");
    const mesh_preset_t *slow = mesh_preset_by_name("LongSlow");
    const mesh_preset_t *sfn  = mesh_preset_by_name("SFNarrow");
    CHECK(fast && mod && slow && sfn, "presets missing");

    /* 250 kHz: one slot in EU868, whatever the name. */
    CHECK(mesh_preset_slot(fast, NULL) == 1, "LongFast must be slot 1");
    CHECK(mesh_preset_slot(fast, "Granada") == 1, "250 kHz has one slot");

    /* 125 kHz: two slots, and the name decides. The negative control for the
     * old rule, which answered 1 for every stock preset: LongMod is slot 2. */
    CHECK(mesh_preset_slot(mod, NULL) == 2, "LongMod should be slot 2, got %u",
          mesh_preset_slot(mod, NULL));
    CHECK(mesh_preset_slot(mod, "") == 2, "an empty name is the preset's name");
    CHECK(mesh_preset_slot(slow, NULL) == 1, "LongSlow should be slot 1, got %u",
          mesh_preset_slot(slow, NULL));

    /* A named primary channel hashes its own name, not the preset's. */
    CHECK(mesh_preset_slot(mod, "LongSlow") == 1,
          "a primary named LongSlow must hash as LongSlow");

    /* A pinned slot is not overridden by any name. */
    CHECK(mesh_preset_slot(sfn, NULL) == 4 && mesh_preset_slot(sfn, "Iberia") == 4,
          "SFNarrow pins slot 4");
}

int main(void)
{
    printf("mesh_presets: EU868, against firmware v2.7.26.54e0d8d\n");
    test_against_firmware();
    test_500khz_presets_absent();
    test_slots_and_frequencies();
    test_table_invariants();
    test_slot_from_name();

    if (fails) {
        printf("mesh_presets: %d FAILED\n", fails);
        return 1;
    }
    printf("mesh_presets: all checks passed\n");
    return 0;
}
