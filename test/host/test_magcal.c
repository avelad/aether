/* magcal — the arithmetic that decides where north is.
 *
 * A calibration that is subtly wrong does not crash: it points north at the
 * wrong wall, and nobody can tell by looking. So the ellipsoid fit is decided
 * here, on synthetic gestures whose answer is known, and on two captures logged
 * off the board -- the sweep whose result sent the needle to the wrong wall,
 * and the device lying still -- which must both be REFUSED.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "magcal.h"

static int fails;
#define CHECK(c, m) do { if (!(c)) { printf("  FAIL: %s\n", m); fails++; } } while (0)

static void near(float got, float want, float tol, const char *m)
{
    if (fabsf(got - want) > tol) {
        printf("  FAIL: %s -> %.3f, want %.3f +- %.3f\n", m, got, want, tol);
        fails++;
    }
}

/* 150 samples off the board while the device was swept across a desk -- the
   run whose stored result sent the needle to the wrong wall. Every other one. */
static const float DESK_SWEEP[][3] = {
    {    89.0f,    -87.2f,     56.1f},
    {    88.7f,    -88.4f,     56.1f},
    {    87.3f,    -87.0f,     55.2f},
    {   125.7f,    -37.5f,     63.8f},
    {   123.5f,    -38.7f,     65.1f},
    {   124.5f,    -40.2f,     63.8f},
    {   123.6f,    -39.6f,     63.2f},
    {   125.9f,    -39.3f,     65.0f},
    {   125.9f,    -40.1f,     63.2f},
    {   100.7f,    -27.5f,     56.6f},
    {    39.2f,      5.2f,     34.1f},
    {    48.3f,     63.9f,    -17.9f},
    {    38.6f,     49.8f,     34.7f},
    {     7.2f,    207.6f,    -44.9f},
    {    72.2f,     49.2f,     39.9f},
    {    63.8f,      3.6f,     33.9f},
    {    32.1f,    -25.5f,     44.0f},
    {    42.5f,     -3.0f,     41.7f},
    {    49.8f,    -10.1f,     36.5f},
    {    76.7f,     19.4f,     52.2f},
    {     9.2f,    -13.4f,     15.2f},
    {    61.8f,    -56.1f,     61.7f},
    {    69.0f,    -72.8f,     59.3f},
    {    44.2f,    -24.2f,    100.4f},
    {    77.7f,   -150.0f,     48.9f},
    {    84.0f,   -127.5f,     -0.3f},
    {    97.2f,   -131.1f,     -5.2f},
    {   112.7f,   -124.4f,    -11.4f},
    {   112.8f,   -116.9f,    -29.0f},
    {   117.9f,   -134.2f,    -42.9f},
    {   121.5f,   -136.5f,    -53.9f},
    {   115.1f,   -158.9f,    -71.9f},
    {   114.2f,   -158.0f,    -63.8f},
    {    69.2f,    -80.1f,    -14.1f},
    {    37.4f,    -22.8f,     39.2f},
    {    54.0f,      5.2f,     34.8f},
    {    57.9f,     12.0f,     32.4f},
    {    65.2f,      8.6f,     27.3f},
    {    90.6f,      0.8f,     23.9f},
    {    92.9f,    -26.0f,     26.4f},
    {    91.4f,    -27.0f,     27.9f},
    {    91.4f,    -25.2f,     28.7f},
    {    92.7f,    -27.3f,     26.0f},
    {    92.9f,    -22.1f,     27.9f},
    {    91.4f,    -22.1f,     27.2f},
    {    90.6f,    -23.6f,     27.9f},
    {    91.1f,    -24.5f,     26.9f},
    {    90.9f,    -21.9f,     27.8f},
    {   107.7f,     -6.0f,     33.2f},
    {   105.6f,     -1.2f,     21.6f},
    {    98.1f,      6.5f,     20.7f},
    {    39.0f,    -16.2f,     34.2f},
    {    39.9f,    -12.9f,     34.8f},
    {    40.4f,    -12.6f,     34.5f},
    {    40.4f,    -12.2f,     36.3f},
    {    40.8f,    -12.8f,     35.4f},
    {    39.9f,    -12.2f,     35.9f},
    {    39.6f,    -11.7f,     36.6f},
    {    41.6f,    -12.0f,     34.2f},
    {    40.7f,    -12.9f,     34.1f},
    {   132.5f,    -21.0f,   -141.9f},
    {   110.9f,     21.5f,    -95.7f},
    {   105.9f,     24.5f,    -89.0f},
    {   103.5f,     27.6f,    -85.8f},
    {   113.6f,     26.0f,   -100.2f},
    {   115.1f,     19.1f,   -112.2f},
    {   111.8f,     21.8f,   -111.5f},
    {   109.2f,     21.8f,   -110.4f},
    {   110.0f,     24.0f,   -109.2f},
    {   108.0f,     22.5f,   -106.4f},
    {   108.0f,     24.0f,   -110.7f},
    {   108.0f,     24.0f,   -109.7f},
    {   104.4f,     24.5f,    -70.8f},
    {    68.0f,    -42.9f,     70.2f},
    {    67.2f,    -47.6f,     65.1f},
};

