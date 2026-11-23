/* Host test for the NMEA parser: no hardware, no ESP-IDF. Build+run with
 * test/host/run.sh — the only part of Aether verifiable off-device. */
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "svc_gnss.h"

static int fails;
#define CHECK(cond, msg)                 \
    do {                                 \
        if (!(cond)) {                   \
            printf("  FAIL: %s\n", msg); \
            fails++;                     \
        }                                \
    } while (0)
#define NEAR(a, b, eps) (fabs((double)(a) - (double)(b)) < (eps))

/* Real-shaped sentences: Madrid-ish, 3D fix, three constellations in view. */
static const char *CAPTURE =
    "$GPRMC,093000.000,A,4025.1234,N,00341.5678,W,2.70,259.4,210726,,,A*XX\r\n"
    "$GPGGA,093000.000,4025.1234,N,00341.5678,W,1,09,0.94,667.3,M,49.2,M,,*XX\r\n"
    "$GPGSA,A,3,28,07,30,08,,,,,,,,,1.80,0.94,1.53*XX\r\n"
    "$GPGSV,2,1,05,28,68,045,48,07,35,120,32,30,22,200,25,08,15,310,20*XX\r\n"
    "$GPGSV,2,2,05,05,05,090,00*XX\r\n"
    "$GLGSV,1,1,02,86,55,190,44,66,12,300,18*XX\r\n";

static void test_fix(void)
{
    printf("fix from RMC/GGA/GSA\n");
    gnss_parser_t *p = gnss_parser_create();
    gnss_parser_feed(p, CAPTURE, strlen(CAPTURE));

    gnss_state_t st;
    gnss_parser_state(p, &st);

    CHECK(st.valid, "RMC should report a valid fix");
    CHECK(st.fix == GNSS_FIX_3D, "GSA mode 3 should be a 3D fix");
    /* 4025.1234 N -> 40 deg + 25.1234/60 min. The classic NMEA trap. */
    CHECK(NEAR(st.lat, 40.418723, 1e-5), "latitude should convert ddmm.mmmm -> degrees");
    CHECK(NEAR(st.lon, -3.692797, 1e-5), "longitude should be negative for W");
    CHECK(NEAR(st.speed_kmh, 2.70 * 1.852, 0.01), "speed should convert knots -> km/h");
    CHECK(NEAR(st.course_deg, 259.4, 0.01), "course should come from RMC");
    CHECK(NEAR(st.altitude_m, 667.3, 0.01), "altitude should come from GGA");
    CHECK(st.sats_used == 9, "GGA reports 9 satellites used");
    CHECK(st.year == 2026 && st.month == 7 && st.day == 21, "UTC date from RMC");
    CHECK(st.hour == 9 && st.minute == 30, "UTC time from RMC");
    gnss_parser_destroy(p);
}

static void test_satellites(void)
{
    printf("satellites from GSV, across constellations\n");
    gnss_parser_t *p = gnss_parser_create();
    gnss_parser_feed(p, CAPTURE, strlen(CAPTURE));

    gnss_sat_t sats[GNSS_MAX_SATS];
    int n = gnss_parser_sats(p, sats, GNSS_MAX_SATS);
    CHECK(n == 7, "5 GPS + 2 GLONASS satellites in view");

    int gps = 0, glo = 0, used = 0, zero_cno = 0;
    const gnss_sat_t *s28 = NULL;
    for (int i = 0; i < n; i++) {
        if (sats[i].cons == GNSS_CONS_GPS) {
            gps++;
        }
        if (sats[i].cons == GNSS_CONS_GLONASS) {
            glo++;
        }
        if (sats[i].used) {
            used++;
        }
        if (sats[i].cno == 0) {
            zero_cno++;
        }
        if (sats[i].prn == 28) {
            s28 = &sats[i];
        }
    }
    CHECK(gps == 5, "talker $GP should map to GPS");
    CHECK(glo == 2, "talker $GL should map to GLONASS");
    CHECK(used == 4, "GSA lists 4 PRNs, so 4 satellites are in use");
    CHECK(zero_cno == 1, "PRN 5 is tracked but has no signal");

    CHECK(s28 != NULL, "PRN 28 should be present");
    if (s28) {
        CHECK(s28->elevation == 68 && s28->azimuth == 45 && s28->cno == 48,
            "PRN 28 elevation/azimuth/C-N0 should parse");
        CHECK(s28->used, "PRN 28 is in the GSA list, so it is in use");
    }
    gnss_parser_destroy(p);
}

