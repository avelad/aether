/*
 * apps/sky's satellites: the orbits' CSV, SGP4, where a satellite is seen and
 * when it passes.
 *
 * Expectations are other people's. SGP4: tcppver.out, the vectors published
 * with "Revisiting Spacetrack Report #3" (Vallado and others, AIAA
 * 2006-6753), for five of its satellites under 225 minutes a turn; their
 * elements are SGP4-VER.TLE's, written here in the columns CelesTrak uses.
 * The view from the ground: JPL Horizons' space station seen from the centre
 * of the Earth, against the same one seen from Greenwich.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "sky_orbit.h"
#include "sky_radio.h"

static int s_failures;

static void check(const char *what, long long got, long long want)
{
    if (got != want) {
        printf("FAIL %s: got %lld, want %lld\n", what, got, want);
        s_failures++;
    }
}

static void near_to(const char *what, double got, double want, double tolerance)
{
    if (!(fabs(got - want) <= tolerance)) {
        printf("FAIL %s: got %.6f, want %.6f\n", what, got, want);
        s_failures++;
    }
}

static const char HEAD[] = "OBJECT_NAME,OBJECT_ID,EPOCH,MEAN_MOTION,ECCENTRICITY,INCLINATION,RA_OF_ASC_NODE,"
                           "ARG_OF_PERICENTER,MEAN_ANOMALY,EPHEMERIS_TYPE,CLASSIFICATION_TYPE,NORAD_CAT_ID,"
                           "ELEMENT_SET_NO,REV_AT_EPOCH,BSTAR,MEAN_MOTION_DOT,MEAN_MOTION_DDOT\r\n";

static const char *const SAT[] = {
    "VANGUARD 1,1958-002B,2000-06-27T18:50:19.733568,10.82419157,.1859667,34.2682,348.7242,331.7664,19.3264,0,U,5,"
    "475,41366,.28098E-4,.23E-6,0\r\n",
    "DELTA 1 DEB,1962-025E,2006-06-25T19:46:43.980096,15.56387291,.0030035,58.0579,54.0425,139.1568,221.1854,0,U,"
    "6251,398,677,.12808E-3,.8885E-4,0\r\n",
    "CBERS 2,2003-049A,2006-06-26T18:52:04.079712,14.35478080,.0000884,98.4283,247.6961,88.1964,271.9322,0,U,28057,"
    "183,14055,.3594E-4,.6E-6,0\r\n",
    "SL-12 DEB,2006-022G,2006-06-26T06:53:44.456640,15.73823839,.0202579,51.5595,213.7903,95.2503,267.9010,0,U,"
    "29238,10,106,.13334E-2,.766286E-2,.10823E-3\r\n",
    "TEST,1980-000A,1980-10-01T23:41:24.113760,16.05824518,.0086731,72.8435,115.9689,52.6988,110.5714,0,U,88888,8,"
    "105,.66816E-4,.73094E-3,.13844E-3\r\n",
};

static bool sat(int i, sky_sat_t *s)
{
    int8_t col[SKY_CSV_COLS];
    return sky_csv_header(HEAD, col) && sky_csv_line(SAT[i], col, s);
}

static void test_sgp4(void)
{
    static const struct {
        int sat;
        double min, x, y, z;
    } V[] = {
        {0, 0, 7022.46529266, -1400.08296755, 0.03995155},
        {0, 360, -7154.03120202, -3783.17682504, -3536.19412294},
        {0, 1440, -938.55923943, -6268.18748831, -4294.02924751},
        {0, 4320, -9060.47373569, 4658.70952502, 813.68673153},
        {1, 0, 3988.31022699, 5498.96657235, 0.90055879},
        {1, 120, -3935.69800083, 409.10980837, 5471.33577327},
        {1, 1440, -2777.14682335, -5663.16031708, -2462.54889123},
        {1, 2880, 1159.27802897, 5056.60175495, 4353.49418579},
        {2, 0, -2715.28237486, -6619.26436889, -0.01341443},
        {2, 480, 411.09332812, -1728.99769152, -6935.45548810},
        {2, 2880, 1788.42334580, 1990.50530957, -6640.59337725},
        {3, 0, -5566.59512819, -3789.75991159, 67.60382245},
        {3, 720, -5776.81371622, -118.64155319, -3641.22052418},
        {3, 1440, -2629.55011449, 3400.98040158, -5344.38217129},
        {4, 0, 2328.96975262, -5995.22051338, 1719.97297192},
        {4, 600, -3110.97648029, 3121.73026235, 4878.15217035},
        {4, 1200, 328.54999674, 3557.09490552, -5626.21427211},
    };
    for (unsigned i = 0; i < sizeof V / sizeof V[0]; i++) {
        sky_sat_t s;
        sky_eci_t e;
        char what[48];
        check("a satellite", sat(V[i].sat, &s), true);
        check("is followed", sky_sat_at(&s, s.epoch + V[i].min * 60, &e), true);
        snprintf(what, sizeof what, "%s at %.0f min", s.name, V[i].min);
        near_to(what, e.x, V[i].x, 0.03);
        near_to(what, e.y, V[i].y, 0.03);
        near_to(what, e.z, V[i].z, 0.03);
    }
}

static void test_csv(void)
{
    int8_t col[SKY_CSV_COLS];
    sky_sat_t s;
    check("the header", sky_csv_header(HEAD, col), true);
    check("the name's column", col[0], 0);
    check("not a header", sky_csv_header("Invalid query: \"GROUP=visual\"\n", col), false);
    check("nothing", sky_csv_header("", col), false);
    sky_csv_header("NORAD_CAT_ID,BSTAR,EPOCH,OBJECT_NAME,MEAN_MOTION,ECCENTRICITY,INCLINATION,RA_OF_ASC_NODE,"
                   "ARG_OF_PERICENTER,MEAN_ANOMALY", col);
    check("other order", sky_csv_line("25544,-.1E-4,2026-01-01T00:00:00,ISS,15.5,.0006,51.6,1,2,3", col, &s), true);
    check("its number", s.norad, 25544);
    near_to("a negative one", s.bstar, -1e-5, 1e-12);
    near_to("the epoch", s.epoch, 1767225600, 0.001);
    static const char *const BAD[] = {
        "25544,0,2026-01-01T00:00:00,ISS,15.5,.0006,51.6,1,2",            /* a column short */
        "25544,0,2026-01-01T00:00:00,ISS,15.5,.0006,51.6,1,2,",           /* and empty */
        "25544,0,2026-01-01,ISS,15.5,.0006,51.6,1,2,3",                   /* no time */
        "25544,0,2026-13-01T00:00:00,ISS,15.5,.0006,51.6,1,2,3",          /* month 13 */
        "25544,0,2026-01-01T00:00:00,ISS,1.0027,.0006,51.6,1,2,3",        /* geostationary */
        "25544,0,2026-01-01T00:00:00,ISS,15.5,1.2,51.6,1,2,3",            /* not an ellipse */
        "25544,0,2026-01-01T00:00:00,ISS,17.5,.3,51.6,1,2,3",             /* through the ground */
        "25544,0,2026-01-01T00:00:00,ISS,fast,.0006,51.6,1,2,3", "x", "", ",,,,,,,,,,,,",
    };
    for (unsigned i = 0; i < sizeof BAD / sizeof BAD[0]; i++) {
        if (sky_csv_line(BAD[i], col, &s)) {
            printf("FAIL taken: %s\n", BAD[i]);
            s_failures++;
        }
    }
    int n = 0;
    for (const char *p = sky_csv_next("a\nb\r\nc\n"); p; p = sky_csv_next(p)) {
        n++;
    }
    check("lines", n, 2);
    check("a long name is cut", sky_csv_line("1,0,2026-01-01T00:00:00,ABCDEFGHIJKLMNOPQRSTUVWXYZABC,15.5,.0006,51.6,1,2,3",
        col, &s) && strlen(s.name) == sizeof s.name - 1, true);
}

