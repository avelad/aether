#include "magcal.h"

#include <math.h>
#include <string.h>

void magcal_begin(magcal_t *c)
{
    if (!c) {
        return;
    }
    memset(c, 0, sizeof *c);
    c->last = MAGCAL_EVAL_NEED_MORE;
    c->rms = -1.0f;
}

bool magcal_add(magcal_t *c, const float raw[3], int64_t now_ms)
{
    if (!c || !raw) {
        return false;
    }
    float m2 = 0.0f;
    for (int i = 0; i < 3; i++) {
        if (!isfinite(raw[i])) {
            return false;
        }
        m2 += raw[i] * raw[i];
    }
    /* A dead bus reads zero and a saturated one reads nonsense; neither is a
     * point on the surface being fitted. */
    if (!(m2 > 0.01f && m2 < 1000000.0f)) {
        return false;
    }

    if (c->count != 0) {
        if (now_ms - c->last_ms < MAGCAL_SAMPLE_MS) {
            return false;
        }
        const unsigned prev = (c->next + MAGCAL_CAPACITY - 1) % MAGCAL_CAPACITY;
        float d2 = 0.0f;
        for (int i = 0; i < 3; i++) {
            const float d = raw[i] - c->v[prev][i];
            d2 += d * d;
        }
        /* A device held still repeats the same point, and a hundred copies of
         * one point outvote the rest of the gesture in a least-squares fit. */
        if (d2 < MAGCAL_MIN_CHANGE_UT * MAGCAL_MIN_CHANGE_UT) {
            return false;
        }
    }
    memcpy(c->v[c->next], raw, sizeof c->v[0]);
    c->next = (c->next + 1) % MAGCAL_CAPACITY;
    if (c->count < MAGCAL_CAPACITY) {
        c->count++;
    }
    c->updates++;
    c->last_ms = now_ms;
    return true;
}

/* Gauss-Jordan with partial pivoting on a 6x7 augmented matrix. A pivot small
 * against the largest diagonal term means the samples do not pin that
 * coefficient -- a flat turn leaves the vertical one free -- and that is a
 * refusal, not an answer. */
static bool solve6(float m[6][7], float x[6])
{
    float largest = 0.0f;
    for (int i = 0; i < 6; i++) {
        if (fabsf(m[i][i]) > largest) {
            largest = fabsf(m[i][i]);
        }
    }

    for (int col = 0; col < 6; col++) {
        int piv = col;
        for (int r = col + 1; r < 6; r++) {
            if (fabsf(m[r][col]) > fabsf(m[piv][col])) {
                piv = r;
            }
        }
        if (!isfinite(m[piv][col]) || fabsf(m[piv][col]) <= largest * 0.0001f) {
            return false;
        }
        if (piv != col) {
            for (int j = col; j < 7; j++) {
                const float t = m[col][j];
                m[col][j] = m[piv][j];
                m[piv][j] = t;
            }
        }
        const float div = m[col][col];
        for (int j = col; j < 7; j++) {
            m[col][j] /= div;
        }
        for (int r = 0; r < 6; r++) {
            if (r == col) {
                continue;
            }
            const float f = m[r][col];
            for (int j = col; j < 7; j++) {
                m[r][j] -= f * m[col][j];
            }
        }
    }
    for (int i = 0; i < 6; i++) {
        x[i] = m[i][6];
        if (!isfinite(x[i])) {
            return false;
        }
    }
    return true;
}

/* An axis-aligned ellipsoid:  a x^2 + b y^2 + c z^2 + d x + e y + f z = 1,
 * least squares over the kept samples, then judged. Every threshold here is
 * LILYGO's; the comments say what each one is for. */
/* Centred on the samples' mean and scaled to about one: the squared terms
 * would otherwise swamp the linear ones in single precision, with a field
 * sitting a hundred microtesla off the origin. */
