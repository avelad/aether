/* Known-answer bytes from mesh_beacon.proto / ChannelSettings, independent
 * of the encoder under test. Consent checks cover edits to either key. */
#include "mesh_beacon.h"
#include "mesh_presets.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

bool board_lora_prepare_region(uint8_t region)
{
    return mesh_region_by_code(region) != NULL;
}
bool board_lora_supports_region(uint8_t region)
{
    return board_lora_prepare_region(region);
}
bool board_lora_supports_frequency(uint32_t freq, uint32_t bw)
{
    return freq && bw;
}

int main(void)
{
    mesh_config_t cfg;
    mesh_config_defaults(&cfg, 0x12345678);
    assert(!cfg.beacon_enabled && cfg.beacon_channel == UINT8_MAX && cfg.beacon_interval_s == 3600);
    assert(!mesh_beacon_authorized(&cfg));
    cfg.beacon_channel = 1;
    cfg.channels[1] = cfg.channels[0];
    strcpy(cfg.channels[1].name, "Walk");
    strcpy(cfg.beacon_message, "Hi");
    mesh_config_reprepare(&cfg);
    mesh_beacon_t offer;
    assert(mesh_beacon_offer(&cfg, 1, &offer));
    uint8_t got[160];
    static const uint8_t expected[] = {
        0x0a, 2, 'H', 'i', 0x12, 9, 0x12, 1, 1, 0x1a, 4, 'W', 'a', 'l', 'k', 0x18, 3, 0x20, 0, 0x28, 1};
    size_t size = mesh_beacon_encode(&offer, got, sizeof got);
    assert(size == sizeof expected && !memcmp(got, expected, size));
    assert(!mesh_beacon_encode(&offer, got, size - 1));
    assert(mesh_beacon_authorize(&cfg) && mesh_beacon_authorized(&cfg));
    strcpy(cfg.beacon_message, "A new message");
    assert(mesh_beacon_authorized(&cfg));
    cfg.channels[1].psk[0] = 2;
    assert(!mesh_beacon_authorized(&cfg));
    cfg.channels[1].psk[0] = 1;
    assert(mesh_beacon_authorized(&cfg));
    cfg.channels[0].psk[0] = 2;
    assert(!mesh_beacon_authorized(&cfg));
    cfg.channels[0].psk[0] = 1;
    cfg.channels[1].use_aead = true;
    assert(!mesh_beacon_authorized(&cfg));
    assert(mesh_beacon_authorize(&cfg));
    cfg.channels[0].use_aead = true;
    assert(!mesh_beacon_authorized(&cfg));
    cfg.channels[0].use_aead = false;
    strcpy(cfg.preset, "MediumFast");
    mesh_config_reprepare(&cfg);
    assert(!mesh_beacon_authorized(&cfg));
    cfg.use_preset = false;
    cfg.bandwidth_hz = 62500;
    cfg.spread_factor = 7;
    cfg.coding_rate = 5;
    cfg.slot = 4;
    mesh_config_reprepare(&cfg);
    /* Upstream 8d0ed0c1: an absent preset means the region's default, so a
     * custom 62.5 kHz/SF7 modem cannot be offered even on an exact slot. */
    assert(mesh_config_frequency_hz(&cfg) == 869618750);
    assert(!mesh_beacon_offer(&cfg, 1, &offer) && !mesh_beacon_authorize(&cfg));
    cfg.override_freq_hz = 869617981; /* float32 869.618 MHz from meshtastic.es */
    assert(!mesh_beacon_offer(&cfg, 1, &offer) && cfg.override_freq_hz == 869617981);
    cfg.use_preset = true;
    strcpy(cfg.preset, "LongSlow");
    cfg.override_freq_hz = 869580000; /* legal 125 kHz channel, off the slot grid */
    assert(mesh_config_frequency_hz(&cfg) == 869580000 && !mesh_beacon_offer(&cfg, 1, &offer));
    cfg.override_freq_hz = 0;
    cfg.channels[1].enabled = false;
    cfg.slot = 2;
    assert(!mesh_beacon_offer(&cfg, 1, &offer));
    assert(!mesh_beacon_interval_valid(3599) && !mesh_beacon_interval_valid(7200));
    assert(mesh_beacon_interval_valid(3600) && mesh_beacon_interval_valid(259200));
    char file[4096];
    cfg.channels[1].enabled = true;
    cfg.coding_rate = 5;
    mesh_config_reprepare(&cfg);
    cfg.beacon_enabled = true;
    cfg.beacon_interval_s = 259200;
    assert(mesh_beacon_authorize(&cfg));
    assert(mesh_config_format(&cfg, file, sizeof file));
    mesh_config_t loaded;
    assert(mesh_config_parse(file, &loaded, NULL));
    assert(loaded.beacon_enabled && loaded.beacon_interval_s == 259200 && mesh_beacon_authorized(&loaded));
    int bad = 0;
    assert(mesh_config_parse("beacon = on\nbeacon_channel = 300\nbeacon_every = 1\n", &loaded, &bad));
    assert(!loaded.beacon_enabled && bad == 2);
    assert(mesh_config_parse(
        "beacon_message = 12345678901234567890123456789012345678901234567890123456789🛰️\n", &loaded, NULL));
    assert(strlen(loaded.beacon_message) == 59);
    char full[6144];
    for (unsigned slot = 0; slot < MESH_CHANNEL_SLOTS; slot++) {
        cfg.channels[slot].enabled = true;
        strcpy(cfg.channels[slot].name, "12345678901");
        cfg.channels[slot].psk_len = 32;
        memset(cfg.channels[slot].psk, (int)slot + 7, 32);
        cfg.channels[slot].use_aead = true;
    }
    memset(cfg.long_name, 'L', sizeof cfg.long_name - 1);
    memset(cfg.status, 'S', sizeof cfg.status - 1);
    memset(cfg.beacon_message, 'B', sizeof cfg.beacon_message - 1);
    cfg.beacon_enabled = false;
    assert(mesh_config_format(&cfg, full, sizeof full));
    assert(mesh_config_parse(full, &loaded, NULL));
    assert(loaded.channels[31].enabled && loaded.channels[31].psk_len == 32 &&
           loaded.channels[31].psk[0] == 38 && strlen(loaded.beacon_message) == 60);
    puts(
        "mesh beacon: known wire vector, consent bindings, radio representation and persisted defaults "
        "passed");
    return 0;
}
