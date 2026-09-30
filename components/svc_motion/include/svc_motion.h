/*
 * svc_motion — attitude, magnetic heading and compass calibration, computed
 * off the UI task.
 *
 * WHY A TASK. The compass used to read the IMU from an LVGL timer every
 * 150 ms. A gyro has to be integrated at a steady rate or the attitude drifts,
 * and the V2/AIR's BHI260AP is a FIFO drained over I2C -- neither belongs on
 * the task that draws the screen (and an I2C wait there is a stutter). So one
 * task samples at 50 Hz, runs the fusion and the calibration, and publishes a
 * snapshot; the Compass, the Level and the calibration screen only read it.
 * This is the shape of LILYGO's own CompassSession (lilygobox-espidf 5db8622).
 *
 * Users acquire it while they are on screen. Acquiring holds the IMU awake
 * (os_power_imu_hold); releasing the last hold lets it sleep again and parks
 * the task. Acquire, release and the calibration calls are for the UI task.
 */
#ifndef SVC_MOTION_H
#define SVC_MOTION_H

#include <stdbool.h>
#include <stdint.h>

#include "magcal.h"

typedef enum {
    MOTION_CAL_IDLE,        /* not running */
    MOTION_CAL_COLLECTING,  /* a run is in progress */
    MOTION_CAL_DONE,        /* the last run stored a result */
    MOTION_CAL_FAILED,      /* the last run timed out; the old result stands */
} motion_cal_run_t;

typedef struct {
    bool  imu;              /* the sensor is answering */

    bool  attitude_valid;
    float up[3];            /* filtered gravity direction, board frame (board.h) */
    float pitch_deg, roll_deg;

    bool  heading_valid;    /* calibrated, and the field is recent */
    float heading_deg;      /* magnetic bearing of the board's +X, clockwise */

    bool  calibrated;       /* a calibration is stored and in use */
    motion_cal_run_t cal;
    int   cal_progress;     /* 0..100 during a run */
    bool  cal_checking;     /* a good fit is being confirmed */
    magcal_eval_t cal_why;  /* what the latest evaluation said */
    bool  cal_save_failed;  /* in use, but NVS refused it */
} motion_state_t;

/* Load the stored calibration. Once, at boot, before anything asks. */
void svc_motion_init(void);

void svc_motion_acquire(void);
void svc_motion_release(void);

/* The latest snapshot. Cheap, never blocks for longer than a copy. */
void svc_motion_get(motion_state_t *out);

bool svc_motion_calibrated(void);

/* Start a calibration run, or abandon one (the previous result stands). */
void svc_motion_cal_start(void);
void svc_motion_cal_cancel(void);

#endif /* SVC_MOTION_H */