/* 24 December 2026, UT; apparent places and distances in astronomical units,
 * without refraction. An apparent place is shifted by up to 20.5 seconds of
 * arc as the Earth goes round the sun, which from its centre is 0.7 km at the
 * station: that is the tolerance. */
static void test_look(void)
{
    static const struct {
        int h, m;
        double ra, dec, au;    /* from the centre of the Earth */
        double az, alt, far;   /* from Greenwich, 51.4769 N */
    } V[] = {
        {2, 24, 118.353069022, 37.993323458, 0.00004539592230, 212.576981314, 5.970496644, 0.00001192663558},
        {2, 28, 136.117669366, 46.303211917, 0.00004537877262, 137.017248022, 25.936743611, 0.00000576923034},
        {4, 3, 147.398510163, 49.410485440, 0.00004537120242, 246.290814871, 38.379906208, 0.00000433853770},
        {4, 4, 153.219434744, 50.425970943, 0.00004536809575, 199.465760475, 75.389426298, 0.00000290840424},
        {5, 41, 178.555920527, 51.258357405, 0.00004535890719, 97.055889969, 84.570639307, 0.00000282532302},
        {7, 18, 201.950557870, 46.683485446, 0.00004535596677, 183.292235177, 35.949366214, 0.00000451685942},
        {8, 54, 216.265226894, 40.465606550, 0.00004535784348, 216.856272596, 9.209694406, 0.00001025897783},
        {12, 0, 216.917938077, 39.754758975, 0.00004535830547, 275.906236980, -14.897691239, 0.00003011375622},
    };
    const sky_place_t greenwich = {51.4769f, 0};
    const double rad = 0.017453292519943295;
    const double au = 149597870.7;
    for (unsigned i = 0; i < sizeof V / sizeof V[0]; i++) {
        const double c = cos(V[i].dec * rad) * V[i].au * au;
        const sky_eci_t e = {.x = (float)(c * cos(V[i].ra * rad)), .y = (float)(c * sin(V[i].ra * rad)),
            .z = (float)(sin(V[i].dec * rad) * V[i].au * au)};
        const sky_look_t l = sky_look(&e, sky_utc(2026, 12, 24, V[i].h) + V[i].m * 60, &greenwich);
        const double km = V[i].far * au;
        near_to("altitude", l.alt, V[i].alt, 0.7 / km / rad);
        near_to("direction", (l.az - V[i].az) * cos(V[i].alt * rad), 0, 0.7 / km / rad);
        near_to("distance", l.km, km, 0.7);
    }
}

