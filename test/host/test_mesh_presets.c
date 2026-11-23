/* Known-answer vectors for the operational Meshtastic Europe regions. */
#include <stdio.h>
#include <string.h>

#include "mesh_presets.h"

static int fails;
#define CHECK(cond, ...)                                  \
    do {                                                  \
        if (!(cond)) {                                    \
            printf("  FAIL %s:%d: ", __FILE__, __LINE__); \
            printf(__VA_ARGS__);                          \
            printf("\n");                                 \
            fails++;                                      \
        }                                                 \
    } while (0)

static void test_modem_presets(void)
{
    static const struct {
        const char *name;
        uint32_t sub, wide;
        uint8_t sf, cr;
        int8_t id;
    } expected[] = {
        {"LongFast", 250000, 812500, 11, 5, 0},
        {"LongSlow", 125000, 406250, 12, 8, 1},
        {"MediumSlow", 250000, 812500, 10, 5, 3},
        {"MediumFast", 250000, 812500, 9, 5, 4},
        {"ShortSlow", 250000, 812500, 8, 5, 5},
        {"ShortFast", 250000, 812500, 7, 5, 6},
        {"LongMod", 125000, 406250, 11, 8, 7},
        {"ShortTurbo", 500000, 1625000, 7, 5, 8},
        {"LongTurbo", 500000, 1625000, 11, 8, 9},
        {"LiteFast", 125000, 0, 9, 5, 10},
        {"LiteSlow", 125000, 0, 10, 5, 11},
        {"NarrowFast", 62500, 0, 7, 6, 12},
        {"NarrowSlow", 62500, 0, 8, 6, 13},
        {"MediumTurbo", 500000, 1625000, 9, 5, 16},
    };
    CHECK(mesh_preset_count == sizeof expected / sizeof expected[0], "preset catalog count %zu",
        mesh_preset_count);
    for (size_t i = 0; i < sizeof expected / sizeof expected[0]; ++i) {
        const mesh_preset_t *p = mesh_preset_by_name(expected[i].name);
        CHECK(p != NULL, "missing canonical modem preset %s", expected[i].name);
        if (!p) {
            continue;
        }
        CHECK(p->bandwidth_hz == expected[i].sub && p->wide_bandwidth_hz == expected[i].wide &&
                  p->spread_factor == expected[i].sf && p->coding_rate == expected[i].cr &&
                  p->modem_enum == expected[i].id,
            "%s parameters or canonical enum mismatch", p->name);
    }
    CHECK(mesh_preset_by_name("LongModerate") == NULL,
        "LongModerate is the enum name, not the display name used for hashing");
    CHECK(mesh_preset_by_name("LongMod") != NULL, "LongMod is the canonical Meshtastic display name");
    CHECK(mesh_preset_by_name("SFNarrow") == NULL,
        "SFNarrow must remain a community profile, not a modem preset");
    const mesh_community_profile_t *narrow = mesh_community_profile_by_name("SFNarrow");
    CHECK(narrow && narrow->region == MESH_REGION_EU_868 && !narrow->use_preset &&
              narrow->bandwidth_hz == 62500 && narrow->spread_factor == 7 && narrow->coding_rate == 5 &&
              narrow->slot == 4,
        "SFNarrow definition changed");
    const mesh_community_profile_t *medium24 = mesh_community_profile_by_name("Medium24");
    CHECK(medium24 && medium24->region == MESH_REGION_LORA_24 && medium24->use_preset &&
              strcmp(medium24->modem_preset, "MediumSlow") == 0 &&
              medium24->override_freq_hz == 2482000000u &&
              strcmp(medium24->primary_channel, "Medium24") == 0 && medium24->primary_psk == 1 &&
              medium24->hop_limit == 3,
        "Medium24 definition mismatch");
}