/* The same board left lying still. Under the old check this filled the
   progress bar to the end. */
static const float ON_THE_TABLE[][3] = {
    {    14.6f,   -117.0f,     63.3f},
    {    14.6f,   -117.0f,     64.1f},
    {    14.9f,   -116.3f,     64.4f},
    {    14.6f,   -116.7f,     63.0f},
    {    12.8f,   -116.3f,     61.5f},
    {    13.7f,   -117.9f,     65.0f},
    {    13.5f,   -116.7f,     61.2f},
    {    14.7f,   -117.2f,     61.7f},
    {    13.8f,   -118.2f,     63.3f},
    {    14.3f,   -115.5f,     62.6f},
    {    13.8f,   -116.7f,     63.0f},
    {    14.6f,   -117.0f,     61.8f},
    {    14.3f,   -116.3f,     62.3f},
    {    14.0f,   -115.4f,     62.7f},
    {    14.0f,   -116.4f,     61.4f},
    {    14.7f,   -117.2f,     63.5f},
    {    13.8f,   -116.7f,     62.6f},
    {    15.2f,   -115.4f,     62.4f},
    {    15.3f,   -117.8f,     62.3f},
    {    14.6f,   -117.0f,     62.3f},
    {    13.1f,   -117.0f,     64.8f},
    {    13.7f,   -117.2f,     62.1f},
    {    12.5f,   -118.4f,     61.4f},
    {    14.3f,   -116.7f,     63.0f},
    {    14.4f,   -116.1f,     63.9f},
};


/* The board's distortion, for the synthetic cases: hard iron well off the
 * origin, and a squash on two axes the way a nearby steel part leaves one. */
static const float OFFSET[3] = {32.0f, -51.0f, 18.0f};
static const float GAIN[3]   = {1.00f, 0.86f, 1.12f};
#define FIELD_UT 45.0f

static unsigned rng = 12345u;
static float noise(float amp)
{
    rng = rng * 1103515245u + 12345u;
    return amp * (((rng >> 8) & 0xffff) / 32768.0f - 1.0f);
}

/* What the sensor reads when the true field points along (theta, phi). */
static void raw_along(float theta, float phi, float amp, float out[3])
{
    const float d[3] = {cosf(phi) * cosf(theta), cosf(phi) * sinf(theta), sinf(phi)};
    for (int i = 0; i < 3; i++) out[i] = OFFSET[i] + GAIN[i] * FIELD_UT * d[i] + noise(amp);
}

typedef enum { TUMBLE, FLAT_TURN } gesture_t;

/* Feed a gesture at 25 Hz and run the checks at their own cadence, the way
 * svc_motion does. Returns the step reached and the time it took. */
static magcal_step_t run(gesture_t g, float amp, magcal_params_t *out, int64_t *took_ms)
{
    magcal_t c;
    magcal_begin(&c);
    int64_t next_check = 0;
    for (int64_t t = 0; t < MAGCAL_TIMEOUT_MS; t += 40) {
        const float s = (float)t / 1000.0f;
        float raw[3];
        if (g == TUMBLE)      /* a figure-of-eight that also turns over */
            raw_along(1.3f * s, 1.2f * sinf(0.7f * s), amp, raw);
        else                  /* round and round on the table */
            raw_along(1.3f * s, -0.95f, amp, raw);
        magcal_add(&c, raw, t);
        if (t >= next_check) {
            next_check = t + MAGCAL_CHECK_MS;
            if (magcal_check(&c, t, out) == MAGCAL_STEP_DONE) {
                if (took_ms) *took_ms = t;
                return MAGCAL_STEP_DONE;
            }
        }
    }
    return MAGCAL_STEP_WAIT;
}

