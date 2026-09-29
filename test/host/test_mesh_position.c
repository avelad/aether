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
#include <string.h>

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

/* --- when to send ------------------------------------------------------- */

/* Roughly Madrid; 1e-7 degrees. */
#define LAT0 404168000
#define LON0 (-37038000)

/* Units of 1e-7 degrees per metre of latitude: 1 / 111 320 degrees is
 * 8.98e-6, which is 89.8 units. Getting this wrong by a factor of ten is
 * exactly what the first version of this test did, and it made "100 m" mean a
 * kilometre — the code was right and the test was not. */
#define UNITS_PER_M_LAT 90

static void test_distance(void)
{
    printf("position: distance, with the latitude cosine that matters\n");

    /* A degree of latitude is ~111 320 m, so 100 m north is ~898 units. */
    const uint32_t d = mesh_position_distance_m(LAT0, LON0,
                                                LAT0 + 100 * UNITS_PER_M_LAT, LON0);
    CHECK(d >= 98 && d <= 102, "100 m north measured %u m", d);

    CHECK(mesh_position_distance_m(LAT0, LON0, LAT0, LON0) == 0,
          "the same point is not zero metres apart");

    /* Symmetric: A to B must equal B to A, or a node list shows two distances
     * for one pair depending which way it was computed. */
    const int32_t lat2 = LAT0 + 50000, lon2 = LON0 + 90000;
    CHECK(mesh_position_distance_m(LAT0, LON0, lat2, lon2) ==
          mesh_position_distance_m(lat2, lon2, LAT0, LON0),
          "distance is not symmetric");

    /* THE COSINE. At 40 degrees a degree of longitude is ~0.77 of a degree of
     * latitude, so the same number of units east is markedly SHORTER than the
     * same number north. Omitting the cosine makes them equal, which overstates
     * east-west movement by about 23 % and fires the trigger early. */
    const uint32_t north = mesh_position_distance_m(LAT0, LON0, LAT0 + 100000, LON0);
    const uint32_t east  = mesh_position_distance_m(LAT0, LON0, LAT0, LON0 + 100000);
    CHECK(east < north, "east (%u m) should be shorter than north (%u m) at 40 deg",
          east, north);
    CHECK(east * 100 / north >= 72 && east * 100 / north <= 82,
          "east/north ratio is %u%%, expected about 77%%", east * 100 / north);
}

static void test_should_send(void)
{
    printf("position: movement, the floor, and the plain timer\n");

    const mesh_pos_when_t cfg = {
        .smart = true, .min_distance_m = 100,
        .min_interval_s = 300, .max_interval_s = 7200,
    };

    /* Nothing of ours is out there yet. Always send: a node with no position is
     * invisible on everyone's map. */
    CHECK(mesh_position_should_send(&cfg, false, 0, 0, 0, LAT0, LON0, 0),
          "the first position must go out immediately");

    /* Stationary, inside the timer: nothing. */
    CHECK(!mesh_position_should_send(&cfg, true, LAT0, LON0, 1000,
                                     LAT0, LON0, 1000 + 3600),
          "a stationary node should not transmit inside the timer");

    /* Stationary, past the timer: send anyway, so we do not go silent. */
    CHECK(mesh_position_should_send(&cfg, true, LAT0, LON0, 1000,
                                    LAT0, LON0, 1000 + 7200),
          "the plain timer should fire even standing still");

    /* Moved 200 m, and past the floor: send. */
    const int32_t moved = LAT0 + 200 * UNITS_PER_M_LAT;
    CHECK(mesh_position_should_send(&cfg, true, LAT0, LON0, 1000,
                                    moved, LON0, 1000 + 400),
          "200 m of movement past the floor should send");

    /* Moved 200 m but only 60 s ago. THE FLOOR: without it, a brisk walk
     * transmits continuously and spends the whole duty cycle on itself. */
    CHECK(!mesh_position_should_send(&cfg, true, LAT0, LON0, 1000,
                                     moved, LON0, 1000 + 60),
          "movement inside the minimum interval must NOT send");

    /* Barely moved, past the floor: nothing. */
    const int32_t nudge = LAT0 + 20 * UNITS_PER_M_LAT;
    CHECK(!mesh_position_should_send(&cfg, true, LAT0, LON0, 1000,
                                     nudge, LON0, 1000 + 400),
          "20 m is not movement");

    /* Smart off: only the timer, however far you go. */
    mesh_pos_when_t dumb = cfg;
    dumb.smart = false;
    CHECK(!mesh_position_should_send(&dumb, true, LAT0, LON0, 1000,
                                     moved, LON0, 1000 + 400),
          "with smart off, movement alone must not send");
    CHECK(mesh_position_should_send(&dumb, true, LAT0, LON0, 1000,
                                    LAT0, LON0, 1000 + 7200),
          "with smart off the timer still fires");

    /* A clock that jumps BACKWARDS -- an SNTP step, or a GNSS fix correcting
     * the RTC. Unsigned subtraction gives a huge elapsed time, so this sends
     * rather than wrapping into "never again", which is the failure that would
     * take a node silently off the map until reboot. */
    CHECK(mesh_position_should_send(&cfg, true, LAT0, LON0, 5000,
                                    LAT0, LON0, 1000),
          "a backwards clock must not silence the node forever");

    /* max_interval 0 means no plain timer at all: movement only. */
    mesh_pos_when_t no_timer = cfg;
    no_timer.max_interval_s = 0;
    CHECK(!mesh_position_should_send(&no_timer, true, LAT0, LON0, 1000,
                                     LAT0, LON0, 1000 + 100000),
          "with no timer, standing still must never send");
    CHECK(mesh_position_should_send(&no_timer, true, LAT0, LON0, 1000,
                                    moved, LON0, 1000 + 400),
          "with no timer, movement still sends");

    CHECK(!mesh_position_should_send(NULL, true, 0, 0, 0, 0, 0, 0), "NULL config");
}

