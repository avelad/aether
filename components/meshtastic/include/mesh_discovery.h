/* Passive, profile-scoped discovery. No routing, persistence or TX side effects. */
#pragma once
#include "mesh_config.h"
#include "mesh_phy.h"

#define MESH_DISCOVERY_MAX     32
#define MESH_DISCOVERY_NODES   256
#define MESH_DISCOVERY_SAMPLES 128
#define MESH_DISCOVERY_SEEN    256

typedef enum {
    MESH_DISCOVERY_CURRENT,
    MESH_DISCOVERY_PRESET,
    MESH_DISCOVERY_COMMUNITY,
    MESH_DISCOVERY_SAVED,
} mesh_discovery_kind_t;
typedef struct {
    char name[MESH_RADIO_NAME_MAX];
    mesh_discovery_kind_t kind;
    mesh_radio_cfg_t radio;
    uint32_t profile;
    bool selected;
} mesh_discovery_target_t;
typedef struct {
    uint32_t packets, duplicates, elapsed_s;
    uint16_t nodes, samples;
    int16_t median_rssi, median_snr_x4;
    bool started, complete, failed, limited;
} mesh_discovery_result_t;
typedef struct {
    mesh_discovery_target_t target;
    mesh_discovery_result_t result;
    mesh_config_t config;
    uint32_t nodes[MESH_DISCOVERY_NODES];
    struct {
        uint32_t from, id;
    } seen[MESH_DISCOVERY_SEEN];
    uint16_t seen_count, seen_next, sample_next;
    int16_t rssi[MESH_DISCOVERY_SAMPLES], snr[MESH_DISCOVERY_SAMPLES];
} mesh_discovery_entry_t;
typedef struct {
    unsigned count;
    uint32_t our_node, home_profile;
    mesh_discovery_entry_t entries[MESH_DISCOVERY_MAX];
} mesh_discovery_t;

typedef bool (*mesh_discovery_supports_t)(const mesh_radio_cfg_t *radio);
void mesh_discovery_catalog(mesh_discovery_t *out, const mesh_config_t *home,
    const mesh_config_t *const *saved, unsigned saved_count, mesh_discovery_supports_t supports);
bool mesh_discovery_radio(const mesh_config_t *cfg, mesh_radio_cfg_t *out);
bool mesh_discovery_dwell_valid(uint32_t seconds);
/* Decode known channels only. Relay copies share (origin, packet id). */
bool mesh_discovery_receive(
    mesh_discovery_t *scan, unsigned index, const uint8_t *frame, size_t len, int rssi, float snr);
void mesh_discovery_result(const mesh_discovery_entry_t *entry, mesh_discovery_result_t *out);
/* Stable ranking: heard nodes, unique decoded packets, SNR, then RSSI. */
unsigned mesh_discovery_rank(const mesh_discovery_t *scan, uint8_t out[MESH_DISCOVERY_MAX]);
/* Merge only a chosen radio/channel set into the latest local identity. */
bool mesh_discovery_config(
    const mesh_discovery_entry_t *entry, const mesh_config_t *latest, mesh_config_t *out);
