/*
 * apps/sky's astronomy: where things are and when they happen.
 *
 * Expectations are other people's. Rise, set, transit, twilight, phases,
 * seasons and local eclipses: the U.S. Naval Observatory's data services
 * (aa.usno.navy.mil/data/api), given to the minute. Positions, distances and
 * magnitudes seen from Madrid: JPL Horizons. Lunar eclipses: NASA's five
 * millennium catalogue (eclipse.gsfc.nasa.gov, LE2001-2100), whose times are
 * dynamical and are brought to UT here. The sun and the moon at one instant:
 * the worked examples of Meeus's book.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sky_astro.h"
#include "sky_local.h"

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

static double at(int y, int m, int d, double h, double mi)
{
    return sky_utc(y, m, d, 0) + h * 3600 + mi * 60;
}

static const sky_place_t MADRID = {40.4168f, -3.7038f};

/* ---- one instant */

static void test_instants(void)
{
    sky_pos_t p;
    /* Meeus 25.b: 1992 October 13, 0 h TD; 47.a: 1992 April 12, 0 h TD. */
    sky_pos(SKY_SUN, at(1992, 10, 13, 0, 0) - 59, &p);
    near_to("sun longitude", p.lon, 199.906061, 0.0005);
    near_to("sun ra", p.ra, 198.378178, 0.0005);
    near_to("sun dec", p.dec, -7.783871, 0.0005);
    sky_pos(SKY_MOON, at(1992, 4, 12, 0, 0) - 59, &p);
    near_to("moon longitude", p.lon, 133.167265, 0.0005);
    near_to("moon latitude", p.lat, -3.229126, 0.0002);
    near_to("moon distance", p.km, 368409.7, 2);
}

static void test_horizons(void)
{
    static const struct {
        sky_body_t b;
        int when;
        float az, alt, mag, au; /* mag 99: not compared */
    } V[] = {
        {SKY_SUN, 0, 103.904332f, -20.356098f, 99, 0.983546f},
        {SKY_SUN, 1, 349.258076f, -53.578323f, 99, 0.993404f},
        {SKY_SUN, 2, 165.626574f, 72.180511f, 99, 1.016608f},
        {SKY_MOON, 0, 274.028078f, 34.134929f, 99, 0},
        {SKY_MOON, 1, 307.695126f, -27.020620f, 99, 0},
        {SKY_MOON, 2, 178.863910f, 74.136903f, 99, 0},
        {SKY_MERCURY, 0, 107.632996f, -17.683529f, -1.001f, 1.440997f},
        {SKY_MERCURY, 1, 348.061849f, -55.058935f, 99, 1.360111f},
        {SKY_MERCURY, 2, 187.342465f, 73.483043f, 99, 1.295631f},
        {SKY_VENUS, 0, 128.935908f, 19.274599f, -4.639f, 0.602101f},
        {SKY_VENUS, 1, 313.144108f, -18.971216f, -4.717f, 0.525786f},
        {SKY_VENUS, 2, 117.339950f, 51.649929f, -4.630f, 0.356322f},
        {SKY_MARS, 0, 207.925082f, 57.914454f, 0.008f, 0.968660f},
        {SKY_MARS, 1, 117.795401f, 5.866218f, -0.191f, 0.906002f},
        {SKY_MARS, 2, 75.921203f, -49.920064f, -1.456f, 0.554038f},
        {SKY_JUPITER, 0, 228.900437f, 54.144570f, -2.364f, 4.687848f},
        {SKY_JUPITER, 1, 310.061305f, -23.882671f, -2.110f, 5.671713f},
        {SKY_JUPITER, 2, 245.067615f, 54.844966f, -2.053f, 5.799230f},
        {SKY_SATURN, 0, 341.993007f, -47.195124f, 0.710f, 9.277514f},
        {SKY_SATURN, 1, 29.054736f, -60.647592f, 0.897f, 10.751526f},
        {SKY_SATURN, 2, 107.805842f, 43.427233f, 0.542f, 9.948564f},
    };
    const double when[] = {at(2026, 12, 25, 5, 45), at(1905, 3, 10, 0, 0), at(2095, 7, 1, 12, 0)};
    for (unsigned i = 0; i < sizeof V / sizeof V[0]; i++) {
        char what[64];
        const sky_target_t t = {V[i].b, 0, 0};
        const sky_hz_t h = sky_hz(&t, when[V[i].when], &MADRID);
        sky_pos_t p;
        sky_pos(V[i].b, when[V[i].when], &p);
        snprintf(what, sizeof what, "body %d at %d: altitude", V[i].b, V[i].when);
        near_to(what, h.alt, V[i].alt, 0.2);
        snprintf(what, sizeof what, "body %d at %d: azimuth", V[i].b, V[i].when);
        near_to(what, (h.az - V[i].az) * cosf(h.alt / 57.2958f), 0, 0.2);
        if (V[i].au > 0) {
            snprintf(what, sizeof what, "body %d at %d: distance", V[i].b, V[i].when);
            near_to(what, p.km / 149597870.7 / V[i].au, 1, 0.004);
        }
        if (V[i].mag < 99) {
            snprintf(what, sizeof what, "body %d at %d: magnitude", V[i].b, V[i].when);
            near_to(what, p.mag, V[i].mag, 0.35);
        }
    }
}

