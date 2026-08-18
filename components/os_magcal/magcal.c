#include "magcal.h"

void magcal_begin(magcal_t *c)
{
    if (!c) return;
    for (int i = 0; i < 3; i++) { c->min[i] = 1e9f; c->max[i] = -1e9f; }
    c->samples = 0;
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
}

/* TWO AXES, NOT THREE. The heading only uses X and Y, and a figure of eight
 * held in the hand sweeps those two far more than Z — demanding a full swing on
 * all three would fail every honest attempt and teach people to distrust it. */
bool magcal_ready(const magcal_t *c)
{
    if (!c || c->samples < MAGCAL_MIN_SAMPLES) return false;
    int good = 0;
    for (int i = 0; i < 2; i++) {
        if (c->max[i] - c->min[i] >= MAGCAL_MIN_SPAN_UT) good++;
    }
    return good == 2;
}

bool magcal_finish(const magcal_t *c, float offset[3], float scale[3])
{
    if (!magcal_ready(c) || !offset || !scale) return false;
    for (int i = 0; i < 3; i++) {
        offset[i] = (c->max[i] + c->min[i]) * 0.5f;
        float half = (c->max[i] - c->min[i]) * 0.5f;
        /* An axis that never moved keeps a scale of 1 rather than a divisor of
         * nearly zero, which would turn its noise into a hurricane. */
        scale[i] = (half > 1e-3f) ? half : 1.0f;
    }
    return true;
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