static void test_region_geometry(void)
{
    CHECK(mesh_region_slot_count(MESH_REGION_EU_868, 250000) == 1, "EU_868 250 kHz slots");
    CHECK(mesh_region_slot_count(MESH_REGION_EU_868, 125000) == 2, "EU_868 125 kHz slots");
    CHECK(mesh_region_freq_hz(MESH_REGION_EU_868, 62500, 4) == 869618750u, "SFNarrow canonical slot 4");
    CHECK(mesh_region_channel_fits(MESH_REGION_EU_868, 62500, 869618000u),
        "preserve imported SFNarrow override");

    static const uint32_t lite[] = {865700000u, 866300000u, 866900000u, 867500000u};
    CHECK(mesh_region_slot_count(MESH_REGION_EU_866, 125000) == 4, "EU_866 has four Lite slots");
    for (uint8_t slot = 1; slot <= 4; ++slot) {
        CHECK(
            mesh_region_freq_hz(MESH_REGION_EU_866, 125000, slot) == lite[slot - 1], "EU_866 slot %u", slot);
    }
    CHECK(mesh_region_duty_limit_ms(MESH_REGION_EU_866) == 90000u, "EU_866 CLIENT_MUTE budget is 90 s/h");

    const mesh_region_t *eu433 = mesh_region_by_code(MESH_REGION_EU_433);
    const mesh_region_t *eu868 = mesh_region_by_code(MESH_REGION_EU_868);
    const mesh_region_t *lora24 = mesh_region_by_code(MESH_REGION_LORA_24);
    CHECK(eu433 && eu433->power_unit == MESH_POWER_ERP && eu433->power_limit_dbm == 10,
        "EU_433 must retain its ERP limit as regulatory metadata");
    CHECK(eu868 && eu868->power_unit == MESH_POWER_ERP && eu868->power_limit_dbm == 27,
        "EU_868 must retain its ERP limit as regulatory metadata");
    CHECK(lora24 && lora24->power_unit == MESH_POWER_EIRP && lora24->power_limit_dbm == 10,
        "LORA_24 must retain its EIRP limit as regulatory metadata");

    CHECK(mesh_region_slot_count(MESH_REGION_EU_N_868, 62500) == 3, "EU_N_868 has three padded slots");
    CHECK(mesh_region_freq_hz(MESH_REGION_EU_N_868, 62500, 1) == 869441650u, "EU_N_868 first padded center");
    CHECK(mesh_region_freq_hz(MESH_REGION_EU_N_868, 62500, 3) == 869608250u, "EU_N_868 third padded center");
    CHECK(mesh_region_freq_hz(MESH_REGION_EU_N_868, 62500, 0) == 0,
        "EU_N_868 default slot must be explicit slot 1");

    CHECK(mesh_region_freq_hz(MESH_REGION_LORA_24, 812500, 103) == 2483281250u,
        "LORA_24 rounded final slot remains interoperable");
    CHECK(!mesh_region_channel_fits(MESH_REGION_LORA_24, 812500, 2483281250u),
        "reject the final LORA_24 channel whose width crosses the upper edge");
    CHECK(mesh_region_slot_count(MESH_REGION_LORA_24, 812500) == 103, "LORA_24 slot count/hash input");

    CHECK(mesh_region_slot_count(MESH_REGION_EU_433, 250000) == 4,
        "EU_433 geometry retains its historical grid");
    CHECK(mesh_region_freq_hz(MESH_REGION_EU_433, 250000, 1) == 433125000u,
        "EU_433 first center is not silently shifted");
    CHECK(!mesh_region_channel_fits(MESH_REGION_EU_433, 250000, 433125000u),
        "EU_433 first channel spills below 433.05 MHz");
    CHECK(mesh_region_channel_fits(MESH_REGION_EU_433, 250000, 433375000u),
        "EU_433 second channel stays in the harmonized edge");
}

static void test_region_catalog(void)
{
    const mesh_preset_t *turbo = mesh_preset_by_name("ShortTurbo");
    const mesh_preset_t *lite = mesh_preset_by_name("LiteFast");
    const mesh_preset_t *narrow = mesh_preset_by_name("NarrowSlow");
    const mesh_preset_t *fast = mesh_preset_by_name("LongFast");
    CHECK(!mesh_region_preset_allowed(MESH_REGION_EU_868, turbo), "Turbo does not fit EU_868");
    CHECK(mesh_region_preset_allowed(MESH_REGION_EU_433, turbo), "Turbo may fit other European regions");
    CHECK(mesh_region_preset_allowed(MESH_REGION_EU_866, lite), "LiteFast belongs to EU_866");
    CHECK(!mesh_region_preset_allowed(MESH_REGION_EU_868, lite), "LiteFast is not EU_868's preset list");
    CHECK(mesh_region_preset_allowed(MESH_REGION_EU_N_868, narrow), "NarrowSlow belongs to EU_N_868");
    CHECK(!mesh_region_preset_allowed(MESH_REGION_EU_868, narrow), "Narrow presets are not EU_868 presets");
    CHECK(
        mesh_region_preset_allowed(MESH_REGION_LORA_24, fast), "LongFast has a 812.5 kHz wide-LoRa mapping");
    CHECK(mesh_preset_bandwidth_for_region(fast, MESH_REGION_LORA_24) == 812500u,
        "the 2.4 GHz LongFast mapping is 812.5 kHz");
    CHECK(mesh_region_preset_allowed(MESH_REGION_LORA_24, turbo),
        "Meshtastic's wide-LoRa geometry admits Turbo; LR2021 hardware filtering rejects 1625 kHz "
        "separately");
}

int main(void)
{
    test_modem_presets();
    test_region_geometry();
    test_region_catalog();
    if (fails) {
        printf("mesh_presets: %d FAILED\n", fails);
        return 1;
    }
    printf("mesh_presets: all checks passed\n");
    return 0;
}