/* ---- a day: rise, transit, set, and civil twilight for the sun */

static void test_days(void)
{
    static const struct {
        int y, m, d, tz;
        sky_place_t at;
        const char *sun[5]; /* dawn, rise, transit, set, dusk */
        const char *moon[3]; /* rise, transit, set */
    } V[] = {
        {2026, 12, 24, 1, {40.4168f, -3.7038f}, {"08:05", "08:36", "13:14", "17:53", "18:24"}, {"18:19", "01:11", "09:14"}},
        {2027, 6, 21, 2, {40.4168f, -3.7038f}, {"06:11", "06:45", "14:17", "21:48", "22:22"}, {"23:48", "03:55", "08:40"}},
        {2027, 3, 10, 11, {-33.8688f, 151.2093f}, {"06:25", "06:50", "13:06", "19:21", "19:46"}, {"08:21", "14:14", "20:00"}},
        {2027, 10, 5, -4, {40.7128f, -74.0060f}, {"06:29", "06:56", "12:44", "18:32", "18:59"}, {"13:10", "17:35", "22:00"}},
        {2050, 5, 1, 1, {51.5074f, -0.1278f}, {"04:54", "05:32", "12:58", "20:24", "21:03"}, {"14:47", "21:13", "03:07"}},
        {1950, 9, 15, 0, {40.4168f, -3.7038f}, {"05:27", "05:55", "12:10", "18:25", "18:52"}, {"09:48", "15:00", "20:02"}},
    };
    static const char *const NAMES[] = {"dawn", "rise", "transit", "set", "dusk", "moonrise", "moon transit", "moonset"};
    for (unsigned i = 0; i < sizeof V / sizeof V[0]; i++) {
        const double a = at(V[i].y, V[i].m, V[i].d, -V[i].tz, 0);
        const double b = a + SKY_DAY;
        const sky_target_t sun = {SKY_SUN, 0, 0};
        const sky_target_t moon = {SKY_MOON, 0, 0};
        double got[8] = {0};
        sky_cross_t x[4];
        int n = sky_alt_crossings(&sun, -6, a, b, &V[i].at, x, 4);
        for (int k = 0; k < n; k++) {
            got[x[k].up ? 0 : 4] = x[k].t;
        }
        n = sky_alt_crossings(&sun, SKY_RISE_SUN, a, b, &V[i].at, x, 4);
        for (int k = 0; k < n; k++) {
            got[x[k].up ? 1 : 3] = x[k].t;
        }
        got[2] = sky_highest(&sun, got[1], got[3], &V[i].at);
        n = sky_alt_crossings(&moon, SKY_RISE_MOON, a, b, &V[i].at, x, 4);
        for (int k = 0; k < n; k++) {
            got[x[k].up ? 5 : 7] = x[k].t;
        }
        const double guess = a + atoi(V[i].moon[1]) * 3600.0 + 1800;
        got[6] = sky_highest(&moon, guess - 7200, guess + 7200, &V[i].at);
        for (int k = 0; k < 8; k++) {
            const char *want = k < 5 ? V[i].sun[k] : V[i].moon[k - 5];
            char what[64];
            snprintf(what, sizeof what, "%d-%02d-%02d %s, minutes", V[i].y, V[i].m, V[i].d, NAMES[k]);
            const double m = atoi(want) * 60 + atoi(want + 3);
            if (k == 6) {
                /* The USNO's transit is the meridian; the app shows when the
                 * moon is highest, minutes away because it moves north or
                 * south meanwhile. */
                const sky_hz_t h = sky_hz(&moon, a + m * 60, &V[i].at);
                near_to(what, h.az > 90 && h.az < 270 ? h.az - 180 : sin(h.az / 57.29578) * 57.29578, 0, 0.6);
                near_to(what, (got[k] - a) / 60, m, 6);
            } else {
                near_to(what, (got[k] - a) / 60, m, 1.1);
            }
        }
    }
}

/* ---- phases and seasons */

