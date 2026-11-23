/* svc_trackers — the difference between "near me" and "following me".
 *
 * The failure this guards is a false alarm. A detector that flags every tag in
 * a café teaches people to dismiss the notification, and then the one that
 * mattered is dismissed too. So most of these tests are about NOT alerting.
 */
#include <stdio.h>
#include <string.h>

#include "svc_trackers.h"

static int fails;
#define CHECK(c, m)                    \
    do {                               \
        if (!(c)) {                    \
            printf("  FAIL: %s\n", m); \
            fails++;                   \
        }                              \
    } while (0)

static const uint8_t TAG[6] = {0xa1, 0xb2, 0xc3, 0xd4, 0xe5, 0xf6};
static const uint8_t TAG2[6] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66};

/* `seen` is what scan_table would have written: when the tag was last heard.
 * svc_trackers reads that rather than the poll time, so these tests can jump
 * ten minutes at a step without the service aging its own suspects out. */
static uint32_t s_seen;

static void put(scan_dev_table_t *t, const uint8_t addr[6], ble_kind_t kind)
{
    t->n = 0;
    memset(&t->e[0], 0, sizeof t->e[0]);
    memcpy(t->e[0].addr, addr, 6);
    t->e[0].kind = (uint8_t)kind;
    t->e[0].last_seen_ms = s_seen;
    t->n = 1;
}

/* Advance the clock for both the table and the caller. */
static void tick(scan_dev_table_t *t, uint32_t ms)
{
    s_seen = ms;
    for (size_t i = 0; i < t->n; i++) {
        t->e[i].last_seen_ms = ms;
    }
}

static void put2(scan_dev_table_t *t, ble_kind_t k1, ble_kind_t k2)
{
    put(t, TAG, k1);
    memset(&t->e[1], 0, sizeof t->e[1]);
    memcpy(t->e[1].addr, TAG2, 6);
    t->e[1].kind = (uint8_t)k2;
    t->n = 2;
}

/* Madrid-ish, and a point 400 m north of it. */
#define LAT0     40.4168
#define LON0     (-3.7038)
#define LAT_400M (LAT0 + 0.0036)

/* A fix that passes every quality gate, and a position-less sample. */
static const trk_fix_t *at(double lat, double lon)
{
    static trk_fix_t f;
    f = (trk_fix_t){.valid = true, .three_d = true, .hdop = 0.9f, .sats_used = 9, .lat = lat, .lon = lon};
    return &f;
}
#define NOFIX ((const trk_fix_t *)0)

/* Every test starts with a fix that has already settled where it begins, so
 * the times below are those of the behaviour under test. Fed one second at a
 * time with no tags in range, as the service is driven. Returns the time at
 * which the fix counts as settled. */
static uint32_t settled_at(double lat, double lon)
{
    scan_dev_table_t empty = {0};
    for (uint32_t ms = 0; ms <= TRK_FIX_SETTLE_MS; ms += 1000) {
        svc_trackers_update(&empty, at(lat, lon), ms);
    }
    return TRK_FIX_SETTLE_MS;
}

static void test_follows_you(void)
{
    printf("A tag that travels with you alerts\n");
    svc_trackers_reset();
    const uint32_t T0 = settled_at(LAT0, LON0);
    scan_dev_table_t t = {0};
    put(&t, TAG, BLE_KIND_APPLE_FINDMY);

    uint8_t got[6];
    tick(&t, T0 + 0);
    svc_trackers_update(&t, at(LAT0, LON0), T0 + 0);
    CHECK(!svc_trackers_take_alert(got), "not on the first sighting");

    /* Long enough, but standing still. */
    tick(&t, T0 + TRK_MIN_MS + 1000);
    svc_trackers_update(&t, at(LAT0, LON0), T0 + TRK_MIN_MS + 1000);
    CHECK(!svc_trackers_take_alert(got), "time alone is not evidence — a waiting room");

    /* Now the same tag, and we have moved 400 m. */
    tick(&t, T0 + TRK_MIN_MS + 2000);
    svc_trackers_update(&t, at(LAT_400M, LON0), T0 + TRK_MIN_MS + 2000);
    CHECK(svc_trackers_take_alert(got), "time AND distance alerts");
    CHECK(memcmp(got, TAG, 6) == 0, "and names the right tag");
    CHECK(!svc_trackers_take_alert(got), "only once per tag");
    CHECK(svc_trackers_is_suspect(TAG), "and it stays flagged for the list");
}