#define MAGCAL_UNIT 50.0f
/* Least squares for k0 x^2 + k1 y^2 + k2 z^2 + k3 x + k4 y + k5 z = 1. */
static bool fit_quadric(const magcal_t *c, const float mean[3], float k[6])
{
    float m[6][7] = {{0}};
    for (unsigned n = 0; n < c->count; n++) {
        const float x = (c->v[n][0] - mean[0]) / MAGCAL_UNIT;
        const float y = (c->v[n][1] - mean[1]) / MAGCAL_UNIT;
        const float z = (c->v[n][2] - mean[2]) / MAGCAL_UNIT;
        const float t[6] = {x * x, y * y, z * z, x, y, z};
        for (int i = 0; i < 6; i++) {
            m[i][6] += t[i];
            for (int j = 0; j < 6; j++) {
                m[i][j] += t[i] * t[j];
            }
        }
    }
    return solve6(m, k);
}
/* The quadric as an axis-aligned ellipsoid: offset, radii and scales. */
static magcal_eval_t ellipsoid_shape(
    const float mean[3], const float k[6], magcal_params_t *out, float radius[3])
{
    float centre[3];
    float level = 1.0f;
    for (int i = 0; i < 3; i++) {
        if (!(k[i] > 0.0f)) {
            return MAGCAL_EVAL_BAD_SHAPE; /* not an ellipsoid */
        }
        centre[i] = -k[i + 3] / (2.0f * k[i]);
        level += k[i] * centre[i] * centre[i];
    }
    float strength = 0.0f;
    for (int i = 0; i < 3; i++) {
        radius[i] = MAGCAL_UNIT * sqrtf(level / k[i]);
        out->offset[i] = mean[i] + centre[i] * MAGCAL_UNIT;
        if (!isfinite(radius[i]) || !isfinite(out->offset[i]) || radius[i] < 10.0f || radius[i] > 150.0f) {
            return MAGCAL_EVAL_BAD_SHAPE;
        }
        strength += radius[i] / 3.0f;
    }
    /* The earth's field is 25-65 uT anywhere people live. A wider window than
     * that, because the magnitude is only as good as the sensor's gain. */
    if (strength < 15.0f || strength > 100.0f) {
        return MAGCAL_EVAL_FIELD_RANGE;
    }
    for (int i = 0; i < 3; i++) {
        out->scale[i] = strength / radius[i];
        if (out->scale[i] < 0.5f || out->scale[i] > 2.0f) {
            return MAGCAL_EVAL_BAD_SHAPE;
        }
    }
    return MAGCAL_EVAL_OK;
}
/* Add one corrected direction (unit length) to the mean and covariance. */
static void direction_add(const float v[3], float count, float dmean[3], float cov[3][3])
{
    for (int i = 0; i < 3; i++) {
        dmean[i] += v[i] / count;
        for (int j = 0; j < 3; j++) {
            cov[i][j] += v[i] * v[j] / count;
        }
    }
}
/* DOES IT DESCRIBE THE SAMPLES? Each corrected sample should sit on the unit
 * sphere. A sweep taken past something magnetic fits a surface the field
 * never lay on, and this is what notices. Leaves the directions' mean and
 * second moment for the coverage test. */
static magcal_eval_t fit_residual(const magcal_t *c, const magcal_params_t *out, const float radius[3],
    float *rms, float dmean[3], float cov[3][3])
{
    float sq = 0.0f;
    float worst = 0.0f;
    for (unsigned n = 0; n < c->count; n++) {
        float v[3];
        float l2 = 0.0f;
        for (int i = 0; i < 3; i++) {
            v[i] = (c->v[n][i] - out->offset[i]) / radius[i];
            l2 += v[i] * v[i];
        }
        const float len = sqrtf(l2);
        if (!isfinite(len) || len < 0.1f) {
            return MAGCAL_EVAL_BAD_SHAPE;
        }
        const float e = fabsf(len - 1.0f);
        sq += e * e;
        worst = fmaxf(worst, e);
        for (int i = 0; i < 3; i++) {
            v[i] /= len;
        }
        direction_add(v, (float)c->count, dmean, cov);
    }
    *rms = sqrtf(sq / (float)c->count);
    if (!isfinite(*rms) || *rms > 0.03f || worst > 0.10f) {
        return MAGCAL_EVAL_FIT_ERROR;
    }
    return MAGCAL_EVAL_OK;
}
/* DID THE GESTURE COVER THE SPHERE? The spread of the sample directions, as
 * the determinant of their covariance: near zero when they lie on a circle
 * (a flat turn) or a patch (a wobble). It does not demand an even coverage --
 * only that no direction is missing entirely. */
