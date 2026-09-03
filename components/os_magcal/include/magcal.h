/*
 * magcal — hard-iron calibration for a three-axis magnetometer.
 *
 * Pure: no LVGL, no NVS, no clock. The device half lives in os_magcal.h.
 * Kept separate so the arithmetic can be tested on a host, which matters here
 * because a calibration that is subtly wrong does not crash — it points north
 * at the wrong wall, and nobody can tell by looking.
 *
 * WHICH IS EXACTLY WHAT HAPPENED. This took the centre from the min and max of
 * each axis, and that is only the centre if the extremes were actually reached.
 * On the device it stored a centre of (76.5, -3.7) where a fit over the same
 * sensor's samples gives (5.1, -46.6): a swing that satisfied the old check
 * without ever visiting the far side of the circle. Worse, it took a per-axis
 * "soft iron" scale from the same half-ranges, so x was divided by 30.9 and y
 * by 10.2 -- a three-to-one squash that does not merely offset the heading, it
 * makes the needle crawl through some directions and race through others.
 *
 * SO: A SPHERE, FIT BY LEAST SQUARES, AND NO SOFT IRON.
 *
 * The centre comes from every sample rather than from four lucky ones, and it
 * comes with a residual, which is the number that says whether the run is worth
 * keeping. Soft-iron correction needs a full ellipsoid fit and a partial one is
 * worse than none -- heading is unchanged by a uniform scale, so the scale is
 * the fitted radius on all three axes and does nothing but normalise.
 *
 * WHAT IS CHECKED, AND WHY EACH ONE IS HERE. Every gate below was kept because
 * it separates real good data from real bad data by a wide margin, measured on
 * this board: enough samples and enough swing, a RESIDUAL within a tenth of the
 * radius (a good sweep is 4.8%, one taken across a desk 25%), and the two
 * halves of the gesture AGREEING about where the centre is (0.97% against 54%
 * for the desk and 47% for a device lying still).
 *
 * WHAT IS NOT CHECKED, AFTER TWO ATTEMPTS: how far round the turn went.
 *
 * It ought to matter, and it does -- but not for the reason it seemed to. A
 * least-squares fit recovers the centre from a short arc perfectly well; on
 * clean synthetic data a mere 45 degrees gives a heading good to 0.4. What a
 * fuller turn actually buys is protection from SOFT IRON, the squash this
 * deliberately does not correct: with the field's circle flattened by a tenth,
 * an eighth of a turn leaves 10 degrees of error and a whole turn 3.1. The
 * residual is what sees that -- it climbs from 0.3% to 3.3% as the arc grows --
 * so the gate that matters is already here, and it only works on a long arc.
 *
 * Measuring the arc directly failed twice. Coverage about the FITTED centre
 * refuses every honest attempt: held flat, the traced circle is displaced along
 * the vertical by the field's dip, so it sits off to one side of the sphere's
 * centre and subtends barely 200 degrees however long you turn. Coverage about
 * the sample CENTROID has the opposite fault: a still device's noise scatters
 * through ten sectors of twelve, so it cannot tell a turn from a table. A test
 * that cannot separate good from bad is not a test, and shipping one is how
 * this feature broke in the first place.
 *
 * So a short sweep is accepted and is worse, the progress bar rewards turning
 * further, and this comment is where that trade is written down.
 */
#ifndef MAGCAL_H
#define MAGCAL_H

#include <stdbool.h>

/* Samples kept for the fit. Not every sample: they are decimated so the set
 * stays spread over the whole run rather than crowding into its last second,
 * which is what a plain ring buffer would do. 192 x 3 floats is 2.3 KB. */
#define MAGCAL_KEEP 192

/* DOES THE GESTURE AGREE WITH ITSELF?
 *
 * The centre is fitted twice more -- once from the even samples, once from the
 * odd -- and the two answers are compared. If the first half of the wave and
 * the second half put north in the same place, the centre is pinned; if they
 * do not, it is not, and no amount of residual will say so.
 *
 * THIS REPLACED A COVERAGE TEST, which was the wrong question honestly asked.
 * It counted how much of the circle the samples wrapped around the fitted
 * centre, on the reasoning that a fit needs to go round. But a device held
 * flat traces a circle displaced along the vertical by the field's dip -- about
 * 31 uT of the 37 here -- so the locus sits off to one side of the sphere's
 * centre and subtends barely 200 degrees however long you turn. It refused
 * every honest attempt, repeatedly, on a board whose fit was good to a
 * microtesla.
 *
 * Measured on this board: a real sweep splits to 0.97% of the radius, the desk
 * sweep to 54%, and a device lying still to 47%. Five per cent is a line with
 * a factor of five of daylight either side.
 *
 * IN THREE DIMENSIONS, not two. Held flat and spun, the samples are a circle
 * rather than a sphere, so the vertical centre is barely constrained -- and the
 * heading now removes the component along gravity, which means it uses that
 * centre. The sweep quoted above splits at 0.97% on x and y and 6.7% in three,
 * and the compass it produced wandered exactly as much as that suggests. What
 * this asks for is therefore a gesture that TUMBLES the device rather than one
 * that turns it on the spot. */
