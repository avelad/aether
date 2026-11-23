#include "mag_fusion.h"

#include <math.h>
#include <stddef.h>

#define DEG2RAD             0.017453292519943295f
#define GRAVITY_GAIN        2.5f      /* rad/s per unit of tilt error */
#define MAG_TIME_CONSTANT_S 0.6f
#define MAX_GAP_US          250000
#define HEADING_STALE_US    1500000

static float clampf(float v, float lo, float hi)
{
    if (v < lo) {
        return lo;
    }
    if (v > hi) {
        return hi;
    }
    return v;
}

static void normalise(float q[4])
{
    const float n = sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    if (!(n > 0.0f)) {
        q[0] = 1.0f;
        q[1] = q[2] = q[3] = 0.0f;
        return;
    }
    for (int i = 0; i < 4; i++) {
        q[i] /= n;
    }
}

void mag_fusion_reset(mag_fusion_t *f)
{
    if (!f) {
        return;
    }
    f->q[0] = 1.0f;
    f->q[1] = f->q[2] = f->q[3] = 0.0f;
    f->init = false;
    f->last_us = 0;
    f->last_mag_us = 0;
}

bool mag_fusion_update(
    mag_fusion_t *f, int64_t t_us, const float accel_g[3], const float *gyro_dps, const float *mag)
{
    if (!f || !accel_g || t_us <= f->last_us) {
        return false;
    }
    float a2 = 0.0f;
    for (int i = 0; i < 3; i++) {
        if (!isfinite(accel_g[i]) || (gyro_dps && !isfinite(gyro_dps[i]))) {
            return false;
        }
        a2 += accel_g[i] * accel_g[i];
    }
    const float mag_a = sqrtf(a2);
    if (!isfinite(mag_a) || mag_a < 0.1f) {
        return false;
    }
    const float a[3] = {accel_g[0] / mag_a, accel_g[1] / mag_a, accel_g[2] / mag_a};

    if (!f->init || t_us - f->last_us > MAX_GAP_US) {
        /* Level straight from gravity, yaw zero until the field sets it. */
        const float roll = atan2f(a[1], a[2]);
        const float pitch = asinf(clampf(-a[0], -1.0f, 1.0f));
        const float cr = cosf(roll * 0.5f);
        const float sr = sinf(roll * 0.5f);
        const float cp = cosf(pitch * 0.5f);
        const float sp = sinf(pitch * 0.5f);
        f->q[0] = cr * cp;
        f->q[1] = sr * cp;
        f->q[2] = cr * sp;
        f->q[3] = -sr * sp;
        f->init = true;
        f->last_mag_us = 0;
    } else {
        const float dt = (float)(t_us - f->last_us) * 1e-6f;
        const float w = f->q[0];
        const float x = f->q[1];
        const float y = f->q[2];
        const float z = f->q[3];
        /* Where the filter thinks up is, in the board frame. */
        const float g[3] = {2.0f * (x * z - w * y), 2.0f * (y * z + w * x), 1.0f - 2.0f * (x * x + y * y)};
        /* Trust in gravity falls to zero as |a| leaves 1 g by 0.2 g. */
        const float conf = clampf(1.0f - fabsf(mag_a - 1.0f) / 0.2f, 0.0f, 1.0f);
        const float err[3] = {
            a[1] * g[2] - a[2] * g[1], a[2] * g[0] - a[0] * g[2], a[0] * g[1] - a[1] * g[0]};
        float rate[3];
        float r2 = 0.0f;
        for (int i = 0; i < 3; i++) {
            rate[i] = (gyro_dps ? gyro_dps[i] * DEG2RAD : 0.0f) + GRAVITY_GAIN * conf * err[i];
            r2 += rate[i] * rate[i];
        }
        const float speed = sqrtf(r2);
        if (speed > 1e-6f) {
            /* The exact rotation for this step, not a first-order one: at 50 Hz
             * a fast flick is several degrees a step. */
            const float half = speed * dt * 0.5f;
            const float k = sinf(half) / speed;
            const float dw = cosf(half);
            const float dx = rate[0] * k;
            const float dy = rate[1] * k;
            const float dz = rate[2] * k;
            f->q[0] = w * dw - x * dx - y * dy - z * dz;
            f->q[1] = w * dx + x * dw + y * dz - z * dy;
            f->q[2] = w * dy - x * dz + y * dw + z * dx;
            f->q[3] = w * dz + x * dy - y * dx + z * dw;
            normalise(f->q);
        }
    }
    f->last_us = t_us;

    if (mag && isfinite(mag[0]) && isfinite(mag[1]) && isfinite(mag[2])) {
        const float w = f->q[0];
        const float x = f->q[1];
        const float y = f->q[2];
        const float z = f->q[3];
        /* The field in the level frame. Only its horizontal part is used, so
         * this corrects yaw and cannot touch the tilt gravity set. */
        const float north = (1.0f - 2.0f * (y * y + z * z)) * mag[0] + 2.0f * (x * y - w * z) * mag[1] +
                            2.0f * (x * z + w * y) * mag[2];
        const float west = 2.0f * (x * y + w * z) * mag[0] + (1.0f - 2.0f * (x * x + z * z)) * mag[1] +
                           2.0f * (y * z - w * x) * mag[2];
        if (north * north + west * west > 0.01f) {
            float mdt = (float)(t_us - f->last_mag_us) * 1e-6f;
            if (mdt > 0.25f) {
                mdt = 0.25f;
            }
            /* The first field sample snaps yaw; after that it pulls. */
            const float blend = f->last_mag_us == 0 ? 1.0f : 1.0f - expf(-mdt / MAG_TIME_CONSTANT_S);
            const float hc = -atan2f(west, north) * blend * 0.5f;
            const float c = cosf(hc);
            const float s = sinf(hc);
            f->q[0] = c * w - s * z;
            f->q[1] = c * x - s * y;
            f->q[2] = c * y + s * x;
            f->q[3] = c * z + s * w;
            normalise(f->q);
            f->last_mag_us = t_us;
        }
    }
    return true;
}