static void test_moving_but_brief(void)
{
    printf("Distance without time does not alert\n");
    svc_trackers_reset();
    const uint32_t T0 = settled_at(LAT0, LON0);
    scan_dev_table_t t = {0};
    put(&t, TAG, BLE_KIND_APPLE_FINDMY);
    uint8_t got[6];

    tick(&t, T0 + 0);
    svc_trackers_update(&t, at(LAT0, LON0), T0 + 0);
    /* Drove past a stationary tag: 400 m covered, but only a minute. */
    tick(&t, T0 + 60u * 1000u);
    svc_trackers_update(&t, at(LAT_400M, LON0), T0 + 60u * 1000u);
    CHECK(!svc_trackers_take_alert(got), "a minute is passing it, not being followed");
}

static void test_no_fix_never_alerts(void)
{
    printf("Without GNSS it does not guess\n");
    svc_trackers_reset();
    const uint32_t T0 = settled_at(LAT0, LON0);
    scan_dev_table_t t = {0};
    put(&t, TAG, BLE_KIND_APPLE_FINDMY);
    uint8_t got[6];

    for (uint32_t ms = 0; ms <= TRK_MIN_MS * 3; ms += 60u * 1000u) {
        tick(&t, T0 + ms);
        svc_trackers_update(&t, NOFIX, T0 + ms);
    }

    CHECK(!svc_trackers_take_alert(got), "no fix means no evidence of movement, so no alert");
    CHECK(svc_trackers_count() == 1, "it is still tracked, just not accused");
}

static void test_time_without_fix_does_not_count(void)
{
    printf("Presence before the first fix does not count towards the time\n");
    svc_trackers_reset();
    const uint32_t T0 = settled_at(LAT0, LON0);
    scan_dev_table_t t = {0};
    put(&t, TAG, BLE_KIND_APPLE_FINDMY);
    uint8_t got[6];

    /* Half an hour indoors with the tag beside the board and no fix. */
    uint32_t ms = 0;
    for (; ms <= 30u * 60u * 1000u; ms += 60u * 1000u) {
        tick(&t, T0 + ms);
        svc_trackers_update(&t, NOFIX, T0 + ms);
    }
    /* The fix comes back and settles where the board is, then one 400 m away
     * five seconds later. The origin is fresh, so the ten minutes have not
     * begun: the half hour without a position earned nothing. */
    const uint32_t back = ms;
    for (; ms <= back + TRK_FIX_SETTLE_MS; ms += 1000u) {
        tick(&t, T0 + ms);
        svc_trackers_update(&t, at(LAT0, LON0), T0 + ms);
    }
    ms += 5000u;
    tick(&t, T0 + ms);
    svc_trackers_update(&t, at(LAT_400M, LON0), T0 + ms);
    CHECK(!svc_trackers_take_alert(got), "the ten minutes start with the fix, not with the first sighting");

    /* Ten minutes with a fix and still 400 m from where the fix began: that
     * is the same evidence test_follows_you accepts, and it still alerts. */
    ms += TRK_MIN_MS;
    tick(&t, T0 + ms);
    svc_trackers_update(&t, at(LAT_400M, LON0), T0 + ms);
    CHECK(svc_trackers_take_alert(got), "time and distance with a fix still alert");
}

