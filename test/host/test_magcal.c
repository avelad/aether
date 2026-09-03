/* magcal — the arithmetic that decides where north is.
 *
 * WHY THIS FILE EXISTS AT ALL. magcal.h has said since it was written that the
 * arithmetic is kept host-testable "because a calibration that is subtly wrong
 * does not crash — it points north at the wrong wall, and nobody can tell by
 * looking". There were no tests. It pointed north at the wrong wall.
 *
 * So two of the fixtures below are not synthetic. They are samples logged off
 * the board: the sweep whose result had to be thrown away, and the same device
 * lying still on the table. Both must be REFUSED, and each is refused for a
 * different reason, which is the whole argument for having two checks.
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
        printf("  FAIL: %s -> %.2f, want %.2f +- %.2f\n", m, got, want, tol);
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

static void feed_all(magcal_t *c, const float (*pts)[3], int n)
{
    for (int i = 0; i < n; i++) magcal_feed(c, pts[i][0], pts[i][1], pts[i][2]);
}

/* A device turned flat through `turn` radians. The field is uniform, dipped
 * like the real one, and offset by a hard iron the calibration has to find. */
#define OFF_X   5.0f
#define OFF_Y (-47.0f)
#define OFF_Z (-55.0f)

/* Soft iron: how much the Y axis of the traced circle is squashed. One is a
 * perfect sphere, which no real device is. */
static float squash_y = 1.0f;

static void sweep(magcal_t *c, float turn, int n, float noise)
{
    const float R = 37.0f, inc = 0.9599f;    /* Earth's field, as this board reads it */      /* 55 degrees of dip */
    unsigned seed = 12345;
    for (int i = 0; i < n; i++) {
        const float a = turn * (float)i / (float)n;
        /* A cheap repeatable jitter: the point is that noise does not move the
         * answer, not that it is Gaussian. */
        seed = seed * 1103515245u + 12345u;
        const float j = noise * (((float)((seed >> 16) & 0xFF) / 255.0f) - 0.5f);
        magcal_feed(c,
                    OFF_X + R * cosf(inc) * cosf(a) + j,
                    OFF_Y + squash_y * R * cosf(inc) * sinf(a) - j,
                    OFF_Z - R * sinf(inc) + j);
    }
}

static void test_full_turn(void)
{
    printf("A whole turn is found, hard iron and all\n");
    magcal_t c;
    magcal_begin(&c);
    sweep(&c, 6.2832f, 200, 1.0f);

    CHECK(magcal_ready(&c), "worth fitting");
    float off[3], sc[3];
    CHECK(magcal_finish(&c, off, sc) == MAGCAL_OK, "and the fit is accepted");
    /* X and Y are what a heading is made of, and they are what the fit pins
     * down. Z is not checked here -- see the note in magcal.c: held flat, the
     * samples are a circle and the vertical centre is not observable. */
    near(off[0], OFF_X, 2.0f, "hard iron on X");
    near(off[1], OFF_Y, 2.0f, "hard iron on Y");
    CHECK(sc[0] == sc[1] && sc[1] == sc[2], "one scale, so no angle is bent");
    CHECK(sc[0] > 1.0f, "and it is a real radius");
}

/* The worst heading error anywhere on the circle, given a recovered centre.
 * This is the number the whole component exists to keep small, and it is what
 * the arc threshold should be chosen by -- not by taste. */
static float worst_heading_error(const float off[3])
{
    const float R = 37.0f * cosf(0.9599f);
    float worst = 0;
    for (int d = 0; d < 360; d += 5) {
        const float a = (float)d * 3.14159265f / 180.0f;
        const float mx = OFF_X + R * cosf(a), my = OFF_Y + squash_y * R * sinf(a);
        float err = fabsf(atan2f(my - off[1], mx - off[0]) - a);
        while (err > 3.14159265f) err = fabsf(err - 6.2831853f);
        if (err > worst) worst = err;
    }
    return worst * 180.0f / 3.14159265f;
}

