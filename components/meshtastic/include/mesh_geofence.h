/* Receiver-local geofence state. No radio, filesystem, GNSS or UI calls. */
#pragma once
#include "mesh_waypoints.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MESH_GF_PAIRS 4096
#define MESH_GF_HISTORY 50
#define MESH_GF_REMOTE_AGE_MS 600000u
#define MESH_GF_SELF_AGE_MS 5000u

typedef enum { MESH_GF_UNKNOWN, MESH_GF_INSIDE, MESH_GF_OUTSIDE } mesh_gf_state_t;
typedef struct {
    uint32_t zone, node, profile, time_s;
    int32_t lat, lon;
    bool self, entered;
} mesh_gf_event_t;
typedef struct { unsigned inside, outside, uncertain, stale; bool capacity; } mesh_gf_summary_t;
typedef struct {
    uint32_t node, age_ms;
    int32_t lat, lon;
    mesh_gf_state_t state;
    uint8_t precision_bits;
    bool self;
} mesh_gf_watch_t;

void mesh_gf_clear(void);
/* Definite only when the whole reported precision cell clears the border.
 * Precision 0 means unspecified; it does not imply an exact GPS measurement. */
mesh_gf_state_t mesh_gf_classify(const mesh_wp_t *w, int32_t lat, int32_t lon,
                                uint8_t precision_bits);
/* Call while holding the waypoint/service lock. Monotonic times are milliseconds.
 * Remote samples must carry the profile on which the position was received. */
void mesh_gf_position(uint32_t node, bool self, bool favourite, uint32_t profile,
                      int32_t lat, int32_t lon, uint8_t precision_bits,
                      uint32_t source_s, uint64_t now_ms, uint32_t now_s);
void mesh_gf_tick(uint64_t now_ms, uint32_t now_s);
bool mesh_gf_pop(mesh_gf_event_t *out);
int mesh_gf_history_count(void);
uint32_t mesh_gf_history_revision(void);
bool mesh_gf_history_at(int index, mesh_gf_event_t *out); /* newest first */
void mesh_gf_history_restore(const mesh_gf_event_t *event); /* oldest first */
void mesh_gf_summary(uint32_t zone, uint64_t now_ms, mesh_gf_summary_t *out);
/* Stable pair-slot order; returns the total, writes the requested page. */
int mesh_gf_watches(uint32_t zone, uint64_t now_ms, int start, mesh_gf_watch_t *out, int cap);
bool mesh_gf_wants_self(uint32_t now_s);
/* Reset the selected source after radio/GPS suspension. Recovery is a baseline. */
void mesh_gf_suspend(bool self);

#ifdef __cplusplus
}
#endif
