#include "magcal.h"

#include <math.h>
#include <string.h>

void magcal_begin(magcal_t *c)
{
    if (!c) return;
    memset(c, 0, sizeof *c);
    c->rng = 2463534242u;
    for (int i = 0; i < 3; i++) { c->min[i] = 1e9f; c->max[i] = -1e9f; }
}

void magcal_feed(magcal_t *c, float x, float y, float z)
{
    if (!c) return;
    const float v[3] = {x, y, z};
    for (int i = 0; i < 3; i++) {
        if (v[i] < c->min[i]) c->min[i] = v[i];
        if (v[i] > c->max[i]) c->max[i] = v[i];
    }
    c->samples++;

    /* A RESERVOIR, so the set describes the whole gesture.
     *
     * The obvious "keep every k-th sample" does not: with k derived from the
     * count, the early slots are written once and never revisited while the
     * later ones fight over the recent samples, so the set ends up being the
     * first five seconds plus a sliding window. On a sweep whose first five
     * seconds only cover half the circle, that is what the coverage test sees,
     * for ever, however long the person keeps turning.
     *
     * Reservoir sampling gives every sample of the run the same chance of being
     * in the set. The generator is a plain LCG carried in the struct rather
     * than rand(), so a test run twice gives the same answer twice. */
    if (c->n_kept < MAGCAL_KEEP) {
        memcpy(c->kept[c->n_kept++], v, sizeof v);
    } else {
        c->rng = c->rng * 1103515245u + 12345u;
        const unsigned j = (c->rng >> 8) % (unsigned)c->samples;
        if (j < (unsigned)MAGCAL_KEEP) memcpy(c->kept[j], v, sizeof v);
    }
}

static bool fit(const magcal_t *c, magcal_fit_t *f);

bool magcal_ready(const magcal_t *c)
{
    if (!c || c->samples < MAGCAL_MIN_SAMPLES) return false;
    for (int i = 0; i < 2; i++)
        if (c->max[i] - c->min[i] < MAGCAL_MIN_SPAN_UT) return false;
    return true;
}

int magcal_progress(const magcal_t *c)
{
    if (!c) return 0;
    /* Samples first, because below that there is nothing to fit and the bar
     * would jump about on noise. */
    int p = c->samples * 100 / MAGCAL_MIN_SAMPLES;
    if (p > 100) p = 100;

    /* Then the thing that actually decides: how close the two halves are to
     * agreeing. A bar driven by elapsed time reaches the end whatever you did;
     * this one only fills when the answer has stopped moving. */
    magcal_fit_t f;
    if (c->samples >= MAGCAL_MIN_SAMPLES && fit(c, &f) && f.radius > 0) {
        const float want = MAGCAL_MAX_SPLIT_FRAC * f.radius;
        int q = (f.split <= want) ? 100 : (int)(100.0f * want / f.split);
        if (q < 0) q = 0;
        if (q < p) p = q;
    }
    return p;
}

/* |p - centre| = r, rearranged into something linear:
 *
 *     2 p.c - |c|^2 + r^2 = |p|^2
 *
 * with the unknowns (cx, cy, cz, k = r^2 - |c|^2). Four normal equations,
 * solved by Gauss-Jordan with partial pivoting -- four by four, so the cost of
 * doing it properly is nothing and the alternative is a singular matrix read as
 * an answer. */
static bool solve4(float A[4][5], float out[4])
{
    for (int i = 0; i < 4; i++) {
        int piv = i;
        for (int r = i + 1; r < 4; r++)
            if (fabsf(A[r][i]) > fabsf(A[piv][i])) piv = r;
        if (fabsf(A[piv][i]) < 1e-6f) return false;      /* degenerate geometry */
        if (piv != i) for (int col = 0; col < 5; col++) {
            float t = A[i][col]; A[i][col] = A[piv][col]; A[piv][col] = t;
        }
        for (int r = 0; r < 4; r++) {
            if (r == i) continue;
            const float f = A[r][i] / A[i][i];
            for (int col = i; col < 5; col++) A[r][col] -= f * A[i][col];
        }
    }
    for (int i = 0; i < 4; i++) out[i] = A[i][4] / A[i][i];
    return true;
}

/* Fit a sphere to every `stride`-th sample starting at `first`. Stride 1 is
 * the whole set; 2 with first 0 and 1 are the two halves the split test
 * compares. Writes the centre and radius; the residual is the caller's, since
 * only the full fit wants it. */
static bool solve_sphere(const magcal_t *c, int first, int stride,
                         float centre[3], float *radius)
{
    int n = 0;
    float mx = 0, my = 0, mz = 0;
    for (int i = first; i < c->n_kept; i += stride) {
        mx += c->kept[i][0]; my += c->kept[i][1]; mz += c->kept[i][2];
        n++;
    }
    if (n < 8) return false;
    mx /= (float)n; my /= (float)n; mz /= (float)n;

    /* Centred on the samples' own mean before fitting. The normal equations
     * are conditioned on the magnitude of the coordinates, and a field sitting
     * a hundred microtesla off the origin makes the |p|^2 terms swamp the
     * linear ones in single precision. */
    float A[4][5] = {{0}};
    for (int i = first; i < c->n_kept; i += stride) {
        const float px = c->kept[i][0] - mx;
        const float py = c->kept[i][1] - my;
        const float pz = c->kept[i][2] - mz;
        const float row[4] = {2 * px, 2 * py, 2 * pz, 1.0f};
        const float rhs = px * px + py * py + pz * pz;
        for (int r = 0; r < 4; r++) {
            for (int col = 0; col < 4; col++) A[r][col] += row[r] * row[col];
            A[r][4] += row[r] * rhs;
        }
    }

    float sol[4];
    if (!solve4(A, sol)) return false;
    const float r2 = sol[3] + sol[0] * sol[0] + sol[1] * sol[1] + sol[2] * sol[2];
    if (!(r2 > 1.0f)) return false;                  /* NaN-safe: a sphere with no size */

    centre[0] = mx + sol[0];
    centre[1] = my + sol[1];
    centre[2] = mz + sol[2];
    *radius = sqrtf(r2);
    return true;
}

