/* Host test for the NMEA parser: no hardware, no ESP-IDF. Build+run with
 * test/host/run.sh — the only part of Aether verifiable off-device. */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "svc_gnss.h"

static int fails;
#define CHECK(cond, msg) do { \
    if (!(cond)) { printf("  FAIL: %s\n", msg); fails++; } \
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
        if (sats[i].cons == GNSS_CONS_GPS) gps++;
        if (sats[i].cons == GNSS_CONS_GLONASS) glo++;
        if (sats[i].used) used++;
        if (sats[i].cno == 0) zero_cno++;
        if (sats[i].prn == 28) s28 = &sats[i];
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

    st.year = 1970; st.month = 1; st.day = 1;
    CHECK(gnss_utc_to_epoch(&st) == 0, "the epoch itself is 0");

    st.year = 2000; st.month = 1; st.day = 1;
    CHECK(gnss_utc_to_epoch(&st) == 946684800, "Y2K midnight UTC");

    /* 2024 is a leap year: 29 Feb must exist and land correctly. */
    st.year = 2024; st.month = 2; st.day = 29;
    st.hour = 12; st.minute = 34; st.second = 56;
    CHECK(gnss_utc_to_epoch(&st) == 1709210096, "leap day with time-of-day");

    st.year = 2026; st.month = 7; st.day = 21;
    st.hour = 9; st.minute = 30; st.second = 0;
    CHECK(gnss_utc_to_epoch(&st) == 1784626200, "a date from the capture");

    gnss_state_t bad = {0};
    CHECK(gnss_utc_to_epoch(&bad) == 0, "an unset date yields 0");
    bad.year = 2026; bad.month = 13; bad.day = 1;
    CHECK(gnss_utc_to_epoch(&bad) == 0, "an impossible month is rejected");
    gnss_parser_destroy(NULL);
}

int main(void)
{
    test_fix();
    test_epoch();
    test_satellites();
    test_robustness();
    if (fails == 0) { printf("\nAll GNSS parser tests passed.\n"); return 0; }
    printf("\n%d check(s) failed.\n", fails);
    return 1;
}