static void test_short_sweeps(void)
{
    printf("A short sweep still finds the centre -- and soft iron is what it costs\n");

    /* THE ARC IS NOT WHAT DETERMINES THE CENTRE. A least-squares sphere does
     * not need the extremes the old min/max fit did, so even an eighth of a
     * turn recovers a clean field's centre to a fraction of a degree. This is
     * measured rather than assumed, because two versions of this component
     * refused honest sweeps on the belief that it was false. */
    for (int eighths = 1; eighths <= 8; eighths++) {
        magcal_t c;
        magcal_begin(&c);
        sweep(&c, 6.2832f * (float)eighths / 8.0f, 300, 1.0f);
        float off[3], sc[3];
        if (magcal_finish(&c, off, sc) != MAGCAL_OK) continue;   /* span floor */
        char msg[80];
        snprintf(msg, sizeof msg, "%d/8 of a turn puts every bearing within a degree", eighths);
        CHECK(worst_heading_error(off) < 1.0f, msg);
    }

    /* WHAT A FULLER TURN IS FOR. Squash the circle -- soft iron, which this
     * does not correct -- and the error a short arc leaves is several times the
     * error a long one does, because only a long arc shows the fit that the
     * shape is not a circle. The residual is the number that notices. */
    float short_err = 0, long_err = 0;
    for (int pass = 0; pass < 2; pass++) {
        magcal_t c;
        magcal_begin(&c);
        squash_y = 0.90f;
        sweep(&c, pass ? 6.2832f : 6.2832f / 4.0f, 300, 1.0f);
        float off[3], sc[3];
        magcal_fit_t f;
        magcal_last_fit(&c, &f);
        const float e = (magcal_finish(&c, off, sc) == MAGCAL_OK)
                            ? worst_heading_error(off)
                            : worst_heading_error(f.centre);
        if (pass) long_err = e; else short_err = e;
    }
    squash_y = 1.0f;
    CHECK(long_err < short_err * 0.6f, "a whole turn roughly halves what soft iron costs");
}

static void test_still_device(void)
{
    printf("A device lying on the table has not been calibrated\n");
    magcal_t c;
    magcal_begin(&c);
    feed_all(&c, ON_THE_TABLE, (int)(sizeof ON_THE_TABLE / sizeof ON_THE_TABLE[0]));

    /* THE OLD BAR REACHED THE END ON THIS, because it measured how far the
     * field had swung and noise swings. The bar now tracks whether the two
     * halves of the gesture agree, and on noise they do not: 47% of the
     * radius apart. */
    CHECK(magcal_progress(&c) < 100, "the bar does not fill on noise");
    float off[3], sc[3];
    CHECK(magcal_finish(&c, off, sc) != MAGCAL_OK, "and nothing is stored");
}

static void test_the_desk(void)
{
    printf("The sweep that pointed north at the wrong wall\n");
    magcal_t c;
    magcal_begin(&c);
    feed_all(&c, DESK_SWEEP, (int)(sizeof DESK_SWEEP / sizeof DESK_SWEEP[0]));

    /* This one goes round -- it covers eleven of the twelve sectors -- so
     * coverage alone would take it. What it does not do is lie on a sphere:
     * swept across a desk, the field is not the same at both ends of the
     * gesture, and the fit misses the samples by 26 uT. That is the residual's
     * whole job. */
    float off[3], sc[3];
    CHECK(magcal_finish(&c, off, sc) == MAGCAL_INTERFERENCE,
          "a field that is not uniform is not a calibration, and says so");
}

static void test_apply(void)
{
    printf("Applying one changes the offset and not the angle\n");
    const float off[3] = {5.0f, -47.0f, -55.0f};
    const float one[3] = {1.0f, 1.0f, 1.0f};
    const float big[3] = {137.0f, 137.0f, 137.0f};
    const float raw[3] = {5.0f + 30.0f, -47.0f + 40.0f, 0.0f};

    float a[3], b[3];
    magcal_apply(raw, off, one, a);
    magcal_apply(raw, off, big, b);
    near(a[0], 30.0f, 0.01f, "hard iron comes off X");
    near(a[1], 40.0f, 0.01f, "hard iron comes off Y");
    /* The heading is what everything above this cares about, and a uniform
     * scale leaves it exactly where it was. */
    near(atan2f(a[1], a[0]), atan2f(b[1], b[0]), 1e-5f, "the scale moves no angle");

    /* The identity has to be safe: it is what an uncalibrated device applies. */
    const float zero[3] = {0, 0, 0};
    magcal_apply(raw, zero, one, a);
    near(a[0], raw[0], 0.01f, "no calibration is no change");
}

int main(void)
{
    printf("magcal host tests\n");
    test_full_turn();
    test_short_sweeps();
    test_still_device();
    test_the_desk();
    test_apply();
    if (fails) { printf("%d FAILED\n", fails); return 1; }
    printf("magcal: all pass\n");
    return 0;
}
