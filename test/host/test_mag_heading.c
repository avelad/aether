/* mag_heading — the geometry, checked before it ever reaches a board.
 *
 * THE POINT OF THIS FILE. The compass it replaces was wrong three times in a
 * row, and each time the wrongness was a sign or an axis that no amount of
 * staring could settle, because a single bearing off a phone fits a reflection,
 * a rotation and a bad calibration equally well. Synthetic orientations do not
 * have that problem: the answer is known for every one of them, so handedness,
 * tilt and the wrap at north are decided here and the board is left with one
 * genuinely unknown constant.
 *
 * The world is North-East-Down. The field dips 55 degrees, which is Madrid.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "mag_heading.h"

static int fails;
#define CHECK(c, m) do { if (!(c)) { printf("  FAIL: %s\n", m); fails++; } } while (0)

/* THE GEOMETRY, PLUS THE BOARD. Everything this file checks is arithmetic that
 * would hold on any device; MAG_CASE_OFFSET_DEG is how the case happens to sit
 * on this one, and no synthetic orientation can know it. So it is added to the
 * expectation rather than asserted -- the phone owns that number, these tests
 * own everything else. */
static void near_deg(float got, float want, float tol, const char *m)
{
    want = fmodf(want + MAG_CASE_OFFSET_DEG + 360.0f, 360.0f);
    float d = fmodf(got - want + 540.0f, 360.0f) - 180.0f;
    if (fabsf(d) > tol) {
        printf("  FAIL: %s -> %.1f, want %.1f (out by %.1f)\n", m, got, want, d);
        fails++;
    }
}

/* A tilt is not a bearing: no case offset, no wrap. */
static void near_tilt(float got, float want, const char *m)
{
    if (fabsf(got - want) > 0.5f) {
        printf("  FAIL: %s -> %.1f, want %.1f\n", m, got, want);
        fails++;
    }
}

#define DIP_DEG   55.0f
#define FIELD_UT  45.0f
#define D2R       0.01745329f

/* Build what the two sensors would report for a device at bearing `heading`,
 * pitched `pitch` about its own left-right axis and rolled `roll` about its
 * forward one. Everything is derived from the device's axes in the world, so
 * there is nothing here that could agree with a bug in the code under test. */
static void pose(float heading, float pitch, float roll,
                 float mag_out[3], float accel_out[3])
{
    /* The device's own axes, in world NED. Start flat at the given bearing:
     * x forward along the bearing, z down, y completing the right-handed set. */
    const float ch = cosf(heading * D2R), sh = sinf(heading * D2R);
    float x[3] = { ch,  sh, 0};
    float y[3] = {-sh,  ch, 0};
    float z[3] = {  0,   0, 1};

    /* Pitch about y (nose up is negative z tilting forward), then roll about x.
     * Rodrigues, written out: the axis is a unit vector already. */
    #define ROT(v, axis, ang) do {                                            \
        const float c_ = cosf((ang) * D2R), s_ = sinf((ang) * D2R);           \
        const float dt = (axis)[0]*(v)[0] + (axis)[1]*(v)[1] + (axis)[2]*(v)[2]; \
        const float cx[3] = {(axis)[1]*(v)[2] - (axis)[2]*(v)[1],             \
                             (axis)[2]*(v)[0] - (axis)[0]*(v)[2],             \
                             (axis)[0]*(v)[1] - (axis)[1]*(v)[0]};            \
        for (int i_ = 0; i_ < 3; i_++)                                        \
            (v)[i_] = (v)[i_]*c_ + cx[i_]*s_ + (axis)[i_]*dt*(1.0f - c_);     \
    } while (0)

    float yaxis[3] = {y[0], y[1], y[2]};
    ROT(x, yaxis, pitch); ROT(z, yaxis, pitch);
    float xaxis[3] = {x[0], x[1], x[2]};
    ROT(y, xaxis, roll);  ROT(z, xaxis, roll);
    #undef ROT

    /* The field and the specific force, in the world. */
    const float B[3] = {FIELD_UT * cosf(DIP_DEG * D2R), 0.0f,
                        FIELD_UT * sinf(DIP_DEG * D2R)};
    const float A[3] = {0.0f, 0.0f, -1.0f};        /* holds it up: opposite gravity */

    /* Project both onto the device's axes -- this is the accelerometer frame. */
    float ma[3], aa[3];
    for (int i = 0; i < 3; i++) {
        const float *ax = (i == 0) ? x : (i == 1) ? y : z;
        ma[i] = ax[0]*B[0] + ax[1]*B[1] + ax[2]*B[2];
        aa[i] = ax[0]*A[0] + ax[1]*A[1] + ax[2]*A[2];
    }
    memcpy(accel_out, aa, sizeof aa);

    /* ...and put the field back into the MAGNETOMETER's axes, since that is
     * what the function is handed. The inverse of the swap it applies. */
    mag_out[0] =  ma[1];
    mag_out[1] =  ma[0];
    mag_out[2] = -ma[2];
}

