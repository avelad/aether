#include "magcal.h"

#include <math.h>
#include <string.h>

void magcal_begin(magcal_t *c)
{
    if (!c) return;
    memset(c, 0, sizeof *c);
    c->last = MAGCAL_EVAL_NEED_MORE;
    c->rms = -1.0f;
}

bool magcal_add(magcal_t *c, const float raw[3], int64_t now_ms)
{
    if (!c || !raw) return false;
    float m2 = 0.0f;
    for (int i = 0; i < 3; i++) {
        if (!isfinite(raw[i])) return false;
        m2 += raw[i] * raw[i];
    }
    /* A dead bus reads zero and a saturated one reads nonsense; neither is a
     * point on the surface being fitted. */
    if (!(m2 > 0.01f && m2 < 1000000.0f)) return false;

    if (c->count != 0) {
        if (now_ms - c->last_ms < MAGCAL_SAMPLE_MS) return false;
        const unsigned prev = (c->next + MAGCAL_CAPACITY - 1) % MAGCAL_CAPACITY;
        float d2 = 0.0f;
        for (int i = 0; i < 3; i++) {
            const float d = raw[i] - c->v[prev][i];
            d2 += d * d;
        }
        /* A device held still repeats the same point, and a hundred copies of
         * one point outvote the rest of the gesture in a least-squares fit. */
        if (d2 < MAGCAL_MIN_CHANGE_UT * MAGCAL_MIN_CHANGE_UT) return false;
    }
    memcpy(c->v[c->next], raw, sizeof c->v[0]);
    c->next = (c->next + 1) % MAGCAL_CAPACITY;
    if (c->count < MAGCAL_CAPACITY) c->count++;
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
    for (int i = 0; i < 6; i++)
        if (fabsf(m[i][i]) > largest) largest = fabsf(m[i][i]);

    for (int col = 0; col < 6; col++) {
        int piv = col;
        for (int r = col + 1; r < 6; r++)
            if (fabsf(m[r][col]) > fabsf(m[piv][col])) piv = r;
        if (!isfinite(m[piv][col]) || fabsf(m[piv][col]) <= largest * 0.0001f)
            return false;
        if (piv != col)
            for (int j = col; j < 7; j++) {
                const float t = m[col][j]; m[col][j] = m[piv][j]; m[piv][j] = t;
            }
        const float div = m[col][col];
        for (int j = col; j < 7; j++) m[col][j] /= div;
        for (int r = 0; r < 6; r++) {
            if (r == col) continue;
            const float f = m[r][col];
            for (int j = col; j < 7; j++) m[r][j] -= f * m[col][j];
        }
    }
    for (int i = 0; i < 6; i++) {
        x[i] = m[i][6];
        if (!isfinite(x[i])) return false;
    }
    return true;
}

/* An axis-aligned ellipsoid:  a x^2 + b y^2 + c z^2 + d x + e y + f z = 1,
 * least squares over the kept samples, then judged. Every threshold here is
 * LILYGO's; the comments say what each one is for. */