/* The fit itself, without the judging: centre, radius, residual and how well
 * the gesture agrees with itself. Separated so magcal_last_fit() can report the
 * same numbers a refusal was based on -- a refusal with no numbers is the state
 * this component was in when it was silently wrong. */
static bool fit(const magcal_t *c, magcal_fit_t *f)
{
    if (!c || !f) return false;
    memset(f, 0, sizeof *f);
    f->samples = c->samples;
    if (c->n_kept < 16) return false;

    if (!solve_sphere(c, 0, 1, f->centre, &f->radius)) return false;

    for (int i = 0; i < c->n_kept; i++) {
        const float dx = c->kept[i][0] - f->centre[0];
        const float dy = c->kept[i][1] - f->centre[1];
        const float dz = c->kept[i][2] - f->centre[2];
        f->residual += fabsf(sqrtf(dx * dx + dy * dy + dz * dz) - f->radius);
    }
    f->residual /= (float)c->n_kept;

    /* THE TWO HALVES, INTERLEAVED. Even and odd rather than first and second:
     * both halves then cover the same gesture, so a disagreement means the
     * centre is genuinely loose and not merely that the wave changed shape
     * halfway through.
     *
     * ALL THREE AXES, INCLUDING THE VERTICAL. This compared x and y only, on
     * the reasoning that a heading is made of those two -- true of a compass
     * that reads the sensor's own x and y, and false of one that removes the
     * component along gravity first. mag_heading.c does the latter, so a wrong
     * vertical centre leaks into the bearing the moment the device is tilted,
     * and tilted is how a compass is held.
     *
     * It is not a theoretical worry. The sweep that passed this test at 0.97%
     * on x and y splits at 6.7% in three dimensions, and the compass it
     * produced was lazy in some directions and jumpy in others -- which is what
     * a vertical centre out by two radii looks like from the outside. */
    float ca[3], cb[3], ra, rb;
    if (!solve_sphere(c, 0, 2, ca, &ra) || !solve_sphere(c, 1, 2, cb, &rb)) {
        f->split = f->radius;                        /* cannot agree with itself at all */
        return true;
    }
    const float sx = ca[0] - cb[0], sy = ca[1] - cb[1], sz = ca[2] - cb[2];
    f->split = sqrtf(sx * sx + sy * sy + sz * sz);
    return true;
}

void magcal_last_fit(const magcal_t *c, magcal_fit_t *out)
{
    if (out) (void)fit(c, out);
}

magcal_result_t magcal_finish(const magcal_t *c, float offset[3], float scale[3])
{
    if (!c || !offset || !scale) return MAGCAL_NEED_MORE;
    if (!magcal_ready(c)) return MAGCAL_NEED_MORE;

    magcal_fit_t f;
    if (!fit(c, &f)) return MAGCAL_DEGENERATE;

    /* THE FIT DESCRIBES THE SAMPLES, OR IT DESCRIBES NOTHING. A sweep taken
     * past something magnetic fits a sphere the field never lay on, and this is
     * the only thing that notices. Relative to the radius: see the note on
     * MAGCAL_MAX_RESIDUAL_FRAC. */
    if (!(f.residual <= MAGCAL_MAX_RESIDUAL_FRAC * f.radius))
        return MAGCAL_INTERFERENCE;

    /* IS THE CENTRE PINNED? A good fit over part of a sphere is still a good
     * fit -- the residual has nothing to say about it -- and the centre it
     * produces is right only where the samples were. Two halves that disagree
     * about where north is have not finished moving. */
    if (!(f.split <= MAGCAL_MAX_SPLIT_FRAC * f.radius)) return MAGCAL_NEED_TURN;

    offset[0] = f.centre[0];
    offset[1] = f.centre[1];
    offset[2] = f.centre[2];
    /* NO SOFT IRON. One scale on all three axes leaves every angle exactly
     * where the sphere put it and only normalises the magnitude; a per-axis
     * scale from anything less than a full ellipsoid fit bends the heading,
     * which is the one thing this must not do.
     *
     * The radius is not a measurement of anything. Held flat -- which is how a
     * compass is held -- the samples lie on a CIRCLE, so the vertical centre
     * and the radius trade off against each other freely and both come out
     * wherever the arithmetic likes. Heading does not care: it is an angle, and
     * an angle is unchanged by scaling. Nothing else may read this as a field
     * strength. */
    scale[0] = scale[1] = scale[2] = f.radius;
    return MAGCAL_OK;
}

void magcal_apply(const float raw[3], const float offset[3],
                  const float scale[3], float out[3])
{
    if (!raw || !offset || !scale || !out) return;
    for (int i = 0; i < 3; i++) {
        float s = (scale[i] > 1e-6f || scale[i] < -1e-6f) ? scale[i] : 1.0f;
        out[i] = (raw[i] - offset[i]) / s;
    }
}