static void test_phases(void)
{
    static const struct {
        int k, y, m, d, h, mi;
    } V[] = {
        {2, 1950, 1, 4, 7, 48}, {0, 1950, 1, 18, 7, 59}, {3, 1950, 7, 7, 2, 53}, {1, 1950, 7, 22, 10, 50},
        {2, 1950, 12, 24, 10, 23}, {2, 2026, 12, 24, 1, 28}, {0, 2027, 1, 7, 20, 24}, {1, 2027, 1, 15, 20, 34},
        {2, 2027, 1, 22, 12, 17}, {3, 2027, 1, 29, 10, 55}, {2, 2027, 7, 18, 15, 45}, {0, 2027, 12, 27, 20, 12},
        {2, 2099, 1, 7, 1, 52}, {1, 2099, 7, 24, 17, 11}, {0, 2099, 12, 11, 23, 10},
    };
    for (unsigned i = 0; i < sizeof V / sizeof V[0]; i++) {
        const double want = at(V[i].y, V[i].m, V[i].d, V[i].h, V[i].mi);
        char what[64];
        snprintf(what, sizeof what, "phase %d of %d-%02d, minutes", V[i].k, V[i].y, V[i].m);
        near_to(what, (sky_next_phase(want - 9 * SKY_DAY, V[i].k) - want) / 60, 0, 1.0);
        near_to(what, (sky_next_phase(want + 600, V[i].k) - want) / SKY_DAY, 29.5, 0.5);
    }
    static const struct {
        int y, k, m, d, h, mi;
    } S[] = {
        {2027, 0, 3, 20, 20, 25}, {2027, 1, 6, 21, 14, 11}, {2027, 2, 9, 23, 6, 2}, {2027, 3, 12, 22, 2, 42},
        {1950, 0, 3, 21, 4, 35}, {1950, 3, 12, 22, 10, 13}, {2099, 1, 6, 20, 23, 43}, {2099, 2, 9, 22, 16, 12},
    };
    for (unsigned i = 0; i < sizeof S / sizeof S[0]; i++) {
        char what[64];
        snprintf(what, sizeof what, "season %d of %d, minutes", S[i].k, S[i].y);
        near_to(what, (sky_season(S[i].y, S[i].k) - at(S[i].y, S[i].m, S[i].d, S[i].h, S[i].mi)) / 60, 0, 1.5);
    }
}

/* ---- eclipses */

static void test_sun_eclipses(void)
{
    static const struct {
        const char *name;
        sky_place_t at;
        int y, m, d;
        double begin, max, end, total; /* UT hours; seconds */
        float alt, az, cover;
        sky_ecl_kind_t kind;
    } V[] = {
        {"A Coruña 2026", {43.3623f, -8.4115f}, 2026, 8, 12, 17 + 30.905 / 60, 18 + 28.255 / 60, 19 + 21.943 / 60, 77.9,
            12.0f, 279.1f, 1.0f, SKY_ECL_TOTAL},
        {"Dallas 2024", {32.7767f, -96.7970f}, 2024, 4, 8, 17 + 23.243 / 60, 18 + 42.548 / 60, 20 + 2.593 / 60, 232.6,
            64.6f, 188.0f, 1.0f, SKY_ECL_TOTAL},
        {"Albuquerque 2023", {35.0844f, -106.6504f}, 2023, 10, 14, 15 + 13.225 / 60, 16 + 36.903 / 60, 18 + 9.390 / 60, 287.0,
            36.1f, 136.8f, 0.897f, SKY_ECL_ANNULAR},
    };
    for (unsigned i = 0; i < sizeof V / sizeof V[0]; i++) {
        const double day = sky_utc(V[i].y, V[i].m, V[i].d, 0);
        sky_sun_local_t e;
        printf("  %s\n", V[i].name);
        check("eclipse", sky_sun_eclipse(sky_next_phase(day - 3 * SKY_DAY, 0), &V[i].at, &e), true);
        check("kind", e.kind, V[i].kind);
        near_to("begins, s", e.begin - day - V[i].begin * 3600, 0, 20);
        near_to("maximum, s", e.max - day - V[i].max * 3600, 0, 20);
        near_to("ends, s", e.end - day - V[i].end * 3600, 0, 20);
        near_to("total or annular for, s", e.tot_end - e.tot_begin, V[i].total, 12);
        near_to("covered", e.cover, V[i].cover, 0.005);
        sky_sun_ecl_t x;
        sky_sun_eclipse_at(e.max, &V[i].at, &x);
        near_to("altitude", x.sun.alt, V[i].alt, 0.15);
        near_to("azimuth", x.sun.az, V[i].az, 0.15);
    }
    /* All the new moons with an eclipse from 2025 to 2030, NASA's catalogue. */
    static const int DATES[][3] = {{2025, 3, 29}, {2025, 9, 21}, {2026, 2, 17}, {2026, 8, 12}, {2027, 2, 6}, {2027, 8, 2},
        {2028, 1, 26}, {2028, 7, 22}, {2029, 1, 14}, {2029, 6, 12}, {2029, 7, 11}, {2029, 12, 5}, {2030, 6, 1}, {2030, 11, 25}};
    int n = 0;
    for (double t = sky_utc(2025, 1, 1, 0); (t = sky_next_phase(t, 0)) < sky_utc(2031, 1, 1, 0);) {
        sky_sun_local_t e;
        if (sky_sun_eclipse(t, &MADRID, &e)) {
            int y;
            int m;
            int d;
            sky_ymd(t, &y, &m, &d);
            if (n < 14) {
                check("solar eclipse date", y * 10000 + m * 100 + d, DATES[n][0] * 10000 + DATES[n][1] * 100 + DATES[n][2]);
            }
            n++;
        }
    }
    check("solar eclipses, 2025 to 2030", n, 14);
}

