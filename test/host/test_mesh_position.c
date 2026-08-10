/*
 * Position precision.
 *
 * The expected values are computed by hand from the rule in
 * src/mesh/PositionPrecision.cpp, not from our own output. A truncation that is
 * self-consistent and wrong still round-trips, and the failure would be a
 * location that is off by kilometres in a direction nobody notices.
 */
#include <stdio.h>
#include <stdlib.h>

#include "mesh_position.h"

static int fails;

#define CHECK(cond, ...)                                                      \
    do {                                                                      \
        if (!(cond)) {                                                        \
            printf("  FAIL %s:%d: ", __FILE__, __LINE__);                     \
            printf(__VA_ARGS__);                                              \
            printf("\n");                                                     \
            fails++;                                                          \
        }                                                                     \
    } while (0)

/* Madrid, 40.4168 N — 404168000 in Meshtastic's 1e-7 degrees. */
#define MADRID_LAT 404168000
#define MADRID_LON (-37038000)

static void test_extremes(void)
{
    printf("position: 0 sends nothing, 32 sends everything\n");

    CHECK(mesh_position_truncate(MADRID_LAT, 0) == 0,
          "precision 0 must yield nothing, got %d",
          mesh_position_truncate(MADRID_LAT, 0));
    CHECK(mesh_position_truncate(MADRID_LAT, 32) == MADRID_LAT,
          "precision 32 must pass through untouched");
    /* Above 32 is nonsense but must not shift by a negative amount. */
    CHECK(mesh_position_truncate(MADRID_LAT, 40) == MADRID_LAT,
          "precision above 32 should clamp to exact, not shift out of range");
}

static void test_matches_the_firmware_rule(void)
{
    printf("position: mask the top bits, then add half a bucket\n");

    for (uint8_t p = 1; p < 32; p++) {
        const uint32_t mask = (uint32_t)(UINT32_MAX << (32u - p));
        const uint32_t half = (uint32_t)1u << (31u - p);
        const int32_t want = (int32_t)(((uint32_t)MADRID_LAT & mask) + half);
        const int32_t got = mesh_position_truncate(MADRID_LAT, p);
        CHECK(got == want, "precision %u: got %d, hand-computed %d", p, got, want);
    }
}

/* The half-bucket is the part that is easy to omit, and omitting it is a
 * systematic leak rather than a rounding nicety: every reported position would
 * sit on the low corner of its square, so a listener knows you are north and
 * east of it, never south or west. */
static void test_reports_the_middle_not_the_corner(void)
{
    printf("position: the reported point is the middle of the square\n");

    const uint8_t p = 13;
    const int32_t got = mesh_position_truncate(MADRID_LAT, p);
    const uint32_t bucket = (uint32_t)1u << (32u - p);
    const int32_t low = (int32_t)((uint32_t)MADRID_LAT & (uint32_t)(UINT32_MAX << (32u - p)));

    CHECK(got != low, "the position was snapped to the low corner of the bucket");
    CHECK((uint32_t)(got - low) == bucket / 2,
          "offset from the corner is %u, expected half a bucket (%u)",
          (uint32_t)(got - low), bucket / 2);

    /* And the true position is inside the square it reports. */
    CHECK(MADRID_LAT >= low && (uint32_t)(MADRID_LAT - low) < bucket,
          "the real position fell outside its own bucket");
}

/* Negative coordinates are the southern and western halves of the world. */
static void test_negative_coordinates(void)
{
    printf("position: south and west truncate too\n");

    for (uint8_t p = 8; p < 32; p += 3) {
        const int32_t got = mesh_position_truncate(MADRID_LON, p);
        const uint32_t mask = (uint32_t)(UINT32_MAX << (32u - p));
        const uint32_t half = (uint32_t)1u << (31u - p);
        const int32_t want = (int32_t)(((uint32_t)MADRID_LON & mask) + half);
        CHECK(got == want, "west, precision %u: got %d want %d", p, got, want);
        CHECK(got < 0, "a western longitude came back positive at precision %u", p);
    }
}

/* Coarser must never be finer. A ladder that is not monotonic would let
 * somebody pick "more private" and get less. */
static void test_bucket_is_monotonic(void)
{
    printf("position: fewer bits is always a bigger square\n");

    uint64_t prev = 0;
    for (uint8_t p = 31; p >= 1; p--) {
        const uint64_t cm = mesh_position_bucket_cm(p);
        CHECK(cm > prev, "precision %u gives %llu cm, not more than %llu at %u bits",
              p, (unsigned long long)cm, (unsigned long long)prev, p + 1);
        prev = cm;
    }

    /* Zero must mean exactly one thing, and it is not "a very small square":
     * the fine end is sub-metre, which is why this is in centimetres at all. */
    CHECK(mesh_position_bucket_cm(31) > 0, "31 bits should still have a square");
    CHECK(mesh_position_bucket_cm(0) == 0, "precision 0 has no square — nothing is sent");
    CHECK(mesh_position_bucket_cm(32) == 0, "precision 32 is exact, not a square");
}

/* Spot values, so the numbers a screen will show are checked rather than
 * assumed. A degree of latitude is ~111 320 m; a bucket is 2^(32-p) units of
 * 1e-7 degrees. */
static void test_bucket_metres(void)
{
    printf("position: the metres a screen would show\n");

    const struct { uint8_t bits; uint32_t lo, hi; } want[] = {
        {11, 23000, 23700},   /* ~23 km  */
        {12, 11500, 11900},   /* ~11.7 km */
        {13,  5700,  6000},   /* ~5.8 km */
        {14,  2850,  3000},   /* ~2.9 km */
        {16,   700,   760},   /* ~730 m  */
        {19,    85,    95},   /* ~91 m   */
    };
    for (size_t i = 0; i < sizeof want / sizeof *want; i++) {
        const uint32_t m = (uint32_t)(mesh_position_bucket_cm(want[i].bits) / 100u);
        CHECK(m >= want[i].lo && m <= want[i].hi,
              "%u bits gives %u m, expected between %u and %u",
              want[i].bits, m, want[i].lo, want[i].hi);
    }
}

int main(void)
{
    printf("mesh_position: precision against firmware v2.7.26.54e0d8d\n");
    test_extremes();
    test_matches_the_firmware_rule();
    test_reports_the_middle_not_the_corner();
    test_negative_coordinates();
    test_bucket_is_monotonic();
    test_bucket_metres();

    if (fails) {
        printf("mesh_position: %d FAILED\n", fails);
        return 1;
    }
    printf("mesh_position: all checks passed\n");
    return 0;
}
