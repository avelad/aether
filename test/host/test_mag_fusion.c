/* mag_fusion — the filter, checked against orientations whose answer is known.
 *
 * It replaces test_mag_heading.c and inherits its point: a single bearing off a
 * phone fits a reflection, a rotation and a bad calibration equally well, so
 * handedness, tilt, the wrap at north and now the gyro's sign are decided here,
 * on synthetic poses, before a board is involved.
 *
 * The world is North-West-Up, right-handed, which is the frame the filter
 * levels into. The field dips 55 degrees, which is Madrid. Every reading is
 * derived from the device's axes in that world, so nothing here can agree with
 * a bug in the code under test by construction.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "mag_fusion.h"

static int fails;
#define CHECK(c, m)                    \
    do {                               \
        if (!(c)) {                    \
            printf("  FAIL: %s\n", m); \
            fails++;                   \
        }                              \
    } while (0)

#define D2R      0.017453292f
#define DIP_DEG  55.0f
#define FIELD_UT 45.0f

static void near_deg(float got, float want, float tol, const char *m)
{
    float d = fmodf(got - want + 540.0f, 360.0f) - 180.0f;
    if (fabsf(d) > tol) {
        printf("  FAIL: %s -> %.2f, want %.2f (out by %.2f)\n", m, got, want, d);
        fails++;
    }
}

typedef float mat3[3][3];

static void mul(const mat3 a, const mat3 b, mat3 out)
{
    mat3 t;
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) {
            t[i][j] = 0;
            for (int k = 0; k < 3; k++) {
                t[i][j] += a[i][k] * b[k][j];
            }
        }
    }
    memcpy(out, t, sizeof t);
}

/* Body -> world for a device whose +X points at `bearing` (clockwise from
 * north), then pitched about its own Y and rolled about its own X. `flip`
 * turns it face down first, which is how the V1's ICM-20948 sits: flat with
 * the screen up, its Z reads -1 g. */
static void body_to_world(float bearing, float pitch, float roll, int flip, mat3 R)
{
    const float h = -bearing * D2R;      /* clockwise from above is -z in NWU */
    const float p = pitch * D2R, r = roll * D2R;
    mat3 Rz = {{cosf(h), -sinf(h), 0}, {sinf(h), cosf(h), 0}, {0, 0, 1}};
    mat3 Ry = {{cosf(p), 0, sinf(p)}, {0, 1, 0}, {-sinf(p), 0, cosf(p)}};
    mat3 Rx = {{1, 0, 0}, {0, cosf(r), -sinf(r)}, {0, sinf(r), cosf(r)}};
    mat3 F = {{1, 0, 0}, {0, -1, 0}, {0, 0, -1}};   /* 180 about X */
    mul(Rz, Ry, R);
    mul(R, Rx, R);
    if (flip) {
        mul(R, F, R);
    }
}

/* World vector into the body: R transposed. */
static void to_body(const mat3 R, const float w[3], float b[3])
{
    for (int i = 0; i < 3; i++) {
        b[i] = R[0][i] * w[0] + R[1][i] * w[1] + R[2][i] * w[2];
    }
}

static void readings(const mat3 R, float accel[3], float mag[3])
{
    const float up[3] = {0, 0, 1};
    const float field[3] = {
        FIELD_UT * cosf(DIP_DEG * D2R), 0, -FIELD_UT * sinf(DIP_DEG * D2R)};   /* dips DOWN */
    to_body(R, up, accel);
    to_body(R, field, mag);
}

/* Hold a pose still for a second at 50 Hz, the rate svc_motion runs at. */
static void settle(mag_fusion_t *f, int64_t *t, const mat3 R)
{
    float a[3], m[3];
    readings(R, a, m);
    const float zero[3] = {0, 0, 0};
    for (int i = 0; i < 50; i++) {
        *t += 20000;
        mag_fusion_update(f, *t, a, zero, m);
    }
}

static void test_flat(void)
{
    printf("Flat, face up and face down, all the way round\n");
    for (int flip = 0; flip < 2; flip++) {
        for (int b = 0; b < 360; b += 15) {
            mag_fusion_t f;
            mag_fusion_reset(&f);
            int64_t t = 1000000;
            mat3 R;
            body_to_world((float)b, 0, 0, flip, R);
            settle(&f, &t, R);
            char msg[64];
            snprintf(msg, sizeof msg, "%s at %d", flip ? "face down" : "face up", b);
            near_deg(mag_fusion_heading(&f), (float)b, 0.5f, msg);
        }
    }
}

static void test_tilt(void)
{
    printf("Tilted: the bearing is where +X points, whatever the lean\n");
    const float tilts[][2] = {{20, 0}, {0, 20}, {35, -25}, {-45, 30}, {60, 0}};
    for (unsigned k = 0; k < sizeof tilts / sizeof tilts[0]; k++) {
        for (int b = 0; b < 360; b += 30) {
            for (int flip = 0; flip < 2; flip++) {
                mag_fusion_t f;
                mag_fusion_reset(&f);
                int64_t t = 1000000;
                mat3 R;
                body_to_world((float)b, tilts[k][0], tilts[k][1], flip, R);
                settle(&f, &t, R);
                char msg[80];
                snprintf(msg, sizeof msg, "bearing %d pitch %.0f roll %.0f%s", b, (double)tilts[k][0],
                    (double)tilts[k][1], flip ? " face down" : "");
                near_deg(mag_fusion_heading(&f), (float)b, 0.5f, msg);
            }
        }
    }
}

