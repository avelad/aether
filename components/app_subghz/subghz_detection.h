/* Channel acquisition is driven by radio observations, never UI poll counts. */
#pragma once
#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>

#define SG_DETECTION_CHANNELS 35
typedef enum {
    SG_SEARCH,
    SG_RELEASE,
    SG_PRESS_AGAIN,
    SG_CHANNEL_READY
} sg_detection_phase_t;
typedef struct {
    uint32_t frequency, samples, hits, age_ms, sample_age_ms;
    float rssi_dbm, hit_dbm, floor_dbm;
} sg_observation_t;
typedef struct {
    uint32_t frequency, samples, hits, fresh_hits, rejected_until;
} sg_detection_channel_t;
typedef struct {
    sg_detection_phase_t phase;
    sg_detection_channel_t channels[SG_DETECTION_CHANNELS];
    size_t count;
    uint32_t frequency, started, quiet_started, verify_hits, verify_samples;
    unsigned quiet_reads;
    float floor_dbm, hit_dbm;
} sg_detection_t;

/* Seed with the end-of-baseline counters so earlier hits cannot qualify. */
void sg_detection_begin(sg_detection_t *, const sg_observation_t *, size_t);
void sg_detection_update(sg_detection_t *, const sg_observation_t *, size_t, uint32_t now_ms);