static void test_tumble(void)
{
    printf("A tumble recovers the offset and the per-axis gain\n");
    magcal_params_t p;
    int64_t took = 0;
    CHECK(run(TUMBLE, 0.4f, &p, &took) == MAGCAL_STEP_DONE, "it finishes");
    CHECK(took < 30000, "within half the time allowed");
    for (int i = 0; i < 3; i++) near(p.offset[i], OFFSET[i], 1.5f, "offset");
    /* The scale normalises to the mean radius, so what must come out right is
     * the DIRECTION of the corrected field -- that is what a bearing is made
     * of. A run finishes as soon as it is good enough (about six seconds of
     * this gesture), so the gains are only as exact as that; the angle error
     * is the budget that has to hold. */
    float worst = 0, lo = 1e9f, hi = 0;
    for (int k = 0; k < 200; k++) {
        const float th = k * 0.7f, ph = sinf(k * 1.3f) * 1.4f;
        const float d[3] = {cosf(ph) * cosf(th), cosf(ph) * sinf(th), sinf(ph)};
        float raw[3], c[3];
        raw_along(th, ph, 0, raw);
        magcal_apply(&p, raw, c);
        const float l = sqrtf(c[0] * c[0] + c[1] * c[1] + c[2] * c[2]);
        const float cosang = (c[0] * d[0] + c[1] * d[1] + c[2] * d[2]) / l;
        const float ang = acosf(cosang > 1.0f ? 1.0f : cosang) * 57.29578f;
        if (ang > worst) worst = ang;
        if (l < lo) lo = l;
        if (l > hi) hi = l;
    }
    printf("  worst direction error %.2f deg, radius spread %.1f%%\n",
           (double)worst, (double)(100.0f * (hi - lo) / hi));
    /* The probe directions reach 80 degrees of elevation and the gesture only
     * 69, so part of this is extrapolation -- which is the honest test, since
     * nobody tumbles a device evenly. Measured: 2.1 degrees, 6.1 %. */
    CHECK(worst < 3.0f, "every direction within three degrees");
    CHECK((hi - lo) / hi < 0.08f, "corrected field round to 8%");

    /* Without calibration the same field is out by tens of degrees, which is
     * what makes the three degrees above worth having. */
    float raw_worst = 0;
    for (int k = 0; k < 200; k++) {
        const float th = k * 0.7f, ph = sinf(k * 1.3f) * 1.4f;
        const float d[3] = {cosf(ph) * cosf(th), cosf(ph) * sinf(th), sinf(ph)};
        float raw[3];
        raw_along(th, ph, 0, raw);
        const float l = sqrtf(raw[0] * raw[0] + raw[1] * raw[1] + raw[2] * raw[2]);
        const float ca = (raw[0] * d[0] + raw[1] * d[1] + raw[2] * d[2]) / l;
        const float ang = acosf(ca > 1.0f ? 1.0f : (ca < -1.0f ? -1.0f : ca)) * 57.29578f;
        if (ang > raw_worst) raw_worst = ang;
    }
    CHECK(raw_worst > 30.0f, "and uncalibrated it would be far off");
}

static void test_flat_turn(void)
{
    printf("Turning flat on the table is refused\n");
    /* The old calibrator stored this. On a circle the vertical offset is not
     * determined, and a tilted compass pays for whatever value it guessed. */
    magcal_params_t p;
    CHECK(run(FLAT_TURN, 0.4f, &p, NULL) != MAGCAL_STEP_DONE, "never finishes");
    magcal_t c;
    magcal_begin(&c);
    for (int64_t t = 0; t < 20000; t += 40) {
        float raw[3];
        raw_along(1.3f * (float)t / 1000.0f, -0.95f, 0.4f, raw);
        magcal_add(&c, raw, t);
    }
    magcal_params_t q;
    CHECK(magcal_evaluate(&c, &q, NULL) == MAGCAL_EVAL_NEED_TILT, "and asks for a tilt");
}

static void feed_fixture(magcal_t *c, const float (*pts)[3], int n)
{
    /* Logged at 20 Hz. */
    for (int i = 0; i < n; i++) magcal_add(c, pts[i], (int64_t)i * 50);
}