static void test_robustness(void)
{
    printf("robustness\n");
    gnss_parser_t *p = gnss_parser_create();

    /* Split mid-sentence: the parser must reassemble across feeds. */
    const char *a = "$GPRMC,093000.000,A,4025.1234,N,003";
    const char *b = "41.5678,W,2.70,259.4,210726,,,A*XX\r\n";
    gnss_parser_feed(p, a, strlen(a));
    gnss_state_t mid;
    gnss_parser_state(p, &mid);
    CHECK(!mid.valid, "a partial sentence must not be acted on");
    gnss_parser_feed(p, b, strlen(b));
    gnss_parser_state(p, &mid);
    CHECK(mid.valid, "the sentence should apply once completed");

    /* Junk and truncated sentences must not corrupt state or crash. */
    const char *junk = "garbage no dollar\r\n$GPGSV,1,1\r\n$\r\n\r\n";
    gnss_parser_feed(p, junk, strlen(junk));
    gnss_state_t after;
    gnss_parser_state(p, &after);
    CHECK(after.valid, "junk should leave the previous fix intact");

    /* A void fix clears validity. */
    const char *v = "$GPRMC,093100.000,V,,,,,,,210726,,,N*XX\r\n";
    gnss_parser_feed(p, v, strlen(v));
    gnss_parser_state(p, &after);
    CHECK(!after.valid, "RMC status V means no fix");
    gnss_parser_destroy(p);
}

static void test_epoch(void)
{
    printf("UTC calendar -> epoch (no timezone involvement)\n");
    gnss_state_t st = {0};

    st.year = 1970;
    st.month = 1;
    st.day = 1;
    CHECK(gnss_utc_to_epoch(&st) == 0, "the epoch itself is 0");

    st.year = 2000;
    st.month = 1;
    st.day = 1;
    CHECK(gnss_utc_to_epoch(&st) == 946684800, "Y2K midnight UTC");

    /* 2024 is a leap year: 29 Feb must exist and land correctly. */
    st.year = 2024;
    st.month = 2;
    st.day = 29;
    st.hour = 12;
    st.minute = 34;
    st.second = 56;
    CHECK(gnss_utc_to_epoch(&st) == 1709210096, "leap day with time-of-day");

    st.year = 2026;
    st.month = 7;
    st.day = 21;
    st.hour = 9;
    st.minute = 30;
    st.second = 0;
    CHECK(gnss_utc_to_epoch(&st) == 1784626200, "a date from the capture");

    gnss_state_t bad = {0};
    CHECK(gnss_utc_to_epoch(&bad) == 0, "an unset date yields 0");
    bad.year = 2026;
    bad.month = 13;
    bad.day = 1;
    CHECK(gnss_utc_to_epoch(&bad) == 0, "an impossible month is rejected");
    gnss_parser_destroy(NULL);
}

/* THREE CONSTELLATIONS, THREE GSA SENTENCES, ONE CYCLE.
 *
 * This is the shape a multi-constellation receiver actually emits. A parser
 * that clears its used-list before every GSA marks only the last talker's
 * satellites, and which one that is depends on arrival order: BeiDou
 * satellites appear in the sky view and vanish a second later.
 *
 * The BeiDou numbers are deliberately global here (201..237, as $GNGSA reports
 * them) while $BDGSV numbers the same satellites 1..37, because that mismatch
 * is the other half of the trap: unnormalised, a BeiDou satellite is in view
 * forever and never in use. Note PRN 5 exists in both GPS and BeiDou -- if the
 * two are compared by number alone, the wrong one lights up. */
static const char *MULTI =
    "$GNRMC,093000.000,A,4025.1234,N,00341.5678,W,0.10,0.0,210726,,,A*XX\r\n"
    "$GNGGA,093000.000,4025.1234,N,00341.5678,W,1,12,0.80,667.3,M,49.2,M,,*XX\r\n"
    "$GPGSV,1,1,02,05,68,045,44,07,35,120,40*XX\r\n"
    "$GLGSV,1,1,02,86,55,190,45,66,12,300,38*XX\r\n"
    "$BDGSV,1,1,02,05,40,150,42,12,25,210,36*XX\r\n"
    "$GPGSA,A,3,05,07,,,,,,,,,,,1.80,0.94,1.53*XX\r\n"
    "$GLGSA,A,3,86,,,,,,,,,,,,1.80,0.94,1.53*XX\r\n"
    "$GNGSA,A,3,205,,,,,,,,,,,,1.80,0.94,1.53*XX\r\n";

