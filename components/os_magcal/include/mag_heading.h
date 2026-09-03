/*
 * mag_heading — a compass bearing from a magnetometer and gravity.
 *
 * WHY THIS EXISTS, after three wrong answers in a row.
 *
 * The old compass computed atan2(y, x) over two magnetometer axes and hoped
 * they were the right two, the right way round. That formula has THREE unknowns
 * hidden in it and no way to tell them apart: which axes lie in the horizontal
 * plane, which way the angle runs (handedness), and where zero is. A single
 * comparison against a phone can be explained by any of them, which is exactly
 * what happened -- 167 against 283 fits a reflection, a rotation, and a bad
 * calibration equally well, and the next reading rules out whichever one you
 * guessed.
 *
 * GRAVITY IS WHAT COLLAPSES THAT. The accelerometer says which way is down, so
 * the horizontal plane is not assumed, it is computed; and a cross product with
 * down fixes the handedness, so "clockwise seen from above" stops being a coin
 * flip. What is left is ONE unknown -- how the case is rotated about the screen
 * normal relative to the sensor's axes -- and one unknown is something a single
 * measurement can actually settle.
 *
 * So this file has exactly two constants that came from the board rather than
 * from physics, both named, both in one place, and a test that pins the rest.
 *
 * TILT COMPENSATION FALLS OUT FOR FREE, which the old one never had: the field
 * is projected onto the true horizontal plane rather than onto the sensor's
 * x-y, so a bearing read at an angle is still a bearing.
 */
#ifndef MAG_HEADING_H
#define MAG_HEADING_H

#include <stdbool.h>

/* HOW THE CASE IS SCREWED TO THE BOARD: the bearing this reports when the
 * magnetometer's reference axis is the one pointing at magnetic north.
 *
 * The one number here that geometry cannot supply and a host test cannot
 * check. Measured against a phone, twice, with the phone well away -- a phone
 * held against this device is a magnet and every reading taken that way was of
 * the phone's own speaker as much as the earth:
 *
 *      phone 151    this 65     +86
 *      phone 240    this 147    +93
 *
 * Constant, which is a rotation and not a reflection -- so the handedness in
 * mag_heading.c is right and only this angle was missing. The residual few
 * degrees are the soft iron the calibration deliberately does not correct. */
#define MAG_CASE_OFFSET_DEG 90.0f

/* Everything the caller gets, in one go, because the tilt is worth showing:
 * a compass held at 40 degrees is being read wrong by a person, not by the
 * arithmetic, and only the screen can say so. */
typedef struct {
    float heading_deg;   /* 0 = magnetic north, 90 = east. Clockwise from above */
    float tilt_deg;      /* how far off flat, 0 when level */
    bool  valid;         /* false in free fall, or with a field of no length */
} mag_heading_t;

/* `mag` is the CALIBRATED field (magcal_apply already applied) in the
 * magnetometer's own axes; `accel` is what board_read_accel returns, in the
 * accelerometer's. They are different frames on this part and this is where
 * that is reconciled -- see MAG_TO_ACCEL in the implementation. */
mag_heading_t mag_heading(const float mag[3], const float accel[3]);

#endif /* MAG_HEADING_H */