static void test_still_device(void)
{
    printf("A device lying on the table has not been calibrated\n");
    magcal_t c;
    magcal_begin(&c);
    feed_fixture(&c, ON_THE_TABLE, (int)(sizeof ON_THE_TABLE / sizeof ON_THE_TABLE[0]));
    /* Noise of a couple of uT: under the change a sample must show, so the
     * set does not grow past a handful. */
    CHECK(c.count < MAGCAL_MIN_SAMPLES, "noise does not fill the set");
    magcal_params_t p;
    CHECK(magcal_evaluate(&c, &p, NULL) == MAGCAL_EVAL_NEED_MORE, "so there is nothing to fit");
    CHECK(magcal_progress(&c) < 66, "and the bar stays in its first part");
}

static void test_the_desk(void)
{
    printf("The sweep that pointed north at the wrong wall\n");
    magcal_t c;
    magcal_begin(&c);
    feed_fixture(&c, DESK_SWEEP, (int)(sizeof DESK_SWEEP / sizeof DESK_SWEEP[0]));
    magcal_params_t p;
    const magcal_eval_t e = magcal_evaluate(&c, &p, NULL);
    CHECK(e != MAGCAL_EVAL_OK, "a field that is not uniform is not a calibration");
}

static void test_interference(void)
{
    printf("A magnet passed on the way round is noticed\n");
    magcal_t c;
    magcal_begin(&c);
    for (int64_t t = 0; t < 20000; t += 40) {
        const float s = (float)t / 1000.0f;
        float raw[3];
        raw_along(1.3f * s, 1.2f * sinf(0.7f * s), 0.4f, raw);
        /* A speaker, passed inside the window the ring still holds. */
        if (t > 15000 && t < 17500) raw[0] += 25.0f;
        magcal_add(&c, raw, t);
    }
    magcal_params_t p;
    CHECK(magcal_evaluate(&c, &p, NULL) == MAGCAL_EVAL_FIT_ERROR, "as a fit that misses");
}

static void test_pause(void)
{
    printf("Stopping resets the confirmation\n");
    magcal_t c;
    magcal_begin(&c);
    magcal_params_t p;
    int64_t t = 0;
    for (; t < 20000; t += 40) {
        const float s = (float)t / 1000.0f;
        float raw[3];
        raw_along(1.3f * s, 1.2f * sinf(0.7f * s), 0.4f, raw);
        magcal_add(&c, raw, t);
        if (t % MAGCAL_CHECK_MS == 0 && magcal_check(&c, t, &p) == MAGCAL_STEP_CHECKING &&
            c.stable == MAGCAL_STABLE_CHECKS - 1) break;
    }
    CHECK(c.stable == MAGCAL_STABLE_CHECKS - 1, "one check from done");
    /* The same data checked again must not count. */
    CHECK(magcal_check(&c, t + 10, &p) != MAGCAL_STEP_DONE, "the same samples do not finish it");
    CHECK(magcal_check(&c, t + MAGCAL_FRESH_MS + 100, &p) == MAGCAL_STEP_WAIT && c.stable == 0,
          "and a pause starts the count again");
}

static void test_apply_and_valid(void)
{
    printf("Apply, and what may be stored\n");
    const magcal_params_t p = {{5, -47, -55}, {1.0f, 1.2f, 0.9f}};
    const float raw[3] = {35, -7, -55};
    float o[3];
    magcal_apply(&p, raw, o);
    near(o[0], 30.0f, 0.001f, "offset then gain on X");
    near(o[1], 48.0f, 0.001f, "on Y");
    near(o[2], 0.0f, 0.001f, "on Z");
    magcal_apply(NULL, raw, o);
    near(o[0], raw[0], 0.001f, "no calibration is no change");
    CHECK(magcal_params_valid(&p), "a sane result is storable");
    magcal_params_t bad = p;
    bad.scale[2] = 3.0f;
    CHECK(!magcal_params_valid(&bad), "a gain of three is not");
    bad = p;
    bad.offset[0] = NAN;
    CHECK(!magcal_params_valid(&bad), "nor is a NaN");
}

int main(void)
{
    printf("magcal host tests\n");
    test_tumble();
    test_flat_turn();
    test_still_device();
    test_the_desk();
    test_interference();
    test_pause();
    test_apply_and_valid();
    if (fails) { printf("%d FAILED\n", fails); return 1; }
    printf("magcal: all pass\n");
    return 0;
}