static void test_multi_constellation(void)
{
    printf("GSA across GPS, GLONASS and BeiDou in one cycle\n");
    gnss_parser_t *p = gnss_parser_create();
    gnss_parser_feed(p, MULTI, strlen(MULTI));

    gnss_sat_t sats[GNSS_MAX_SATS];
    int n = gnss_parser_sats(p, sats, GNSS_MAX_SATS);
    CHECK(n == 6, "2 GPS + 2 GLONASS + 2 BeiDou in view");

    int used_gps = 0, used_glo = 0, used_bds = 0;
    bool gps5_used = false, bds5_used = false, bds12_used = false;
    for (int i = 0; i < n; i++) {
        if (!sats[i].used) {
            continue;
        }
        if (sats[i].cons == GNSS_CONS_GPS) {
            used_gps++;
            if (sats[i].prn == 5) {
                gps5_used = true;
            }
        }
        if (sats[i].cons == GNSS_CONS_GLONASS) {
            used_glo++;
        }
        if (sats[i].cons == GNSS_CONS_BEIDOU) {
            used_bds++;
            if (sats[i].prn == 5) {
                bds5_used = true;
            }
            if (sats[i].prn == 12) {
                bds12_used = true;
            }
        }
    }

    /* The whole point: every constellation's GSA survives the cycle. */
    CHECK(used_gps == 2, "both GPS satellites from $GPGSA are in use");
    CHECK(used_glo == 1, "the GLONASS satellite from $GLGSA is in use");
    CHECK(used_bds == 1, "the BeiDou satellite from $GNGSA is in use");

    /* 205 in $GNGSA is 5 in $BDGSV -- the same satellite. */
    CHECK(bds5_used, "BeiDou 205 (global) matches BeiDou 5 (local)");
    CHECK(gps5_used, "GPS 5 is used on its own account, from $GPGSA");
    CHECK(!bds12_used, "BeiDou 12 was never in a GSA and must stay unused");

    /* A second cycle replaces the first rather than accumulating: this time
     * only GPS 7 is in the solution, so GPS 5 must go out. */
    static const char *CYCLE2 = "$GPGSA,A,3,07,,,,,,,,,,,,1.80,0.94,1.53*XX\r\n";
    gnss_parser_feed(p, CYCLE2, strlen(CYCLE2));
    n = gnss_parser_sats(p, sats, GNSS_MAX_SATS);
    int still_used = 0;
    for (int i = 0; i < n; i++) {
        if (sats[i].used) {
            still_used++;
        }
    }
    CHECK(still_used == 1, "a repeated talker starts a new cycle and clears the last");

    gnss_parser_destroy(p);
}

/* A CONSTELLATION THAT STOPS TALKING HAS TO LEAVE THE SKY VIEW.
 *
 * do_gsv() replaces the satellites of whichever constellation just reported and
 * keeps the others, which is right while all of them are reporting. Turn one
 * off in Settings and its sentences simply stop -- so without ageing, its
 * satellites stay listed for ever. Selecting GPS + GLONASS and restarting cold
 * still showed BeiDou. */
static void test_stale_constellation(void)
{
    printf("a constellation that stops reporting drops out\n");
    gnss_parser_t *p = gnss_parser_create();

    static const char *BOTH =
        "$GPGSV,1,1,02,05,68,045,44,07,35,120,40*XX\r\n"
        "$BDGSV,1,1,02,12,40,150,42,41,25,210,36*XX\r\n";
    gnss_parser_feed(p, BOTH, strlen(BOTH));

    gnss_sat_t sats[GNSS_MAX_SATS];
    CHECK(gnss_parser_sats(p, sats, GNSS_MAX_SATS) == 4, "2 GPS + 2 BeiDou to start");

    /* BeiDou goes quiet; GPS keeps reporting, one RMC per cycle. */
    static const char *GPS_ONLY_CYCLE =
        "$GPRMC,093000.000,A,4025.1234,N,00341.5678,W,0.1,0.0,210726,,,A*XX\r\n"
        "$GPGSV,1,1,02,05,68,045,44,07,35,120,40*XX\r\n";
    for (int i = 0; i < 15; i++) {
        gnss_parser_feed(p, GPS_ONLY_CYCLE, strlen(GPS_ONLY_CYCLE));
    }

    int n = gnss_parser_sats(p, sats, GNSS_MAX_SATS);
    int gps = 0, bds = 0;
    for (int i = 0; i < n; i++) {
        if (sats[i].cons == GNSS_CONS_GPS) {
            gps++;
        }
        if (sats[i].cons == GNSS_CONS_BEIDOU) {
            bds++;
        }
    }
    CHECK(bds == 0, "BeiDou stopped reporting and must leave the list");
    CHECK(gps == 2, "GPS is still reporting and must stay");

    /* And it comes back the moment it speaks again. */
    static const char *BDS_AGAIN = "$BDGSV,1,1,01,12,40,150,42*XX\r\n";
    gnss_parser_feed(p, BDS_AGAIN, strlen(BDS_AGAIN));
    n = gnss_parser_sats(p, sats, GNSS_MAX_SATS);
    bds = 0;
    for (int i = 0; i < n; i++) {
        if (sats[i].cons == GNSS_CONS_BEIDOU) {
            bds++;
        }
    }
    CHECK(bds == 1, "a constellation that speaks again is listed again");

    gnss_parser_destroy(p);
}

