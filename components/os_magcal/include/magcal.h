/*
 * magcal — hard/soft-iron calibration for a three-axis magnetometer.
 *
 * Pure: no LVGL, no NVS, no clock. The device half lives in os_magcal.h.
 * Kept separate so the arithmetic can be tested on a host, which matters here
 * because a calibration that is subtly wrong does not crash — it points north
 * at the wrong wall, and nobody can tell by looking.
 */
#ifndef MAGCAL_H
#define MAGCAL_H

#include <stdbool.h>

typedef struct {
    float min[3];
    float max[3];
    int   samples;
} magcal_t;

/* How far the field must swing on an axis before that axis is believable, in
 * the sensor's own units (uT). A device turned in a figure of eight sweeps far
 * more than this; a device left on a table sweeps noise. */
#define MAGCAL_MIN_SPAN_UT 12.0f

/* Samples needed before a result is offered at all. At the ~20 Hz the AK09916
 * runs, this is a couple of seconds of movement. */
#define MAGCAL_MIN_SAMPLES 40

void magcal_begin(magcal_t *c);
void magcal_feed(magcal_t *c, float x, float y, float z);

/* True when enough has been seen on enough axes to be worth keeping. */
bool magcal_ready(const magcal_t *c);

/* Centre and scale from the extremes. Returns false (and leaves the outputs
 * untouched) when magcal_ready() is false, so a failed run cannot quietly
 * replace a good calibration with a flat one. */
bool magcal_finish(const magcal_t *c, float offset[3], float scale[3]);

/* Apply a stored calibration. Safe with offset={0,0,0}, scale={1,1,1}. */
void magcal_apply(const float raw[3], const float offset[3],
                  const float scale[3], float out[3]);

#endif /* MAGCAL_H */