static void test_gyro_sign(void)
{
    printf("A clockwise turn on the gyro alone raises the bearing\n");
    mag_fusion_t f;
    mag_fusion_reset(&f);
    int64_t t = 1000000;
    mat3 R;
    body_to_world(0, 0, 0, 0, R);
    settle(&f, &t, R);
    near_deg(mag_fusion_heading(&f), 0, 0.5f, "starts at north");

    /* Clockwise seen from above is a rotation about -up. Flat face up, the
     * body's Z is up, so the gyro reads it on -Z. One second at 90 deg/s, the
     * accelerometer unchanged, no field: only the gyro can move the needle. */
    float a[3], m[3];
    readings(R, a, m);
    const float w[3] = {0, 0, -90.0f};
    for (int i = 0; i < 50; i++) {
        t += 20000;
        mag_fusion_update(&f, t, a, w, NULL);
    }
    near_deg(mag_fusion_heading(&f), 90.0f, 1.0f, "a quarter turn clockwise reads east");

    /* Face down the body's Z points at the floor, so the same clockwise turn
     * reads +Z on the gyro. The HAL's frame is right-handed on every board;
     * this is why that matters. */
    mag_fusion_reset(&f);
    body_to_world(0, 0, 0, 1, R);
    settle(&f, &t, R);
    readings(R, a, m);
    const float w2[3] = {0, 0, 90.0f};
    for (int i = 0; i < 50; i++) {
        t += 20000;
        mag_fusion_update(&f, t, a, w2, NULL);
    }
    near_deg(mag_fusion_heading(&f), 90.0f, 1.0f, "and face down too");
}

static void test_field_pulls_back(void)
{
    printf("A gyro that drifted is pulled back by the field\n");
    mag_fusion_t f;
    mag_fusion_reset(&f);
    int64_t t = 1000000;
    mat3 R;
    body_to_world(200, 10, -5, 0, R);
    settle(&f, &t, R);
    float a[3], m[3];
    readings(R, a, m);
    /* Half a second of a gyro that insists on turning, with no field. */
    const float drift[3] = {0, 0, 40.0f};
    for (int i = 0; i < 25; i++) {
        t += 20000;
        mag_fusion_update(&f, t, a, drift, NULL);
    }
    float h = mag_fusion_heading(&f);
    float d = fabsf(fmodf(h - 200.0f + 540.0f, 360.0f) - 180.0f);
    CHECK(d > 10.0f, "the drift does move it");
    /* Three time constants of a still device and a good field. */
    settle(&f, &t, R);
    settle(&f, &t, R);
    near_deg(mag_fusion_heading(&f), 200.0f, 1.0f, "and the field brings it home");
}

static void test_shake_does_not_tip(void)
{
    printf("A jolt is not gravity\n");
    mag_fusion_t f;
    mag_fusion_reset(&f);
    int64_t t = 1000000;
    mat3 R;
    body_to_world(90, 0, 0, 0, R);
    settle(&f, &t, R);
    float a[3], m[3];
    readings(R, a, m);
    /* 1.6 g sideways for 200 ms: a step, a bump. Confidence in the
     * accelerometer is zero past 1.2 g, so the attitude must not move. */
    const float jolt[3] = {a[0] + 1.2f, a[1], a[2]};
    const float zero[3] = {0, 0, 0};
    for (int i = 0; i < 10; i++) {
        t += 20000;
        mag_fusion_update(&f, t, jolt, zero, m);
    }
    float up[3];
    mag_fusion_up(&f, up);
    CHECK(fabsf(up[0]) < 0.01f && fabsf(up[1]) < 0.01f && up[2] > 0.999f, "up stays up through the jolt");
    near_deg(mag_fusion_heading(&f), 90.0f, 1.0f, "and so does the bearing");
}

static void test_up_is_the_accelerometer(void)
{
    printf("Up, for the Level, is what a still accelerometer reads\n");
    mag_fusion_t f;
    mag_fusion_reset(&f);
    int64_t t = 1000000;
    mat3 R;
    body_to_world(33, 25, 40, 0, R);
    settle(&f, &t, R);
    float a[3], m[3], up[3];
    readings(R, a, m);
    mag_fusion_up(&f, up);
    for (int i = 0; i < 3; i++) {
        CHECK(fabsf(up[i] - a[i]) < 0.005f, "up matches gravity");
    }
}

static void test_ready(void)
{
    printf("No field, no bearing\n");
    mag_fusion_t f;
    mag_fusion_reset(&f);
    const float a[3] = {0, 0, 1}, m[3] = {25, 0, -37};
    CHECK(!mag_fusion_heading_ready(&f, 0), "nothing before the first sample");
    mag_fusion_update(&f, 1000000, a, NULL, NULL);
    CHECK(!mag_fusion_heading_ready(&f, 1000000), "gravity alone is not a bearing");
    mag_fusion_update(&f, 1020000, a, NULL, m);
    CHECK(mag_fusion_heading_ready(&f, 1020000), "the field makes it one");
    CHECK(!mag_fusion_heading_ready(&f, 1020000 + 2000000), "and it goes stale");
    CHECK(!mag_fusion_update(&f, 1020000, a, NULL, m), "a timestamp that did not move is refused");
    const float nan3[3] = {NAN, 0, 1};
    CHECK(!mag_fusion_update(&f, 1040000, nan3, NULL, m), "a NaN is refused");
}

int main(void)
{
    printf("mag_fusion host tests\n");
    test_flat();
    test_tilt();
    test_gyro_sign();
    test_field_pulls_back();
    test_shake_does_not_tip();
    test_up_is_the_accelerometer();
    test_ready();
    if (fails) {
        printf("%d FAILED\n", fails);
        return 1;
    }
    printf("mag_fusion: all pass\n");
    return 0;
}