/* GROUPS THAT INTERLEAVE MUST NOT WIPE EACH OTHER.
 *
 * GSV arrives as "message k of N" and a multi-constellation receiver can put
 * another constellation's group in the middle of one. Staging into a single
 * shared buffer that any "message 1" resets would make the interrupted group
 * lose everything it had collected -- GLONASS sends one short group and would
 * survive; GPS and BeiDou send several and would keep losing theirs. */
static void test_interleaved_gsv(void)
{
    printf("interleaved GSV groups keep all their satellites\n");
    gnss_parser_t *p = gnss_parser_create();

    static const char *INTERLEAVED =
        "$GPGSV,2,1,04,05,68,045,44,07,35,120,40*XX\r\n"
        "$GLGSV,1,1,02,70,55,190,45,86,12,300,38*XX\r\n"   /* cuts in */
        "$GPGSV,2,2,04,13,20,220,31,15,10,300,28*XX\r\n";
    gnss_parser_feed(p, INTERLEAVED, strlen(INTERLEAVED));

    gnss_sat_t sats[GNSS_MAX_SATS];
    int n = gnss_parser_sats(p, sats, GNSS_MAX_SATS);
    int gps = 0, glo = 0;
    for (int i = 0; i < n; i++) {
        if (sats[i].cons == GNSS_CONS_GPS) {
            gps++;
        }
        if (sats[i].cons == GNSS_CONS_GLONASS) {
            glo++;
        }
    }
    CHECK(gps == 4, "both halves of the interrupted GPS group survive");
    CHECK(glo == 2, "and the group that cut in is there too");

    gnss_parser_destroy(p);
}

/* GSA UNDER THE COMBINED TALKER, TOLD APART BY THE SYSTEM ID.
 *
 * Taken from a capture off this board's own receiver: every GSA arrives as
 * $GNGSA and the constellations are distinguished only by the last field --
 * 1 GPS, 2 GLONASS. Keying the per-cycle reset on the talker made the second
 * sentence look like a repeat of the first and wipe it, which is why "in use"
 * kept collapsing to one constellation on real hardware after the talker-based
 * fix had supposedly solved it. */
static void test_gnGsa_system_id(void)
{
    printf("GSA under $GN, separated by the system id field\n");
    gnss_parser_t *p = gnss_parser_create();

    static const char *CAPTURE =
        "$GPGSV,1,1,02,05,68,045,44,07,35,120,40*XX\r\n"
        "$GLGSV,1,1,02,70,55,190,45,86,12,300,38*XX\r\n"
        "$GNGSA,A,3,05,07,,,,,,,,,,,2.1,1.1,1.8,1*XX\r\n"    /* system 1 = GPS */
        "$GNGSA,A,3,70,86,,,,,,,,,,,2.1,1.1,1.8,2*XX\r\n";   /* system 2 = GLONASS */
    gnss_parser_feed(p, CAPTURE, strlen(CAPTURE));

    gnss_sat_t sats[GNSS_MAX_SATS];
    int n = gnss_parser_sats(p, sats, GNSS_MAX_SATS);
    int used_gps = 0, used_glo = 0;
    for (int i = 0; i < n; i++) {
        if (!sats[i].used) {
            continue;
        }
        if (sats[i].cons == GNSS_CONS_GPS) {
            used_gps++;
        }
        if (sats[i].cons == GNSS_CONS_GLONASS) {
            used_glo++;
        }
    }
    CHECK(used_gps == 2, "the GPS GSA survives the GLONASS one that follows it");
    CHECK(used_glo == 2, "and the GLONASS GSA is applied too");

    gnss_parser_destroy(p);
}