#define MAGCAL_MAX_SPLIT_FRAC 0.05f

/* Below this the fit is describing noise rather than a field. */
#define MAGCAL_MIN_SAMPLES 60

/* A floor on the swing before fitting is even attempted. Not a test of
 * anything -- the old code used exactly this as its test and that is how a
 * quarter-turn became a stored calibration -- just a way to avoid fitting a
 * sphere to a table forty times a second. */
#define MAGCAL_MIN_SPAN_UT 25.0f

/* How far a sample may sit from the fitted sphere before the run is refused,
 * as a FRACTION OF THE RADIUS rather than an absolute figure.
 *
 * Absolute was the wrong choice and it showed up immediately: what the sphere
 * is being fitted to is not a sphere but a slightly squashed one -- the steel
 * in the device distorts the field, which is the soft iron this deliberately
 * does not try to correct -- so the residual scales with how big the field
 * reads, not with anything fixed. A tenth is loose enough for that squash and
 * still an order of magnitude tighter than the 19% the desk sweep produced. */
#define MAGCAL_MAX_RESIDUAL_FRAC 0.10f

typedef struct {
    float    kept[MAGCAL_KEEP][3];
    int      n_kept;
    int      samples;
    unsigned rng;                    /* reservoir sampling, kept deterministic */
    float    min[3];
    float    max[3];
} magcal_t;

void magcal_begin(magcal_t *c);
void magcal_feed(magcal_t *c, float x, float y, float z);

/* Worth trying a fit: enough samples, and enough swing that the sphere will
 * not be fitted to noise. Deliberately WEAK -- magcal_finish() is what decides,
 * because neither the coverage nor the residual is known until the centre is. */
bool magcal_ready(const magcal_t *c);

/* How much of the turn has been done, 0..100. What the progress bar shows: it
 * is coverage, not elapsed time, so standing still does not fill it. */
int magcal_progress(const magcal_t *c);

/* WHY a run was refused, because the two reasons want opposite things from the
 * person holding the device. "Keep turning" and "put down the magnet" are not
 * the same advice, and a screen that says the first when it means the second
 * has someone waving a device at a speaker until they give up. */
typedef enum {
    MAGCAL_OK = 0,
    MAGCAL_NEED_MORE,       /* not enough yet: keep going */
    MAGCAL_NEED_TURN,       /* fits, but the sweep did not go round */
    MAGCAL_INTERFERENCE,    /* went round, and the field was not uniform */
    MAGCAL_DEGENERATE,      /* no sphere at all: samples in a line or a point */
} magcal_result_t;

/* Fit, and judge. Leaves the outputs untouched unless it returns MAGCAL_OK, so
 * a failed run cannot quietly replace a good calibration.
 *
 * Both refusals earn their keep on real data from this board: the sweep that
 * produced the calibration this file was rewritten to prevent covers eleven
 * sectors and fits to 26 uT, because it was taken across a desk where the field
 * is not uniform. Coverage alone would have accepted it. */
magcal_result_t magcal_finish(const magcal_t *c, float offset[3], float scale[3]);

/* The last fit's numbers, for a log line or a diagnostics screen. Filled by
 * magcal_finish() whether it accepted or refused -- refusing is exactly when
 * they are worth reading. */
typedef struct {
    float centre[3];
    float radius;
    float residual;       /* mean |distance to the sphere|, in uT */
    float split;          /* how far the two halves' centres are apart, in uT */
    int   samples;
} magcal_fit_t;

void magcal_last_fit(const magcal_t *c, magcal_fit_t *out);

/* Apply a stored calibration. Safe with offset={0,0,0}, scale={1,1,1}. */
void magcal_apply(const float raw[3], const float offset[3],
                  const float scale[3], float out[3]);

#endif /* MAGCAL_H */