magcal_eval_t magcal_evaluate(const magcal_t *c, magcal_params_t *out, float *rms_out)
{
    float rms_local;
    float *rms = rms_out ? rms_out : &rms_local;
    *rms = -1.0f;
    if (!c || !out) return MAGCAL_EVAL_NEED_MORE;
    if (c->count < MAGCAL_MIN_SAMPLES) return MAGCAL_EVAL_NEED_MORE;

    float mean[3] = {0};
    for (unsigned n = 0; n < c->count; n++)
        for (int i = 0; i < 3; i++) mean[i] += c->v[n][i] / (float)c->count;

    /* Centred on the samples' mean and scaled to about one: the squared terms
     * would otherwise swamp the linear ones in single precision, with a field
     * sitting a hundred microtesla off the origin. */
    const float unit = 50.0f;
    float m[6][7] = {{0}};
    for (unsigned n = 0; n < c->count; n++) {
        const float x = (c->v[n][0] - mean[0]) / unit;
        const float y = (c->v[n][1] - mean[1]) / unit;
        const float z = (c->v[n][2] - mean[2]) / unit;
        const float t[6] = {x * x, y * y, z * z, x, y, z};
        for (int i = 0; i < 6; i++) {
            m[i][6] += t[i];
            for (int j = 0; j < 6; j++) m[i][j] += t[i] * t[j];
        }
    }
    float k[6];
    if (!solve6(m, k)) return MAGCAL_EVAL_NEED_TILT;

    float centre[3], level = 1.0f;
    for (int i = 0; i < 3; i++) {
        if (!(k[i] > 0.0f)) return MAGCAL_EVAL_BAD_SHAPE;   /* not an ellipsoid */
        centre[i] = -k[i + 3] / (2.0f * k[i]);
        level += k[i] * centre[i] * centre[i];
    }
    float radius[3], strength = 0.0f;
    for (int i = 0; i < 3; i++) {
        radius[i] = unit * sqrtf(level / k[i]);
        out->offset[i] = mean[i] + centre[i] * unit;
        if (!isfinite(radius[i]) || !isfinite(out->offset[i]) ||
            radius[i] < 10.0f || radius[i] > 150.0f)
            return MAGCAL_EVAL_BAD_SHAPE;
        strength += radius[i] / 3.0f;
    }
    /* The earth's field is 25-65 uT anywhere people live. A wider window than
     * that, because the magnitude is only as good as the sensor's gain. */
    if (strength < 15.0f || strength > 100.0f) return MAGCAL_EVAL_FIELD_RANGE;
    for (int i = 0; i < 3; i++) {
        out->scale[i] = strength / radius[i];
        if (out->scale[i] < 0.5f || out->scale[i] > 2.0f) return MAGCAL_EVAL_BAD_SHAPE;
    }

    /* DOES IT DESCRIBE THE SAMPLES? Each corrected sample should sit on the
     * unit sphere. A sweep taken past something magnetic fits a surface the
     * field never lay on, and this is what notices. */
    float dmean[3] = {0}, cov[3][3] = {{0}};
    float sq = 0.0f, worst = 0.0f;
    for (unsigned n = 0; n < c->count; n++) {
        float v[3], l2 = 0.0f;
        for (int i = 0; i < 3; i++) {
            v[i] = (c->v[n][i] - out->offset[i]) / radius[i];
            l2 += v[i] * v[i];
        }
        const float len = sqrtf(l2);
        if (!isfinite(len) || len < 0.1f) return MAGCAL_EVAL_BAD_SHAPE;
        const float e = fabsf(len - 1.0f);
        sq += e * e;
        if (e > worst) worst = e;
        for (int i = 0; i < 3; i++) v[i] /= len;
        for (int i = 0; i < 3; i++) {
            dmean[i] += v[i] / (float)c->count;
            for (int j = 0; j < 3; j++) cov[i][j] += v[i] * v[j] / (float)c->count;
        }
    }
    *rms = sqrtf(sq / (float)c->count);
    if (!isfinite(*rms) || *rms > 0.03f || worst > 0.10f) return MAGCAL_EVAL_FIT_ERROR;

    /* DID THE GESTURE COVER THE SPHERE? The spread of the sample directions,
     * as the determinant of their covariance: near zero when they lie on a
     * circle (a flat turn) or a patch (a wobble). It does not demand an even
     * coverage -- only that no direction is missing entirely. */
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) cov[i][j] -= dmean[i] * dmean[j];
    const float det =
        cov[0][0] * (cov[1][1] * cov[2][2] - cov[1][2] * cov[2][1]) -
        cov[0][1] * (cov[1][0] * cov[2][2] - cov[1][2] * cov[2][0]) +
        cov[0][2] * (cov[1][0] * cov[2][1] - cov[1][1] * cov[2][0]);
    if (det < 0.002f) return MAGCAL_EVAL_NEED_TILT;
    return MAGCAL_EVAL_OK;
}

static bool stable_against(const magcal_params_t *a, const magcal_params_t *anchor)
{
    for (int i = 0; i < 3; i++) {
        if (fabsf(a->offset[i] - anchor->offset[i]) > MAGCAL_STABLE_OFFSET_UT ||
            fabsf(a->scale[i] - anchor->scale[i]) > anchor->scale[i] * MAGCAL_STABLE_SCALE_FRAC)
            return false;
    }
    return true;
}

magcal_step_t magcal_check(magcal_t *c, int64_t now_ms, magcal_params_t *out)
{
    if (!c || !out) return MAGCAL_STEP_WAIT;
    const bool fresh_data = c->updates != c->checked;
    const bool recent = c->count != 0 && now_ms - c->last_ms <= MAGCAL_FRESH_MS;

    if (!recent) {
        /* Stopped moving: whatever was holding still was the device, not the
         * answer. */
        c->stable = 0;
        return MAGCAL_STEP_WAIT;
    }
    if (!fresh_data) return c->stable ? MAGCAL_STEP_CHECKING : MAGCAL_STEP_WAIT;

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
    if (!c) return 0;
    /* Two thirds for gathering, one third for the checks, so the bar never
     * sits at "full" while the answer is still being confirmed. */
    int p = (int)(c->count * 66 / MAGCAL_MIN_SAMPLES);
    if (p > 66) p = 66;
    if (c->count >= MAGCAL_MIN_SAMPLES && c->last == MAGCAL_EVAL_OK)
        p = 66 + (int)(c->stable * 34 / MAGCAL_STABLE_CHECKS);
    return p > 100 ? 100 : p;
}

void magcal_apply(const magcal_params_t *p, const float raw[3], float out[3])
{
    if (!raw || !out) return;
    for (int i = 0; i < 3; i++)
        out[i] = p ? (raw[i] - p->offset[i]) * p->scale[i] : raw[i];
}

bool magcal_params_valid(const magcal_params_t *p)
{
    if (!p) return false;
    for (int i = 0; i < 3; i++) {
        if (!isfinite(p->offset[i]) || fabsf(p->offset[i]) > 1000.0f ||
            !isfinite(p->scale[i]) || p->scale[i] < 0.5f || p->scale[i] > 2.0f)
            return false;
    }
    return true;
}
