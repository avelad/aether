/* Expectations: pinned operational region/preset table and hand-written clear
 * LoRa/Data bytes. Discovery never calls the normal router or a TX API. */
#include "mesh_discovery.h"
#include "mesh_presets.h"
#include <stdio.h>
#include <string.h>
static int fails;
#define CHECK(c, m)                  \
    do {                             \
        if (!(c)) {                  \
            printf("FAIL: %s\n", m); \
            fails++;                 \
        }                            \
    } while (0)
static mesh_discovery_t scan;
static bool fitted(const mesh_radio_cfg_t *r)
{
    return r->freq_hz < 2400000000u || r->bandwidth_hz == 406250u || r->bandwidth_hz == 812500u;
}
static bool rejects_home_override(const mesh_radio_cfg_t *r)
{
    return r->freq_hz != 869617981u && fitted(r);
}
static int find(const char *name, mesh_discovery_kind_t kind)
{
    for (unsigned i = 0; i < scan.count; i++) {
        if (!strcmp(scan.entries[i].target.name, name) && scan.entries[i].target.kind == kind) {
            return (int)i;
        }
    }
    return -1;
}
int main(void)
{
    mesh_config_t home;
    mesh_config_defaults(&home, 0x6b259ffd);
    mesh_discovery_catalog(&scan, &home, NULL, 0, fitted);
    const char *expected[] = {
        "LongFast", "LongSlow", "MediumSlow", "MediumFast", "ShortSlow", "ShortFast", "LongMod", "SFNarrow"};
    CHECK(scan.count == 8,
        "EU868 has seven legal standard presets and SFNarrow; home LongFast is deduplicated");
    for (unsigned i = 0; i < 8; i++) {
        CHECK(!strcmp(scan.entries[i].target.name, expected[i]), "canonical EU868 order");
    }
    CHECK(find("ShortTurbo", MESH_DISCOVERY_PRESET) < 0 && find("NarrowSlow", MESH_DISCOVERY_PRESET) < 0,
        "region-incompatible presets excluded");
    CHECK(scan.entries[0].target.selected && scan.entries[3].target.selected &&
              !scan.entries[1].target.selected,
        "only home, LongFast and MediumFast selected by default");
    CHECK(scan.entries[7].target.radio.freq_hz == 869618750u &&
              scan.entries[7].target.radio.bandwidth_hz == 62500,
        "community defaults have independent SFNarrow RF values");
    home.region = MESH_REGION_LORA_24;
    mesh_discovery_catalog(&scan, &home, NULL, 0, fitted);
    CHECK(find("LongTurbo", MESH_DISCOVERY_PRESET) < 0 && find("ShortTurbo", MESH_DISCOVERY_PRESET) < 0,
        "fitted bandwidth filter excludes 1.625 MHz even where region allows it");
    CHECK(find("Medium24", MESH_DISCOVERY_COMMUNITY) >= 0, "compatible community target included in 2.4 GHz");
    mesh_config_defaults(&home, 0x6b259ffd);
    mesh_config_apply_community(&home, "SFNarrow");
    home.override_freq_hz = 869617981u;
    home.channels[1] = home.channels[0];
    strcpy(home.channels[1].name, "Private");
    home.channels[1].psk_len = 32;
    memset(home.channels[1].psk, 0x42, 32);
    home.has_pkc_key = true;
    memset(home.pkc_private, 0x77, 32);
    mesh_config_reprepare(&home);
    mesh_config_t kept;
    mesh_config_defaults(&kept, 0);
    kept.region = MESH_REGION_EU_433;
    const mesh_config_t *saved[] = {&kept};
    mesh_discovery_catalog(&scan, &home, saved, 1, fitted);
    CHECK(scan.entries[0].target.radio.freq_hz == 869617981u,
        "exact home override is retained rather than rounded to community slot");
    CHECK(scan.count == 8 && find("SFNarrow", MESH_DISCOVERY_CURRENT) == 0 &&
              find("SFNarrow", MESH_DISCOVERY_COMMUNITY) < 0,
        "active SFNarrow replaces its community template even with an exact frequency override and extra "
        "private channels");
    CHECK(
        scan.entries[0].config.channels[1].psk_len == 32 && scan.entries[0].config.channels[1].psk[0] == 0x42,
        "the single active SFNarrow entry retains its private channel");
    CHECK(!scan.entries[0].config.has_pkc_key && !scan.entries[0].config.pkc_private[0],
        "catalog does not retain identity secrets");
    CHECK(find("LongFast", MESH_DISCOVERY_SAVED) < 0, "saved profiles in another region excluded");
    const int lf = find("LongFast", MESH_DISCOVERY_PRESET);
    CHECK(lf >= 0, "public LongFast remains available beside custom/private home");
    scan.entries[lf].result.packets = 1;
    mesh_config_t next;
    home.position_enabled = home.telemetry_enabled = home.beacon_enabled = true;
    CHECK(mesh_discovery_config(&scan.entries[lf], &home, &next), "chosen result can be applied");
    CHECK(next.node_num == home.node_num && !memcmp(next.pkc_private, home.pkc_private, 32),
        "apply retains latest identity and private key");
    CHECK(!next.position_enabled && !next.telemetry_enabled && !next.beacon_enabled,
        "apply does not share position, telemetry or invitations");
    CHECK(next.channels[0].psk_len == 1 && next.channels[0].psk[0] == 1 && !next.channels[1].enabled,
        "apply uses the channels actually explored");
    CHECK(!mesh_discovery_config(&scan.entries[0], &home, &next),
        "current profile is not an accidental replacement action");
    mesh_discovery_catalog(&scan, &home, NULL, 0, rejects_home_override);
    CHECK(find("SFNarrow", MESH_DISCOVERY_CURRENT) < 0 && find("SFNarrow", MESH_DISCOVERY_COMMUNITY) >= 0,
        "a filtered-out current configuration does not hide the compatible community template");
    mesh_config_apply_community(&kept, "SFNarrow");
    kept.slot = 3;
    mesh_config_reprepare(&kept);
    mesh_discovery_catalog(&scan, &home, saved, 1, fitted);
    CHECK(find("SFNarrow", MESH_DISCOVERY_SAVED) >= 0 && find("SFNarrow", MESH_DISCOVERY_COMMUNITY) < 0,
        "an explicitly saved alternate SFNarrow frequency remains available independently of the template");
    CHECK(mesh_discovery_dwell_valid(60) && mesh_discovery_dwell_valid(300) &&
              mesh_discovery_dwell_valid(600) && mesh_discovery_dwell_valid(900) &&
              !mesh_discovery_dwell_valid(0) && !mesh_discovery_dwell_valid(1),
        "bounded dwell choices");
    mesh_config_defaults(&home, 0x6b259ffd);
    home.channels[0].psk[0] = 0;
    mesh_config_reprepare(&home);
    mesh_discovery_catalog(&scan, &home, NULL, 0, fitted);
    scan.entries[0].result.started = true;
    /* Header: broadcast, sender 10203040, id 1234, 3/3 hops, LongFast clear
     * channel hash 0x0a. Data: port 1, payload Hi, optional bitfield 0. */
    uint8_t frame[] = {255, 255, 255, 255, 0x40, 0x30, 0x20, 0x10, 0x34, 0x12, 0, 0, 0x63, 0x0a, 0, 0x40, 8,
        1, 0x12, 2, 'H', 'i', 0x48, 0};
    CHECK(mesh_discovery_receive(&scan, 0, frame, sizeof frame, -100, -4),
        "independent clear protobuf packet counted");
    frame[12] = 0x62;
    frame[15] = 0x77;
    CHECK(!mesh_discovery_receive(&scan, 0, frame, sizeof frame, -80, 8),
        "relay copies deduplicate by original sender and packet ID");
    frame[8]++;
    CHECK(mesh_discovery_receive(&scan, 0, frame, sizeof frame, -80, 8),
        "a new packet from the same origin counts once");
    mesh_discovery_result_t result;
    mesh_discovery_result(&scan.entries[0], &result);
    CHECK(result.nodes == 1 && result.packets == 2 && result.duplicates == 1,
        "independent distinct node and packet expectations");
    CHECK(result.median_rssi == -90 && result.median_snr_x4 == 8, "median of -100/-80 dBm and -4/+8 dB");
    frame[13] = 0xff;
    frame[8]++;
    CHECK(!mesh_discovery_receive(&scan, 0, frame, sizeof frame, -70, 4),
        "unknown channel traffic cannot inflate discovery");
    frame[13] = 0x0a;
    frame[16] = 0xff;
    CHECK(!mesh_discovery_receive(&scan, 0, frame, sizeof frame, -70, 4),
        "malformed protobuf cannot inflate discovery");
    uint8_t ranked[MESH_DISCOVERY_MAX];
    mesh_discovery_rank(&scan, ranked);
    CHECK(ranked[0] == 0, "heard target ranks before unobserved targets");
    printf("mesh discovery: %s\n", fails ? "FAILED" : "all checks passed");
    return fails ? 1 : 0;
}
