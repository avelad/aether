/*
 * os_magcal — the one screen that calibrates the compass.
 *
 * The arithmetic, the sampling and the stored result are svc_motion's; this is
 * the card a person follows while it runs.
 *
 * IT LIVES HERE AND NOT IN THE COMPASS because two callers need it and neither
 * of them is the compass: first-run setup does it once so the compass works the
 * first time it is opened, and Settings offers it again for when it drifts. The
 * app itself just reads the result.
 */
#ifndef OS_MAGCAL_H
#define OS_MAGCAL_H

#include <stdbool.h>

/* Load the stored calibration (svc_motion_init). Once at boot, before anything
 * reads it. */
void os_magcal_init(void);

/* False until a run has succeeded — first-run setup uses this to decide
 * whether to offer the step at all, and Settings to label it. */
bool os_magcal_is_calibrated(void);

/* Open the guided calibration.
 *
 * Acquires svc_motion (which holds the IMU awake) and the screen for the
 * duration of a run, then gives both back — the magnetometer is asleep unless
 * something holds it (os_power), so a screen that did not would sample a
 * sensor that was not running and fail every time.
 *
 * `done` is called with true when a calibration was stored. `allow_skip` puts a
 * Skip button on the card, which first-run setup wants and Settings does not.
 */
void os_magcal_open(void (*done)(bool ok), bool allow_skip);

#endif /* OS_MAGCAL_H */
