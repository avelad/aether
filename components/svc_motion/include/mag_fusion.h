/*
 * mag_fusion — attitude and heading from gyroscope, accelerometer and
 * magnetometer: a quaternion that the gyro turns, that gravity holds level,
 * and that the field holds to north.
 *
 * LILYGO's filter, from their official firmware (lilygobox-espidf 5db8622,
 * compass_fusion.cpp), ported to C with the same gains. It replaces
 * mag_heading.c, which computed the bearing afresh from each accelerometer and
 * magnetometer sample. That was correct at rest and nowhere else: a step, a
 * turn of the wrist, anything that is not gravity, lands in the accelerometer
 * and tips the computed horizontal plane with it, and the old answer was to
 * smooth the result until it lagged. Here the gyro carries the attitude
 * through the shake and the slow references correct it afterwards:
 *
 *   - GRAVITY pulls the tilt back at 2.5 rad/s per unit of error, scaled down
 *     to nothing as the measured magnitude leaves 1 g by 0.2 g -- a device
 *     being swung is not measuring down.
 *   - THE FIELD corrects yaw only, never tilt, with a 0.6 s time constant.
 *     Rotated into the level frame first, so the vertical component of the
 *     field (bigger than the horizontal one in Spain) cannot lean the device.
 *
 * Without a gyro it still works -- gravity alone, at that same gain -- which is
 * what the simulator runs.
 *
 * ALL INPUTS IN ONE FRAME, and it must be right-handed. board_read_motion()
 * provides exactly that, per board; see board.h. Nothing here knows which
 * board it runs on.
 */
#ifndef MAG_FUSION_H
#define MAG_FUSION_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    float   q[4];           /* w, x, y, z: board frame -> level frame (z up) */
    bool    init;
    int64_t last_us;
    int64_t last_mag_us;    /* 0 until the field has corrected yaw once */
} mag_fusion_t;

void mag_fusion_reset(mag_fusion_t *f);

/* One step. `gyro_dps` and `mag` may be NULL (no gyro; no fresh field sample).
 * `mag` is the CALIBRATED field. Returns false when the sample was unusable --
 * a timestamp that did not advance, free fall, a NaN -- and the state is then
 * unchanged. A gap over 250 ms re-levels from gravity rather than integrating
 * the pause as a turn. */
bool mag_fusion_update(mag_fusion_t *f, int64_t t_us, const float accel_g[3],
                       const float *gyro_dps, const float *mag);

/* Pitch, roll and yaw in degrees (aerospace ZYX). Yaw runs anticlockwise seen
 * from above, which is why the bearing below is its negation. */
void mag_fusion_angles(const mag_fusion_t *f, float *pitch, float *roll, float *yaw);

/* What a still accelerometer would read, as a unit vector in the board frame:
 * the filtered "up". The Level reads this instead of the raw accelerometer. */
void mag_fusion_up(const mag_fusion_t *f, float up[3]);

/* The magnetic bearing of the board's +X axis, 0..360, clockwise from north. */
float mag_fusion_heading(const mag_fusion_t *f);

/* True while the field has corrected yaw in the last 1.5 s. Without that the
 * gyro alone is drifting and the bearing is a guess. */
bool mag_fusion_heading_ready(const mag_fusion_t *f, int64_t now_us);

#endif /* MAG_FUSION_H */
