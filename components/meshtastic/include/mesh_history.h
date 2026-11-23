/* Portable-node routing/history checkpoints. This is local state, not a
 * Meshtastic radio payload. Decode never restores live RF evidence. */
#pragma once
#include "mesh_router.h"
#include "mesh_air_policy.h"
#include "mesh_config.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MESH_HISTORY_PROFILES  4
#define MESH_HISTORY_MAX       16384
#define MESH_HISTORY_MIN_UTC   UINT64_C(1704067200)
#define MESH_HISTORY_MAX_AGE_S (13ll * 3600)
#define MESH_HISTORY_MOVE_M    500u
#define MESH_HISTORY_PATH      "/store/mesh-history.bin"

typedef struct {
    uint32_t peer, via;
    uint64_t expires_utc;
    bool probed;
} mesh_history_route_t;
typedef struct {
    uint8_t key[32];
    uint64_t saved_utc;
    uint32_t phase_ms;
    bool occupied, has_anchor;
    int32_t latitude, longitude; /* local 0.001-degree grid; never transmitted */
    uint16_t seed;
    uint8_t count, admission, filtering, hold, recommendation, route_count;
    uint32_t records[128];
    mesh_history_route_t routes[MESH_ROUTE_SLOTS];
} mesh_history_entry_t;
typedef struct {
    mesh_history_entry_t entries[MESH_HISTORY_PROFILES];
    uint8_t replace;
} mesh_history_t;

/* One-way identity/key binding: no raw channel or identity key is saved. */
bool mesh_history_fingerprint(const mesh_config_t *cfg, uint8_t out[32]);
int mesh_history_find(const mesh_history_t *cache, const uint8_t key[32]);
void mesh_history_forget(mesh_history_t *cache, const uint8_t key[32]);
void mesh_history_capture(mesh_history_t *cache, const uint8_t key[32], const mesh_router_t *router,
    const mesh_air_policy_t *policy, uint64_t utc, uint64_t now_ms, bool has_anchor, int32_t latitude,
    int32_t longitude);
/* Caller supplies a trustworthy UTC clock. Future/expired snapshots fail
 * closed. Monotonic timestamps are reconstructed, never saved verbatim. */
bool mesh_history_restore(const mesh_history_entry_t *entry, uint64_t utc, uint64_t now_ms,
    mesh_router_t *router, mesh_air_policy_t *policy);
int32_t mesh_history_coarse(int32_t coordinate);
bool mesh_history_near(int32_t anchor_lat, int32_t anchor_lon, int32_t lat, int32_t lon);
size_t mesh_history_encode(const mesh_history_t *cache, uint8_t *out, size_t cap);
bool mesh_history_decode(const uint8_t *data, size_t size, mesh_history_t *out);

#ifdef __cplusplus
}
#endif
