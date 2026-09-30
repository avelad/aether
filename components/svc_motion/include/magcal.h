/*
 * magcal — calibration of a three-axis magnetometer: hard iron, and the
 * per-axis half of soft iron.
 *
 * Pure: no FreeRTOS, no NVS, no clock of its own (the caller passes one), so
 * the arithmetic runs on a host and the tests in test/host/test_magcal.c decide
 * it rather than a desk.
 *
 * THE METHOD IS LILYGO'S, from their official firmware (lilygobox-espidf
 * 5db8622, compass_session.cpp), ported to C with the same constants. It
 * replaces a sphere fit that had two faults the official one does not:
 *
 *   - It asked for a turn, not a tumble. A device turned flat traces a CIRCLE,
 *     on which the vertical centre and the radius trade off freely, so the
 *     vertical offset came out wherever the arithmetic liked -- harmless while
 *     the device is flat, and wrong by exactly that much the moment it tilts.
 *     This one refuses until the directions it has seen span three dimensions
 *     (the covariance determinant below).
 *
 *   - One scale for all three axes. With the samples guaranteed to cover the
 *     sphere, a per-axis scale is safe to fit, and it takes out the squash a
 *     nearby steel part puts on one axis.
 *
 * What it still does not model is a ROTATED ellipsoid (the off-diagonal soft
 * iron). The official code stops there too.
 */
#ifndef MAGCAL_H
#define MAGCAL_H

#include <stdbool.h>
#include <stdint.h>

/* Samples kept. A ring: the newest replace the oldest, so the set follows the
 * gesture rather than freezing on its first seconds. */
#define MAGCAL_CAPACITY      128
/* Below this there is nothing to fit. */
#define MAGCAL_MIN_SAMPLES   32
/* A sample is kept only this long after the last one... */
#define MAGCAL_SAMPLE_MS     50
/* ...and only if the field moved this far since (uT). A device lying still
 * therefore fills nothing, which is the check the old bar lacked. */
#define MAGCAL_MIN_CHANGE_UT 2.0f
/* How often the caller should run magcal_check(). */
#define MAGCAL_CHECK_MS      250
/* Consecutive passing checks, each within the tolerances below of the first,
 * before a result is believed: one good fit can be a coincidence, four in a
 * row a second apart is the answer holding still. */
#define MAGCAL_STABLE_CHECKS 4
#define MAGCAL_STABLE_OFFSET_UT 1.5f
#define MAGCAL_STABLE_SCALE_FRAC 0.03f
/* Samples older than this mean the person stopped moving. */
#define MAGCAL_FRESH_MS      1500
/* The run gives up here. Success is decided by quality, never by time. */
#define MAGCAL_TIMEOUT_MS    60000

typedef struct {
    float offset[3];   /* hard iron, uT, in the frame the samples came in */
    float scale[3];    /* per-axis gain; corrected = (raw - offset) * scale */
} magcal_params_t;

/* Why the latest evaluation did not pass. The UI turns these into advice, and
 * the advice is opposite for two of them: MAGCAL_NEED_TILT wants more movement,
 * MAGCAL_FIT_ERROR wants the person to move AWAY from something. */
typedef enum {
    MAGCAL_EVAL_OK = 0,
    MAGCAL_EVAL_NEED_MORE,     /* too few samples */
    MAGCAL_EVAL_NEED_TILT,     /* directions too concentrated / no 3D solution */
    MAGCAL_EVAL_BAD_SHAPE,     /* no ellipsoid, or a scale out of 0.5..2 */
    MAGCAL_EVAL_FIELD_RANGE,   /* earth's field is 25..65 uT; this is not it */
    MAGCAL_EVAL_FIT_ERROR,     /* the samples do not lie on one surface */
} magcal_eval_t;

typedef struct {
    float    v[MAGCAL_CAPACITY][3];
    unsigned count;          /* how many of v are filled */
    unsigned next;           /* ring write position */
    unsigned updates;        /* samples ever added */
    unsigned checked;        /* `updates` at the last check */
    unsigned stable;         /* consecutive passing checks */
    int64_t  last_ms;        /* when the newest sample was added */
    magcal_params_t anchor;  /* the first of the current run of passing checks */
    magcal_eval_t   last;    /* the latest evaluation's verdict */
    float    rms;            /* its relative RMS error, -1 before any fit */
} magcal_t;

void magcal_begin(magcal_t *c);

/* Offer a raw sample (uT). Returns true when it was kept. */
bool magcal_add(magcal_t *c, const float raw[3], int64_t now_ms);

/* Fit what has been kept. Writes the candidate and the relative RMS error
 * (-1 when no fit was made). Stateless: the caller's state is not touched. */
magcal_eval_t magcal_evaluate(const magcal_t *c, magcal_params_t *out, float *rms);

typedef enum {
    MAGCAL_STEP_WAIT,       /* keep moving */
    MAGCAL_STEP_CHECKING,   /* a good fit, waiting for it to hold */
    MAGCAL_STEP_DONE,       /* *out holds the result */
} magcal_step_t;

/* Run once per MAGCAL_CHECK_MS. Evaluates only when new samples arrived since
 * the last call, so a pause does not count the same data twice towards
 * MAGCAL_STABLE_CHECKS; resets the count when the samples go stale. */
magcal_step_t magcal_check(magcal_t *c, int64_t now_ms, magcal_params_t *out);

/* 0..100 for a progress bar: samples first, then passing checks. It reaches
 * 100 only on the check that finishes the run. */
int magcal_progress(const magcal_t *c);

/* Correct one sample. NULL params is the identity. */
void magcal_apply(const magcal_params_t *p, const float raw[3], float out[3]);

/* Whether stored params are plausible at all -- guards NVS against a blob that
 * is the right size and the wrong thing. */
bool magcal_params_valid(const magcal_params_t *p);

#endif /* MAGCAL_H */
