/* Passive, profile-local adaptation for CLIENT_MUTE metadata. The sampling
 * and hop walk follow Meshtastic v2.8.2 HopScalingModule (GPL-3.0). */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    uint32_t records[128]; /* hash16 | hops3 | hourly bitmap13 */
    uint64_t hour_ms, sample_ms, smooth_ms;
    float smoothed_util;
    uint16_t seed, estimated_nodes;
    uint8_t count, admission, filtering, hold, recommendation, confirmations;
    bool congested, warm;
    /* Cross-session history is advisory until current accepted traffic and
     * fresh utilization measurements justify a reduction. Never serialized. */
    uint32_t validation_peers[40];
    uint32_t revision;
    uint8_t validation_count, validation_max_hop, restored_hours;
    bool restored;
} mesh_air_policy_t;
void mesh_air_policy_init(mesh_air_policy_t *s, uint64_t now_ms, uint16_t seed);
void mesh_air_policy_heard(mesh_air_policy_t *s, uint32_t node, uint8_t hops);
void mesh_air_policy_validate_heard(mesh_air_policy_t *s, uint32_t node, uint8_t hops);
void mesh_air_policy_tick(mesh_air_policy_t *s, uint64_t now_ms, float utilization);
uint8_t mesh_air_policy_hops(const mesh_air_policy_t *s, uint8_t maximum, bool enabled);
uint32_t mesh_air_policy_interval(uint32_t base_s, unsigned online, uint8_t sf, uint32_t bw_hz, bool enabled);
bool mesh_air_policy_polite(float channel_pct, uint32_t tx_ms, uint32_t regional_limit_ms, bool enabled);
#ifdef __cplusplus
}
#endif
