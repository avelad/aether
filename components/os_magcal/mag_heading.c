#include "mag_heading.h"

#include <math.h>

/* ---------------------------------------------------- the two board facts
 *
 * Everything else in this file is geometry that would be the same on any
 * device. These two are not, and they are the only things a measurement has to
 * establish.
 */

/* 1. THE MAGNETOMETER'S AXES AGAINST THE ACCELEROMETER'S.
 *
 * The AK09916 sits inside the ICM-20948 package but does not share its frame:
 * the datasheet's orientation diagram puts the magnetometer's X where the
 * gyroscope's Y is, its Y where the gyroscope's X is, and inverts Z. The driver
 * reports the sensor's own axes, correctly, so the rotation belongs here.
 *
 * It matters for exactly one reason: gravity arrives in accelerometer axes and
 * the field in magnetometer axes, and projecting one onto the other requires
 * them to be the same axes. Get it wrong and the compass runs BACKWARDS, which
 * is a thing two bearings can see and one cannot. */
static void mag_to_accel_frame(const float m[3], float out[3])
{
    out[0] =  m[1];
    out[1] =  m[0];
    out[2] = -m[2];
}

/* 2. WHERE THE TOP OF THE SCREEN POINTS, in accelerometer axes.
 *
 * The case is screwed to the board in some orientation and nothing in the
 * silicon knows which. This is that angle: the bearing the device reports when
 * the sensor's +X axis is the one pointing at magnetic north.
 *
 * MEASURED, NOT CHOSEN -- and it is the one number in the compass that has to
 * be. Lay the device flat beside a phone, read both, and the difference is this
 * constant; do it at a second bearing and the difference should not change,
 * which is what proves the geometry above is right rather than merely
 * self-consistent.
 *
 * Two bearings, WITH THE PHONE WELL AWAY:
 *
 *      phone 151    this 65     +86
 *      phone 240    this 147    +93
 *
 * A constant, which is what a rotation looks like and what a reflection does
 * not -- so the handedness above is right and only the case angle was missing.
 * Ninety degrees; the residual few are the soft iron this does not correct.
 *
 * A PHONE HELD AGAINST IT IS A MAGNET. Every earlier comparison in this
 * session was taken with the two devices touching, and every one of them was
 * measuring the phone's own speaker as much as the earth. That is why the
 * numbers never fitted any transform: they were not readings of the same
 * field. */
/* In the header, so the host tests can say "the geometry, plus this" rather
 * than baking a board fact into an assertion about arithmetic. */

/* ------------------------------------------------------------- the geometry */

static float dot3(const float a[3], const float b[3])
{
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

mag_heading_t mag_heading(const float mag[3], const float accel[3])
{
    mag_heading_t out = {0};

    /* DOWN, from the accelerometer. A device at rest measures the specific
     * force holding it up, which points AWAY from the centre of the earth, so
     * gravity is the negative of what it reads. On this board, flat with the
     * screen up, board_read_accel() gives about (0, 0, -1) -- so down is
     * (0, 0, +1) and the sensor's +Z points up out of the screen. */
    float d[3] = {-accel[0], -accel[1], -accel[2]};
    const float dn = sqrtf(dot3(d, d));
    if (dn < 0.1f) return out;             /* free fall, or a dead sensor */
    d[0] /= dn; d[1] /= dn; d[2] /= dn;

    float m[3];
    mag_to_accel_frame(mag, m);

    /* THE HORIZONTAL FIELD, which is the whole of tilt compensation: take the
     * field, remove whatever part of it points along gravity, and what is left
     * lies in the horizontal plane and points at magnetic north. The old
     * compass used the sensor's X and Y instead, which is the same thing only
     * while the device is exactly flat. */
    const float mdotd = dot3(m, d);
    const float h[3] = {m[0] - mdotd * d[0],
                        m[1] - mdotd * d[1],
                        m[2] - mdotd * d[2]};
    const float hn = sqrtf(dot3(h, h));
    if (hn < 1e-6f) return out;            /* pointing straight down a field line */

    /* THE CASE'S OWN AXES, projected the same way. The sensor's +X is the
     * reference direction; its horizontal part is "forward", and gravity
     * crossed with forward gives "right" -- a right-handed set whose handedness
     * comes from the cross product rather than from a guess.
     *
     * This is the step the old formula skipped, and skipping it is why a single
     * comparison could never say whether the compass was reflected or merely
     * rotated. */
    const float fx[3] = {1.0f, 0.0f, 0.0f};
    const float fdotd = dot3(fx, d);
    float f[3] = {fx[0] - fdotd * d[0], fx[1] - fdotd * d[1], fx[2] - fdotd * d[2]};
    const float fn = sqrtf(dot3(f, f));
    if (fn < 1e-3f) return out;            /* stood on end: +X is vertical */
    f[0] /= fn; f[1] /= fn; f[2] /= fn;

    /* right = forward x down. The order matters and it is not obvious: a
     * bearing is the angle FROM NORTH TO THE DEVICE, and what atan2 below
     * measures is the angle from the device to north. Those differ by a sign,
     * so taking the cross product the other way round -- down x forward, which
     * reads more naturally -- gives a compass that counts anticlockwise. The
     * test pins this: a device turned to 90 must read 90, not 270. */
    const float r[3] = {f[1] * d[2] - f[2] * d[1],
                        f[2] * d[0] - f[0] * d[2],
                        f[0] * d[1] - f[1] * d[0]};

    const float north_f = dot3(h, f) / hn;
    const float north_r = dot3(h, r) / hn;

    float deg = atan2f(north_r, north_f) * 57.29577951f + MAG_CASE_OFFSET_DEG;
    deg = fmodf(deg, 360.0f);
    if (deg < 0) deg += 360.0f;

    out.heading_deg = deg;
    /* How far off flat, from the same gravity vector: the angle between down
     * and the screen normal. */
    out.tilt_deg = acosf(fabsf(d[2]) > 1.0f ? 1.0f : fabsf(d[2])) * 57.29577951f;
    out.valid = true;
    return out;
}