static void test_moon_eclipses(void)
{
    /* The dynamical time of the maximum with the catalogue's delta T (in 2097,
     * the USNO's, which the app follows: the catalogue expects 197 s), the
     * magnitudes and how many minutes each part lasts. */
    static const struct {
        int y, m, d;
        double td;
        int dt;
        float pen, umb, tpen, tpar, ttot;
    } V[] = {
        {2025, 3, 14, 6 + 59.933 / 60, 75, 2.2595f, 1.1784f, 362.6f, 218.3f, 65.4f},
        {2025, 9, 7, 18 + 12.967 / 60, 75, 2.3440f, 1.3619f, 326.7f, 209.4f, 82.1f},
        {2026, 3, 3, 11 + 34.867 / 60, 75, 2.1838f, 1.1507f, 338.6f, 207.2f, 58.3f},
        {2026, 8, 28, 4 + 14.067 / 60, 75, 1.9645f, 0.9299f, 337.8f, 198.1f, 0},
        {2027, 2, 20, 23 + 14.1 / 60, 76, 0.9266f, -0.0569f, 241.0f, 0, 0},
        {2027, 8, 17, 7 + 14.983 / 60, 76, 0.5456f, -0.5254f, 218.6f, 0, 0},
        {2028, 1, 12, 4 + 14.217 / 60, 76, 1.0468f, 0.0662f, 250.7f, 56.0f, 0},
        {2028, 7, 6, 18 + 20.95 / 60, 77, 1.4266f, 0.3892f, 310.6f, 141.5f, 0},
        {2028, 12, 31, 16 + 53.25 / 60, 77, 2.2742f, 1.2463f, 336.2f, 208.8f, 71.3f},
        {2097, 10, 21, 1 + 30.917 / 60, 99, 2.0152f, 1.0097f, 323.1f, 195.2f, 15.2f},
    };
    for (unsigned i = 0; i < sizeof V / sizeof V[0]; i++) {
        const double day = sky_utc(V[i].y, V[i].m, V[i].d, 0);
        sky_moon_ecl_t e;
        printf("  %d-%02d-%02d\n", V[i].y, V[i].m, V[i].d);
        check("eclipse", sky_moon_eclipse(sky_next_phase(day - 3 * SKY_DAY, 2), &MADRID, &e), true);
        near_to("maximum, s", e.max - day - V[i].td * 3600 + V[i].dt, 0, 20);
        near_to("penumbral magnitude", e.penumbral, V[i].pen, 0.02);
        near_to("umbral magnitude", e.umbral, V[i].umb, 0.02);
        near_to("penumbral, min", (e.pen[1] - e.pen[0]) / 60, V[i].tpen, 3);
        near_to("partial, min", (e.par[1] - e.par[0]) / 60, V[i].tpar, 4);
        near_to("total, min", (e.tot[1] - e.tot[0]) / 60, V[i].ttot, 4);
    }
    /* Before 1970 times are negative, and are times all the same. */
    const sky_target_t moon = {SKY_MOON, 0, 0};
    int partial = 0;
    for (double t = sky_utc(1950, 1, 1, 0); t < sky_utc(1969, 12, 1, 0); t += 20 * SKY_DAY) {
        sky_moon_ecl_t e;
        t = sky_next_phase(t, 2);
        if (!sky_moon_eclipse(t, &MADRID, &e) || e.umbral <= 0.05f) {
            continue;
        }
        partial++;
        const bool first = sky_hz(&moon, e.par[0], &MADRID).alt > SKY_RISE_MOON;
        const bool last = sky_hz(&moon, e.par[1], &MADRID).alt > SKY_RISE_MOON;
        check("whole before 1970: its ends are up", e.whole, first && last);
        check("some of it before 1970", e.any || !(first || last), true);
    }
    check("partial and total ones, 1950 to 1969", partial > 15, true);
}