/* Feed `fix` once a second over [from, to], tag in range throughout. */
static void hold(scan_dev_table_t *t, const trk_fix_t *fix, uint32_t from, uint32_t to)
{
    trk_fix_t f = fix ? *fix : (trk_fix_t){0};
    for (uint32_t ms = from; ms <= to; ms += 1000u) {
        tick(t, ms);
        svc_trackers_update(t, fix ? &f : NOFIX, ms);
    }
}

static void test_converging_first_fix_is_not_an_origin(void)
{
    printf("A first fix still converging is not where the board is\n");
    svc_trackers_reset();
    scan_dev_table_t t = {0};
    put(&t, TAG, BLE_KIND_APPLE_FINDMY);
    uint8_t got[6];

    /* Cold start beside the owner's tag: the first twenty seconds of fixes,
     * already 3D with a good HDOP, sit 400 m away; then the solution settles
     * on the real place and the board never moves for eleven minutes. Taken
     * from the first fix, that is a 400 m walk over ten minutes. */
    hold(&t, at(LAT_400M, LON0), 0, 20u * 1000u);
    hold(&t, at(LAT0, LON0), 21u * 1000u, 21u * 1000u + TRK_MIN_MS + 60u * 1000u);
    CHECK(!svc_trackers_take_alert(got), "a still board does not accuse its tag");
    CHECK(svc_trackers_fix_settled(), "and the fix did settle in the end");
}

static void test_poor_fixes_never_settle(void)
{
    printf("A fix that is valid but poor is not a position\n");
    struct {
        const char *why;
        trk_fix_t f;
    } poor[] = {
        {"HDOP above the limit", {true, true, 3.5f, 9, 0, 0}},
        {"HDOP not reported", {true, true, 0.0f, 9, 0, 0}},
        {"a 2D fix", {true, false, 0.9f, 9, 0, 0}},
        {"too few satellites", {true, true, 0.9f, 5, 0, 0}},
        {"not valid", {false, true, 0.9f, 9, 0, 0}},
    };
    for (size_t i = 0; i < sizeof poor / sizeof poor[0]; i++) {
        svc_trackers_reset();
        scan_dev_table_t t = {0};
        put(&t, TAG, BLE_KIND_APPLE_FINDMY);
        uint8_t got[6];

        /* A real journey: 400 m over twenty minutes, every sample poor. */
        trk_fix_t a = poor[i].f, b = poor[i].f;
        a.lat = LAT0;
        a.lon = LON0;
        b.lat = LAT_400M;
        b.lon = LON0;
        hold(&t, &a, 0, 10u * 60u * 1000u);
        hold(&t, &b, 10u * 60u * 1000u + 1000u, 20u * 60u * 1000u);
        CHECK(!svc_trackers_fix_settled(), poor[i].why);
        CHECK(!svc_trackers_take_alert(got), poor[i].why);
    }

    /* The limits themselves pass: HDOP exactly at the maximum, exactly the
     * minimum number of satellites. */
    svc_trackers_reset();
    scan_dev_table_t t = {0};
    trk_fix_t edge = {true, true, TRK_FIX_HDOP_MAX, TRK_FIX_SATS_MIN, LAT0, LON0};
    hold(&t, &edge, 0, TRK_FIX_SETTLE_MS);
    CHECK(svc_trackers_fix_settled(), "the limits are inclusive");
}

static void test_settling_needs_an_unbroken_run(void)
{
    printf("One poor sample restarts the wait\n");
    svc_trackers_reset();
    scan_dev_table_t t = {0};

    hold(&t, at(LAT0, LON0), 0, TRK_FIX_SETTLE_MS - 1000u);
    CHECK(!svc_trackers_fix_settled(), "one second short is not settled");

    trk_fix_t bad = *at(LAT0, LON0);
    bad.hdop = 9.0f;
    hold(&t, &bad, TRK_FIX_SETTLE_MS, TRK_FIX_SETTLE_MS);
    /* Good again from here: the full wait counts from this sample. */
    const uint32_t again = TRK_FIX_SETTLE_MS + 1000u;
    hold(&t, at(LAT0, LON0), again, again + TRK_FIX_SETTLE_MS - 1000u);
    CHECK(!svc_trackers_fix_settled(), "the earlier good run does not carry over");
    hold(&t, at(LAT0, LON0), again + TRK_FIX_SETTLE_MS, again + TRK_FIX_SETTLE_MS);
    CHECK(svc_trackers_fix_settled(), "a full unbroken run settles");
}