/* Every pass, found again looking every second of three days. */
static void test_passes(void)
{
    static const sky_place_t PLACE[] = {{51.4769f, 0}, {-33.9f, 151.2f}, {69.6f, 18.9f}, {0, -78.5f}};
    static const sky_target_t SUN = {SKY_SUN, 0, 0};
    int seen = 0;
    for (int k = 0; k < 5; k++) {
        sky_sat_t s;
        sat(k, &s);
        const sky_place_t *at = &PLACE[k & 3];
        const double end = s.epoch + 3 * SKY_DAY;
        double t = s.epoch;
        double from = 0;
        float top = -90;
        int lit = 0;
        int n = 0;
        for (double q = s.epoch; q < end; q++) {
            sky_eci_t e;
            sky_sat_at(&s, q, &e);
            const float alt = sky_look(&e, q, at).alt;
            if (alt > 0) {
                from = from > 0 ? from : q;
                top = alt > top ? alt : top;
                lit += alt > SKY_SEEN_MIN && sky_sat_lit(&e, q) && sky_hz(&SUN, q, at).alt < SKY_SEEN_SUN;
                continue;
            }
            if (from > 0 && top >= 5) {
                sky_pass_t p;
                sky_pass_step_t r;
                while ((r = sky_pass_next(&s, at, &t, end, 5, 7, &p)) == SKY_PASS_MORE) {}
                check("one more pass", r, SKY_PASS_FOUND);
                if (from > s.epoch) {
                    near_to("it rises", p.rise, from, 1.5);
                }
                near_to("it sets", p.set, q, 1.5);
                near_to("its height", p.alt, top, 0.1);
                n++;
                if (lit == 0 || lit > 20) { /* it looks every ten or twenty seconds */
                    check("seen or not", p.seen, lit > 0);
                }
                if (p.seen) {
                    near_to("for how long", p.to - p.from, lit, 41);
                    seen++;
                    sky_sat_at(&s, p.best, &e);
                    check("in the light", sky_sat_lit(&e, p.best), true);
                    check("in the dark", sky_hz(&SUN, p.from, at).alt < -5.9f && sky_hz(&SUN, p.to, at).alt < -5.9f, true);
                    check("high enough", p.from_alt >= SKY_SEEN_MIN && p.to_alt >= SKY_SEEN_MIN && p.best_alt >= p.from_alt - 0.2f &&
                        p.best_alt >= p.to_alt - 0.2f && p.best_alt <= p.alt + 0.1f, true);
                    check("inside the pass", p.from >= p.rise && p.to <= p.set && p.best >= p.from && p.best <= p.to, true);
                }
            }
            from = 0;
            top = -90;
            lit = 0;
        }
        check("some", n > 5, true);
    }
    check("some seen", seen > 2, true);
}

/* Horizons' own rates, by way of where it puts the station: the Doppler of a
 * pass changes sign at its nearest. */
static void test_away(void)
{
    sky_sat_t s;
    sat(1, &s);
    const sky_place_t at = {51.4769f, 0};
    double t = s.epoch;
    sky_pass_t p;
    while (sky_pass_next(&s, &at, &t, s.epoch + SKY_DAY, 40, 1000, &p) == SKY_PASS_MORE) {}
    check("it comes", sky_sat_away(&s, p.rise, &at) < -4000, true);
    check("it goes", sky_sat_away(&s, p.set, &at) > 4000, true);
    near_to("neither", sky_sat_away(&s, p.top, &at), 0, 120);
}

static void test_radio(void)
{
    int iss = 0;
    for (int i = 0; i < SKY_RADIOS; i++) {
        const sky_radio_t *r = &SKY_RADIO[i];
        check("the satellites do not repeat", sky_radio_of(r->norad) == r, true);
        check("it has something", r->line[0].down > 0, true);
        for (int k = 0; k < SKY_RADIO_LINES && r->line[k].down; k++) {
            const sky_line_t *l = &r->line[k];
            check("a band in order", !l->down_to || (l->down_to > l->down && (!l->up || l->up_to > l->up)), true);
            check("in kHz", l->down > 29000 && l->down < 8000000, true);
        }
        iss += r->norad == 25544;
    }
    check("the station is there", iss, 1);
    check("and others are not", sky_radio_of(5) == NULL, true);
}

int main(void)
{
    test_csv();
    test_sgp4();
    test_look();
    test_passes();
    test_away();
    test_radio();
    if (s_failures) {
        printf("%d failures\n", s_failures);
        return 1;
    }
    printf("sky orbits: all passed\n");
    return 0;
}