/* ---- the year's list, the dates, and places where the sun does not set */

static void test_year(void)
{
    sky_event_t e[SKY_EVENTS_MAX];
    const int n = sky_events(sky_utc(2027, 1, 1, 0), sky_utc(2028, 1, 1, 0), &MADRID, e, SKY_EVENTS_MAX);
    int by[5] = {0};
    for (int i = 0; i < n; i++) {
        by[e[i].kind]++;
        if (i && e[i].t < e[i - 1].t) {
            check("in order", i, -1);
        }
    }
    check("phases of 2027 (USNO)", by[SKY_EV_PHASE], 49);
    check("seasons", by[SKY_EV_SEASON], 4);
    check("showers", by[SKY_EV_SHOWER], SKY_SHOWERS);
    check("solar eclipses", by[SKY_EV_SUN_ECLIPSE], 2);
    /* The catalogue has a third, 18 July, of 0.0014 of the moon's diameter. */
    check("lunar eclipses", by[SKY_EV_MOON_ECLIPSE] == 2 || by[SKY_EV_MOON_ECLIPSE] == 3, true);

    int y;
    int m;
    int d;
    sky_ymd(sky_utc(1900, 2, 28, 23) + 3600, &y, &m, &d);
    check("1900 was not a leap year", y * 10000 + m * 100 + d, 19000301);
    sky_ymd(sky_utc(2000, 2, 28, 24), &y, &m, &d);
    check("2000 was", y * 10000 + m * 100 + d, 20000229);
    check("24 December 2026 is a Thursday", sky_weekday(sky_utc(2026, 12, 24, 12)), 3);
    check("1 January 1900 was a Monday", sky_weekday(sky_utc(1900, 1, 1, 0)), 0);

    const sky_target_t sun = {SKY_SUN, 0, 0};
    const sky_place_t tromso = {69.6492f, 18.9553f};
    sky_cross_t x[4];
    check("no sunrise in Tromso in December", sky_alt_crossings(&sun, SKY_RISE_SUN, sky_utc(2026, 12, 24, 0),
        sky_utc(2026, 12, 25, 0), &tromso, x, 4), 0);
    check("nor sunset in June", sky_alt_crossings(&sun, SKY_RISE_SUN, sky_utc(2027, 6, 21, 0),
        sky_utc(2027, 6, 22, 0), &tromso, x, 4), 0);
    near_to("refraction on the horizon", sky_seen(0), 0.48, 0.03);
}

/* The stamps are what os_time.c writes: three orders of numbers or the month
 * in letters, with 24 or 12 hours. */
static void test_zone(void)
{
    const double t = at(2026, 12, 24, 12, 34);
    check("Madrid", sky_zone_minutes("24/12/2026 13:34", t + 20), 60);
    check("UTC", sky_zone_minutes("2026-12-24 12:34", t), 0);
    check("New York", sky_zone_minutes("12/24/2026 7:34 AM", t), -300);
    check("noon in 12 hours", sky_zone_minutes("12/24/2026 12:34 PM", t), 0);
    check("midnight in 12 hours", sky_zone_minutes("12/24/2026 12:34 AM", t), -720);
    check("Kathmandu", sky_zone_minutes("24 dic 2026 18:19", t), 345);
    check("Honolulu", sky_zone_minutes("24 dic 2026 02:34", t), -600);
    check("Kiritimati", sky_zone_minutes("25 dic 2026 02:34", t), 840);
    check("Auckland, 13 h", sky_zone_minutes("12/25/2026 1:34 AM", t), 780);
    check("Pago Pago", sky_zone_minutes("24/12/2026 01:34", t), -660);
    check("before 1970", sky_zone_minutes("01/01/1950 01:00", sky_utc(1950, 1, 1, 0)), 60);
    check("the clock", strcmp(sky_stamp_clock("24 dic 2026 1:34 PM"), "1:34 PM"), 0);
}

int main(void)
{
    test_zone();
    test_instants();
    test_horizons();
    test_days();
    test_phases();
    test_sun_eclipses();
    test_moon_eclipses();
    test_year();
    if (s_failures) {
        printf("%d failures\n", s_failures);
        return 1;
    }
    printf("sky: all passed\n");
    return 0;
}