/* Expected values computed independently with the forward-azimuth formula in
 * Python, not from our own output. */
static void test_bearing(void)
{
    printf("position: bearing is an angle, not atan2 of two degree differences\n");
    CHECK(mesh_position_bearing_deg(0, 0, 10000000, 0) == 0, "due north");
    CHECK(mesh_position_bearing_deg(0, 0, 0, 10000000) == 90, "due east");
    CHECK(mesh_position_bearing_deg(0, 0, -10000000, 0) == 180, "due south");
    CHECK(mesh_position_bearing_deg(0, 0, 0, -10000000) == 270, "due west");
    /* Madrid -> Barcelona and Madrid -> Sevilla. */
    CHECK(mesh_position_bearing_deg(MADRID_LAT, MADRID_LON, 413874000, 21686000) == 76,
          "Madrid to Barcelona is 75.75, got %u",
          mesh_position_bearing_deg(MADRID_LAT, MADRID_LON, 413874000, 21686000));
    CHECK(mesh_position_bearing_deg(MADRID_LAT, MADRID_LON, 373891000, -59845000) == 211,
          "Madrid to Sevilla is 211.1, got %u",
          mesh_position_bearing_deg(MADRID_LAT, MADRID_LON, 373891000, -59845000));
    /* The trap: one degree north AND one east at 40 N is 36.9, not 45. */
    CHECK(mesh_position_bearing_deg(400000000, 0, 410000000, 10000000) == 37,
          "one degree each way at 40 N is 36.9 degrees, got %u",
          mesh_position_bearing_deg(400000000, 0, 410000000, 10000000));
    CHECK(mesh_position_bearing_deg(5, 5, 5, 5) == 0, "the same point is 0, never garbage");
    CHECK(mesh_position_bearing_deg(0, 1799999999, 0, -1799999999) == 90,
          "across the antimeridian the short way is east");

    /* Two points 0.0002 degrees apart either side of 180: about 22 m at the
     * equator. Without the wrap this is 40 000 km. */
    CHECK(mesh_position_distance_m(0, 1799999000, 0, -1799999000) < 50,
          "the distance across the antimeridian must be the short one, got %u m",
          (unsigned)mesh_position_distance_m(0, 1799999000, 0, -1799999000));

    CHECK(!strcmp(mesh_position_compass8(0), "N") && !strcmp(mesh_position_compass8(22), "N") &&
          !strcmp(mesh_position_compass8(23), "NE") && !strcmp(mesh_position_compass8(45), "NE") &&
          !strcmp(mesh_position_compass8(90), "E") && !strcmp(mesh_position_compass8(211), "SW") &&
          !strcmp(mesh_position_compass8(270), "W") && !strcmp(mesh_position_compass8(337), "NW") &&
          !strcmp(mesh_position_compass8(338), "N") && !strcmp(mesh_position_compass8(359), "N"),
          "eight points, edges at 22.5 degrees");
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
    test_distance();
    test_should_send();
    test_bearing();

    if (fails) {
        printf("mesh_position: %d FAILED\n", fails);
        return 1;
    }
    printf("mesh_position: all checks passed\n");
    return 0;
}