static bool covers_sphere(const float dmean[3], float cov[3][3])
{
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) {
            cov[i][j] -= dmean[i] * dmean[j];
        }
    }
    const float det = cov[0][0] * (cov[1][1] * cov[2][2] - cov[1][2] * cov[2][1]) -
                      cov[0][1] * (cov[1][0] * cov[2][2] - cov[1][2] * cov[2][0]) +
                      cov[0][2] * (cov[1][0] * cov[2][1] - cov[1][1] * cov[2][0]);
    return det >= 0.002f;
}
magcal_eval_t magcal_evaluate(const magcal_t *c, magcal_params_t *out, float *rms_out)
{
    float rms_local;
    float *rms = rms_out ? rms_out : &rms_local;
    *rms = -1.0f;
    if (!c || !out || c->count < MAGCAL_MIN_SAMPLES) {
        return MAGCAL_EVAL_NEED_MORE;
    }
    float mean[3] = {0};
    for (unsigned n = 0; n < c->count; n++) {
        for (int i = 0; i < 3; i++) {
            mean[i] += c->v[n][i] / (float)c->count;
        }
    }
    float k[6];
    if (!fit_quadric(c, mean, k)) {
        return MAGCAL_EVAL_NEED_TILT;
    }
    float radius[3];
    magcal_eval_t e = ellipsoid_shape(mean, k, out, radius);
    if (e != MAGCAL_EVAL_OK) {
        return e;
    }
    float dmean[3] = {0};
    float cov[3][3] = {{0}};
    e = fit_residual(c, out, radius, rms, dmean, cov);
    if (e != MAGCAL_EVAL_OK) {
        return e;
    }
    return covers_sphere(dmean, cov) ? MAGCAL_EVAL_OK : MAGCAL_EVAL_NEED_TILT;
}

static bool stable_against(const magcal_params_t *a, const magcal_params_t *anchor)
{
    for (int i = 0; i < 3; i++) {
        if (fabsf(a->offset[i] - anchor->offset[i]) > MAGCAL_STABLE_OFFSET_UT ||
            fabsf(a->scale[i] - anchor->scale[i]) > anchor->scale[i] * MAGCAL_STABLE_SCALE_FRAC) {
            return false;
        }
    }
    return true;
}

magcal_step_t magcal_check(magcal_t *c, int64_t now_ms, magcal_params_t *out)
{
    if (!c || !out) {
        return MAGCAL_STEP_WAIT;
    }
    const bool fresh_data = c->updates != c->checked;
    const bool recent = c->count != 0 && now_ms - c->last_ms <= MAGCAL_FRESH_MS;

    if (!recent) {
        /* Stopped moving: whatever was holding still was the device, not the
         * answer. */
        c->stable = 0;
        return MAGCAL_STEP_WAIT;
    }
    if (!fresh_data) {
        return c->stable ? MAGCAL_STEP_CHECKING : MAGCAL_STEP_WAIT;
    }

    magcal_params_t cand;
    c->last = magcal_evaluate(c, &cand, &c->rms);
    c->checked = c->updates;
    if (c->last != MAGCAL_EVAL_OK) {
        c->stable = 0;
        return MAGCAL_STEP_WAIT;
    }
    /* Compared against the FIRST of the run, not the previous one, so a slow
     * drift cannot pass as stable a step at a time. */
    if (c->stable == 0 || !stable_against(&cand, &c->anchor)) {
        c->anchor = cand;
        c->stable = 1;
    } else {
        c->stable++;
    }
    if (c->stable >= MAGCAL_STABLE_CHECKS) {
        *out = cand;
        return MAGCAL_STEP_DONE;
    }
    return MAGCAL_STEP_CHECKING;
}

int magcal_progress(const magcal_t *c)
{
    if (!c) {
        return 0;
    }
    /* Two thirds for gathering, one third for the checks, so the bar never
     * sits at "full" while the answer is still being confirmed. */
    int p = (int)(c->count * 66 / MAGCAL_MIN_SAMPLES);
    if (p > 66) {
        p = 66;
    }
    if (c->count >= MAGCAL_MIN_SAMPLES && c->last == MAGCAL_EVAL_OK) {
        p = 66 + (int)(c->stable * 34 / MAGCAL_STABLE_CHECKS);
    }
    return p > 100 ? 100 : p;
}

void magcal_apply(const magcal_params_t *p, const float raw[3], float out[3])
{
    if (!raw || !out) {
        return;
    }
    for (int i = 0; i < 3; i++) {
        out[i] = p ? (raw[i] - p->offset[i]) * p->scale[i] : raw[i];
    }
}

bool magcal_params_valid(const magcal_params_t *p)
{
    if (!p) {
        return false;
    }
    for (int i = 0; i < 3; i++) {
        if (!isfinite(p->offset[i]) || fabsf(p->offset[i]) > 1000.0f || !isfinite(p->scale[i]) ||
            p->scale[i] < 0.5f || p->scale[i] > 2.0f) {
            return false;
        }
    }
    return true;
}