static void test_reacquired_fix_waits_again(void)
{
    printf("A fix regained after losing it settles again before it counts\n");
    svc_trackers_reset();
    const uint32_t T0 = settled_at(LAT0, LON0);
    scan_dev_table_t t = {0};
    put(&t, TAG, BLE_KIND_APPLE_FINDMY);
    uint8_t got[6];

    /* Eleven minutes still with the tag, then the fix drops for a minute (a
     * tunnel, a building) and comes back 400 m off while the solution
     * reconverges. The board has not moved. */
    hold(&t, at(LAT0, LON0), T0, T0 + TRK_MIN_MS + 60u * 1000u);
    const uint32_t lost = T0 + TRK_MIN_MS + 61u * 1000u;
    hold(&t, NOFIX, lost, lost + 60u * 1000u);
    const uint32_t back = lost + 61u * 1000u;
    hold(&t, at(LAT_400M, LON0), back, back + TRK_FIX_SETTLE_MS - 1000u);
    CHECK(!svc_trackers_take_alert(got), "the re-acquisition jump is not a walk");
}

static void test_settle_across_rollover(void)
{
    printf("The settling wait survives the tick rollover\n");
    svc_trackers_reset();
    scan_dev_table_t t = {0};
    const uint32_t start = 0xFFFFFFFFu - 10u * 1000u;
    hold(&t, at(LAT0, LON0), start, 0xFFFFFFFFu - 1000u);
    /* Continue across the wrap until TRK_FIX_SETTLE_MS have passed. */
    for (uint32_t ms = start + 10u * 1000u; ms != start + TRK_FIX_SETTLE_MS + 1000u; ms += 1000u) {
        tick(&t, ms);
        svc_trackers_update(&t, at(LAT0, LON0), ms);
        if (ms == start + TRK_FIX_SETTLE_MS - 1000u) {
            CHECK(!svc_trackers_fix_settled(), "not before the wait is over");
        }
    }
    CHECK(svc_trackers_fix_settled(), "settled after the wait, across the wrap");
}

static void test_ignores_non_tags(void)
{
    printf("AirPods and pairing beacons are not trackers\n");
    svc_trackers_reset();
    const uint32_t T0 = settled_at(LAT0, LON0);
    scan_dev_table_t t = {0};
    uint8_t got[6];

    /* Continuity is your own kit; Fast Pair is a pairing beacon. Flagging them
     * would bury the one alert that matters. */
    put2(&t, BLE_KIND_APPLE_CONTINUITY, BLE_KIND_GOOGLE_FAST_PAIR);
    tick(&t, T0 + 0);
    svc_trackers_update(&t, at(LAT0, LON0), T0 + 0);
    tick(&t, T0 + TRK_MIN_MS + 2000);
    svc_trackers_update(&t, at(LAT_400M, LON0), T0 + TRK_MIN_MS + 2000);
    CHECK(!svc_trackers_take_alert(got), "neither alerts");
    CHECK(svc_trackers_count() == 0, "neither is even tracked");
}