static void test_flat(void)
{
    printf("Flat, every bearing reads itself\n");
    for (int b = 0; b < 360; b += 15) {
        float m[3], a[3];
        pose((float)b, 0, 0, m, a);
        mag_heading_t h = mag_heading(m, a);
        char msg[48];
        snprintf(msg, sizeof msg, "bearing %d", b);
        CHECK(h.valid, msg);
        near_deg(h.heading_deg, (float)b, 0.5f, msg);
    }
}

static void test_turns_clockwise(void)
{
    printf("Turning right makes the number go up\n");
    /* THE HANDEDNESS, which is the one thing a single reading cannot check and
     * the thing that was wrong. North then east then south then west must be
     * 0, 90, 180, 270 -- not 0, 270, 180, 90. */
    const float want[4] = {0, 90, 180, 270};
    for (int i = 0; i < 4; i++) {
        float m[3], a[3];
        pose(want[i], 0, 0, m, a);
        mag_heading_t h = mag_heading(m, a);
        char msg[48];
        snprintf(msg, sizeof msg, "%.0f degrees is %.0f degrees", want[i], want[i]);
        near_deg(h.heading_deg, want[i], 0.5f, msg);
    }
}

static void test_tilt(void)
{
    printf("A bearing survives being held at an angle\n");
    /* THE WHOLE REASON GRAVITY IS IN HERE. The old compass read the sensor's
     * own X and Y, which is the horizontal plane only while the device is
     * exactly flat; tip it and the bearing walked. */
    for (int b = 0; b < 360; b += 45) {
        for (int t = -40; t <= 40; t += 20) {
            float m[3], a[3];
            pose((float)b, (float)t, 0, m, a);
            mag_heading_t h = mag_heading(m, a);
            char msg[64];
            snprintf(msg, sizeof msg, "bearing %d pitched %d", b, t);
            near_deg(h.heading_deg, (float)b, 1.0f, msg);

            pose((float)b, 0, (float)t, m, a);
            h = mag_heading(m, a);
            snprintf(msg, sizeof msg, "bearing %d rolled %d", b, t);
            near_deg(h.heading_deg, (float)b, 1.0f, msg);
        }
    }
}

static void test_reports_tilt(void)
{
    printf("...and says how far off flat it is\n");
    float m[3], a[3];
    pose(0, 0, 0, m, a);
    near_tilt(mag_heading(m, a).tilt_deg, 0.0f, "flat is zero");
    pose(0, 30, 0, m, a);
    near_tilt(mag_heading(m, a).tilt_deg, 30.0f, "pitched 30 reads 30");
    pose(0, 0, -25, m, a);
    near_tilt(mag_heading(m, a).tilt_deg, 25.0f, "rolled 25 reads 25");
}

static void test_degenerate(void)
{
    printf("Nothing to measure is said, not guessed\n");
    const float zero[3] = {0, 0, 0};
    const float some[3] = {1, 2, 3};
    CHECK(!mag_heading(some, zero).valid, "free fall has no down");
    CHECK(!mag_heading(zero, some).valid, "no field, no north");

    /* Stood on its end, the reference axis is vertical and has no horizontal
     * part to measure from. Refusing beats returning a number that spins. */
    float m[3], a[3];
    pose(0, 90, 0, m, a);
    CHECK(!mag_heading(m, a).valid, "stood on end, there is no bearing");
}

int main(void)
{
    printf("mag_heading host tests\n");
    test_flat();
    test_turns_clockwise();
    test_tilt();
    test_reports_tilt();
    test_degenerate();
    if (fails) { printf("%d FAILED\n", fails); return 1; }
    printf("mag_heading: all pass\n");
    return 0;
}
