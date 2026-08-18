/*
 * os_magcal — the device half of the compass calibration: where it is stored,
 * and the one screen that performs it.
 *
 * IT LIVES HERE AND NOT IN THE COMPASS because two callers need it and neither
 * of them is the compass: first-run setup does it once so the compass works the
 * first time it is opened, and Settings offers it again for when it drifts. The
 * app itself just reads the result.
 */
#ifndef OS_MAGCAL_H
#define OS_MAGCAL_H

#include <stdbool.h>

/* Load the stored calibration. Call once at boot, before anything reads it. */
void os_magcal_init(void);

/* False until a run has succeeded — first-run setup uses this to decide
 * whether to offer the step at all, and Settings to label it. */
bool os_magcal_is_calibrated(void);

/* Correct a raw magnetometer sample. With nothing stored this is a copy, so
 * callers never need to know whether a calibration exists. */
void os_magcal_correct(const float raw[3], float out[3]);

/* Open the guided calibration.
 *
 * Powers the IMU for the duration and holds the screen awake, then puts both
 * back — the magnetometer is asleep whenever the screen is (os_power), so a
 * calibration screen that did not do this would sample a sensor that was not
 * running and fail every time.
 *
 * `done` is called with true when a calibration was stored. `allow_skip` puts a
 * Skip button on the card, which first-run setup wants and Settings does not.
 */
void os_magcal_open(void (*done)(bool ok), bool allow_skip);

#endif /* OS_MAGCAL_H */