static void test_gap_forgets(void)
{
    printf("A tag that stops appearing is forgotten\n");
    svc_trackers_reset();
    const uint32_t T0 = settled_at(LAT0, LON0);
    scan_dev_table_t t = {0};
    put(&t, TAG, BLE_KIND_TILE);
    uint8_t got[6];

    tick(&t, T0 + 0);
    svc_trackers_update(&t, at(LAT0, LON0), T0 + 0);
    CHECK(svc_trackers_count() == 1, "tracked");

    /* Four minutes later it is gone from the table. */
    t.n = 0;
    svc_trackers_update(&t, at(LAT0, LON0), T0 + 4u * 60u * 1000u);
    CHECK(svc_trackers_count() == 0, "dropped once it stopped appearing");

    /* And a fresh appearance starts its clock again, so it cannot inherit
     * ten minutes of credit from a previous encounter. */
    put(&t, TAG, BLE_KIND_TILE);
    tick(&t, T0 + 5u * 60u * 1000u);
    svc_trackers_update(&t, at(LAT0, LON0), T0 + 5u * 60u * 1000u);
    tick(&t, T0 + 5u * 60u * 1000u + 1000);
    svc_trackers_update(&t, at(LAT_400M, LON0), T0 + 5u * 60u * 1000u + 1000);
    CHECK(!svc_trackers_take_alert(got), "the clock restarted, so no instant alert");
}

static void test_jitter_is_not_movement(void)
{
    printf("GNSS jitter while standing still is not a journey\n");
    svc_trackers_reset();
    const uint32_t T0 = settled_at(LAT0, LON0);
    scan_dev_table_t t = {0};
    put(&t, TAG, BLE_KIND_APPLE_FINDMY);
    uint8_t got[6];

    /* Twenty minutes at the cadence the service is actually driven at — one
     * second — with the fix wobbling a few metres each way. That is 1 200
     * samples: summed step by step it is kilometres and would alert within
     * minutes; measured from where the tag first appeared it is four metres.
     *
     * Polling this once a minute instead would let a step-summing
     * implementation pass, because 20 steps never reach the threshold. The test has to run
     * at the rate the code runs at or it is testing something else. */
    tick(&t, T0 + 0);
    svc_trackers_update(&t, at(LAT0, LON0), T0 + 0);
    for (uint32_t ms = 1000; ms <= 20u * 60u * 1000u; ms += 1000) {
        double wobble = ((ms / 1000) % 2) ? 0.00004 : -0.00004;  /* ~4 m */
        tick(&t, T0 + ms);
        svc_trackers_update(&t, at(LAT0 + wobble, LON0 + wobble), T0 + ms);
    }
    CHECK(!svc_trackers_take_alert(got), "jitter does not accumulate into a walk");
}

static void test_rollover(void)
{
    printf("The 49.7-day tick rollover does not clear the list\n");
    svc_trackers_reset();
    const uint32_t T0 = settled_at(LAT0, LON0);
    scan_dev_table_t t = {0};
    put(&t, TAG, BLE_KIND_TILE);

    uint32_t late = 0xFFFFFF00u;
    tick(&t, T0 + late);
    svc_trackers_update(&t, at(LAT0, LON0), T0 + late);
    CHECK(svc_trackers_count() == 1, "tracked before the wrap");
    /* Just after the wrap: 512 ms later in real time. */
    tick(&t, T0 + late + 512u);
    svc_trackers_update(&t, at(LAT0, LON0), T0 + late + 512u);
    CHECK(svc_trackers_count() == 1, "still tracked across the wrap");
}

int main(void)
{
    printf("svc_trackers host tests\n");
    test_follows_you();
    test_moving_but_brief();
    test_no_fix_never_alerts();
    test_time_without_fix_does_not_count();
    test_converging_first_fix_is_not_an_origin();
    test_poor_fixes_never_settle();
    test_settling_needs_an_unbroken_run();
    test_reacquired_fix_waits_again();
    test_settle_across_rollover();
    test_ignores_non_tags();
    test_gap_forgets();
    test_jitter_is_not_movement();
    test_rollover();
    if (fails) {
        printf("%d FAILED\n", fails);
        return 1;
    }
    printf("svc_trackers: all pass\n");
    return 0;
}