/* A GROUP IS PUBLISHED WHOLE, OR NOT AT ALL.
 *
 * Measured on the device: the receiver sent BeiDou GSV at a steady rate while
 * the parser's own count swung between 2 and 7 every second. Merging each
 * message straight into the live list meant a reader landing between "1 of 2"
 * and "2 of 2" saw half a sky -- which on screen is satellites appearing and
 * vanishing while the device sits still on a table. */
static void test_gsv_group_is_atomic(void)
{
    printf("a half-arrived GSV group does not change what readers see\n");
    gnss_parser_t *p = gnss_parser_create();

    static const char *FULL = "$BDGSV,1,1,03,05,40,150,42,12,25,210,36,20,10,300,30*XX\r\n";
    gnss_parser_feed(p, FULL, strlen(FULL));

    gnss_sat_t sats[GNSS_MAX_SATS];
    CHECK(gnss_parser_sats(p, sats, GNSS_MAX_SATS) == 3, "three to begin with");

    /* First half of a new two-message group. Nothing may change yet. */
    static const char *HALF = "$BDGSV,2,1,05,05,40,150,42,12,25,210,36,20,10,300,30,28,55,020,41*XX\r\n";
    gnss_parser_feed(p, HALF, strlen(HALF));
    CHECK(gnss_parser_sats(p, sats, GNSS_MAX_SATS) == 3, "a half-delivered group must not be visible");

    /* The rest arrives; now all five appear at once. */
    static const char *REST = "$BDGSV,2,2,05,41,30,110,33*XX\r\n";
    gnss_parser_feed(p, REST, strlen(REST));
    CHECK(
        gnss_parser_sats(p, sats, GNSS_MAX_SATS) == 5, "the complete group replaces the old one in one step");

    gnss_parser_destroy(p);
}

/* A SATELLITE HEARD A MOMENT AGO STAYS LISTED FOR A FEW SECONDS.
 *
 * Captured indoors from this board's receiver, one second apart:
 *   $BDGSV,1,1,02,01,,,37,40,,,36,0*72
 *   $BDGSV,1,1,00,0*74
 *   $BDGSV,1,1,01,40,,,36,0*74
 * It has no almanac -- elevation and azimuth come back empty -- so it lists
 * only what it is correlating this instant, and that changes every cycle.
 * Following it literally makes the list flash on and off on a device sitting
 * still, which reads as a fault. */
static void test_satellite_hold(void)
{
    printf("a satellite that drops out for a cycle stays listed\n");
    gnss_parser_t *p = gnss_parser_create();

    static const char *TWO = "$BDGSV,1,1,02,01,,,37,40,,,36,0*XX\r\n";
    static const char *NONE = "$BDGSV,1,1,00,0*XX\r\n";
    static const char *TICK = "$GPRMC,093000.000,V,,,,,,,210726,,,N*XX\r\n";   /* one cycle, no fix */

    gnss_parser_feed(p, TWO, strlen(TWO));
    gnss_sat_t sats[GNSS_MAX_SATS];
    CHECK(gnss_parser_sats(p, sats, GNSS_MAX_SATS) == 2, "two to begin with");

    /* The receiver stops mentioning them; they must not blink out. */
    gnss_parser_feed(p, TICK, strlen(TICK));
    gnss_parser_feed(p, NONE, strlen(NONE));
    CHECK(gnss_parser_sats(p, sats, GNSS_MAX_SATS) == 2, "a one-cycle gap does not empty the list");
    /* And the level shown is the one last actually measured, not invented. */
    CHECK(sats[0].cno == 37 || sats[1].cno == 37, "the held entry keeps its real C/N0");

    /* Long enough without a mention and they do go. */
    for (int i = 0; i < 8; i++) {
        gnss_parser_feed(p, TICK, strlen(TICK));
        gnss_parser_feed(p, NONE, strlen(NONE));
    }
    CHECK(gnss_parser_sats(p, sats, GNSS_MAX_SATS) == 0, "a satellite really gone leaves the list");

    gnss_parser_destroy(p);
}

int main(void)
{
    test_fix();
    test_epoch();
    test_satellites();
    test_multi_constellation();
    test_stale_constellation();
    test_interleaved_gsv();
    test_gnGsa_system_id();
    test_gsv_group_is_atomic();
    test_satellite_hold();
    test_robustness();
    if (fails == 0) {
        printf("\nAll GNSS parser tests passed.\n");
        return 0;
    }
    printf("\n%d check(s) failed.\n", fails);
    return 1;
}