void mag_fusion_angles(const mag_fusion_t *f, float *pitch, float *roll, float *yaw)
{
    const float w = f->q[0];
    const float x = f->q[1];
    const float y = f->q[2];
    const float z = f->q[3];
    if (pitch) {
        *pitch = asinf(clampf(2.0f * (w * y - z * x), -1.0f, 1.0f)) / DEG2RAD;
    }
    if (roll) {
        *roll = atan2f(2.0f * (w * x + y * z), 1.0f - 2.0f * (x * x + y * y)) / DEG2RAD;
    }
    if (yaw) {
        *yaw = atan2f(2.0f * (w * z + x * y), 1.0f - 2.0f * (y * y + z * z)) / DEG2RAD;
    }
}

void mag_fusion_up(const mag_fusion_t *f, float up[3])
{
    const float w = f->q[0];
    const float x = f->q[1];
    const float y = f->q[2];
    const float z = f->q[3];
    up[0] = 2.0f * (x * z - w * y);
    up[1] = 2.0f * (y * z + w * x);
    up[2] = 1.0f - 2.0f * (x * x + y * y);
}

float mag_fusion_heading(const mag_fusion_t *f)
{
    float yaw;
    mag_fusion_angles(f, NULL, NULL, &yaw);
    float h = fmodf(-yaw, 360.0f);
    if (h < 0.0f) {
        h += 360.0f;
    }
    return h;
}

bool mag_fusion_heading_ready(const mag_fusion_t *f, int64_t now_us)
{
    return f && f->init && f->last_mag_us != 0 && now_us >= f->last_mag_us &&
           now_us - f->last_mag_us <= HEADING_STALE_US;
}
