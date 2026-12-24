/*
 * The sun follows the first terms of VSOP87 and the moon ELP-2000/82, both as
 * Meeus gives them ("Astronomical Algorithms", 2nd ed., appendix III and
 * chapter 47): a few seconds of arc. The planets follow JPL's approximate
 * elements (Standish), good to about ten minutes of arc, and the Astronomical
 * Almanac's magnitudes.
 *
 * The board has no double-precision unit, so doubles only carry the time and
 * bring the angles that grow with it under a turn; the series are in float.
 */
#include "sky_astro.h"

#include <math.h>
#include <string.h>

#define DEG 57.29577951308232f
#define RAD 0.017453292519943f
#define EARTH_KM 6378.14f
#define SUN_KM   695700.0f
#define MOON_KM  1737.4f
#define AU_KM    149597870.7f

static float sind(float x) { return sinf(x * RAD); }
static float cosd(float x) { return cosf(x * RAD); }
static float atan2d(float y, float x) { return atan2f(y, x) * DEG; }
static float asind(float x)
{
    const float r = 1.0f - x * x;
    return atan2d(x, r > 0 ? sqrtf(r) : 0.0f);
}
static float acosd(float x)
{
    const float r = 1.0f - x * x;
    return atan2d(r > 0 ? sqrtf(r) : 0.0f, x);
}

/* Under one turn, without losing what a float cannot hold. */
static float turn(double x)
{
    return (float)(x - 360.0 * floor(x / 360.0));
}

static float half_turn(float x) /* -180 to 180 */
{
    return x - 360.0f * floorf((x + 180.0f) / 360.0f);
}

/* TT - UT1, seconds: what was measured, and from then on the U.S. Naval
 * Observatory's expectation, 100 s at the end of the century. Nobody knows
 * better how the Earth will slow down: NASA's catalogue says twice as much. */
static float delta_t(double t)
{
    static const struct {
        int16_t y, s;
    } D[] = {{1900, -3}, {1910, 10}, {1920, 21}, {1930, 24}, {1940, 24}, {1950, 29}, {1960, 33}, {1970, 40}, {1980, 51},
        {1990, 57}, {2000, 64}, {2010, 66}, {2020, 69}, {2030, 71}, {2050, 79}, {2100, 100}};
    const int n = (int)(sizeof D / sizeof D[0]);
    const float y = (float)(1970.0 + t / 31556952.0);
    if (y <= D[0].y) {
        return D[0].s;
    }
    for (int i = 1; i < n; i++) {
        if (y < D[i].y) {
            return D[i - 1].s + (D[i].s - D[i - 1].s) * (y - D[i - 1].y) / (D[i].y - D[i - 1].y);
        }
    }
    return D[n - 1].s;
}

static double days2000(double t) { return t / SKY_DAY - 10957.5; } /* UT */
static double centuries(double t) { return (days2000(t) + delta_t(t) / SKY_DAY) / 36525.0; }

static float node(double T) { return turn(125.04 - 1934.136 * T); }
/* What the equinox sways, in longitude. */
static float nutation(double T)
{
    return -0.00478f * sind(node(T)) - 0.000367f * sind(turn(560.9329 + 72001.5396 * T));
}

static float obliquity(double T) { return 23.439291f - 0.0130042f * (float)T + 0.00256f * cosd(node(T)); }

static void equatorial(sky_pos_t *p, float e)
{
    const float sl = sind(p->lon);
    const float cl = cosd(p->lon);
    const float sb = sind(p->lat);
    const float cb = cosd(p->lat);
    const float se = sind(e);
    const float ce = cosd(e);
    p->ra = atan2d(sl * cb * ce - sb * se, cl * cb);
    if (p->ra < 0) {
        p->ra += 360.0f;
    }
    p->dec = asind(sb * ce + cb * se * sl);
}

/* The Earth around the sun, VSOP87: amplitude in 1e-8 (radians, or AU),
 * phase, and how fast it turns in radians a millennium. */
typedef struct {
    float a, b;
    double c;
} vsop_t;
static const vsop_t EARTH_L0[] = {
    {3341656, 4.6692568f, 6283.0758500}, {34894, 4.62610f, 12566.1517}, {3497, 2.7441f, 5753.3849},
    {3418, 2.8289f, 3.5231}, {3136, 3.6277f, 77713.7715}, {2676, 4.4181f, 7860.4194}, {2343, 6.1352f, 3930.2097},
    {1324, 0.7425f, 11506.7698}, {1273, 2.0371f, 529.6910}, {1199, 1.1096f, 1577.3435}, {990, 5.233f, 5884.927},
    {902, 2.045f, 26.298}, {857, 3.508f, 398.149}, {780, 1.179f, 5223.694}, {753, 2.533f, 5507.553},
    {505, 4.583f, 18849.228}, {492, 4.205f, 775.523}, {357, 2.920f, 0.067}, {317, 5.849f, 11790.629},
    {284, 1.899f, 796.298}, {271, 0.315f, 10977.079}, {243, 0.345f, 5486.778}, {206, 4.806f, 2544.314},
    {205, 1.869f, 5573.143}, {202, 2.458f, 6069.777},
};
static const vsop_t EARTH_L1[] = {
    {206059, 2.678235f, 6283.0758500}, {4303, 2.6351f, 12566.1517}, {425, 1.590f, 3.523}, {119, 5.796f, 26.298},
    {109, 2.966f, 1577.344},
};
static const vsop_t EARTH_R0[] = {
    {1670700, 3.0984635f, 6283.0758500}, {13956, 3.05525f, 12566.1517}, {3084, 5.1985f, 77713.7715},
    {1628, 1.1739f, 5753.3849}, {1576, 2.8469f, 7860.4194}, {925, 5.453f, 11506.770}, {542, 4.564f, 3930.210},
};

static float vsop(const vsop_t *s, int n, double tau)
{
    float sum = 0;
    for (int i = 0; i < n; i++) {
        sum += s[i].a * cosf(turn(s[i].c * tau * (double)DEG) * RAD + s[i].b);
    }
    return sum * 1e-8f;
}
#define VSOP(t, tau) vsop(t, (int)(sizeof(t) / sizeof((t)[0])), tau)

static void sun_at(double T, sky_pos_t *p)
{
    const double tau = T / 10.0;
    const float f = (float)tau;
    const float l = VSOP(EARTH_L0, tau) + f * VSOP(EARTH_L1, tau) + f * f * (0.00052919f + 0.0000872f * cosf(turn(6283.07585 * tau * (double)DEG) * RAD + 1.0721f));
    const float r = 1.00013989f + VSOP(EARTH_R0, tau) + f * 0.00103019f * cosf(turn(6283.07585 * tau * (double)DEG) * RAD + 1.10749f);
    /* From the Earth, to the date's equinox, with the aberration. */
    p->lon = turn((double)turn((1.75347046 + 6283.31966747 * tau) * 57.29577951308232) + (double)(l * DEG) + 180.0 - 0.000025
        - 0.0056932 / (double)r + (double)nutation(T));
    p->lat = 0;
    p->km = AU_KM * r;
}

/* Multiples of D, M, M', F, then the longitude's 1e-6 degrees and the
 * distance's metres (Meeus, table 47.A). */
static const struct {
    int8_t d, m, n, f;
    int32_t l, r;
} MOON_LR[] = {
    {0, 0, 1, 0, 6288774, -20905355}, {2, 0, -1, 0, 1274027, -3699111}, {2, 0, 0, 0, 658314, -2955968},
    {0, 0, 2, 0, 213618, -569925}, {0, 1, 0, 0, -185116, 48888}, {0, 0, 0, 2, -114332, -3149},
    {2, 0, -2, 0, 58793, 246158}, {2, -1, -1, 0, 57066, -152138}, {2, 0, 1, 0, 53322, -170733},
    {2, -1, 0, 0, 45758, -204586}, {0, 1, -1, 0, -40923, -129620}, {1, 0, 0, 0, -34720, 108743},
    {0, 1, 1, 0, -30383, 104755}, {2, 0, 0, -2, 15327, 10321}, {0, 0, 1, 2, -12528, 0},
    {0, 0, 1, -2, 10980, 79661}, {4, 0, -1, 0, 10675, -34782}, {0, 0, 3, 0, 10034, -23210},
    {4, 0, -2, 0, 8548, -21636}, {2, 1, -1, 0, -7888, 24208}, {2, 1, 0, 0, -6766, 30824},
    {1, 0, -1, 0, -5163, -8379}, {1, 1, 0, 0, 4987, -16675}, {2, -1, 1, 0, 4036, -12831},
    {2, 0, 2, 0, 3994, -10445}, {4, 0, 0, 0, 3861, -11650}, {2, 0, -3, 0, 3665, 14403},
    {0, 1, -2, 0, -2689, -7003}, {2, 0, -1, 2, -2602, 0}, {2, -1, -2, 0, 2390, 10056},
    {1, 0, 1, 0, -2348, 6322}, {2, -2, 0, 0, 2236, -9884}, {0, 1, 2, 0, -2120, 5751},
    {0, 2, 0, 0, -2069, 0}, {2, -2, -1, 0, 2048, -4950}, {2, 0, 1, -2, -1773, 4130},
    {2, 0, 0, 2, -1595, 0}, {4, -1, -1, 0, 1215, -3958}, {0, 0, 2, 2, -1110, 0},
    {3, 0, -1, 0, -892, 3258}, {2, 1, 1, 0, -810, 2616}, {4, -1, -2, 0, 759, -1897},
    {0, 2, -1, 0, -713, -2117}, {2, 2, -1, 0, -700, 2354},
    {2, 1, -2, 0, 691, 0}, {2, -1, 0, -2, 596, 0}, {4, 0, 1, 0, 549, -1423},
    {0, 0, 4, 0, 537, -1117}, {4, -1, 0, 0, 520, -1571}, {1, 0, -2, 0, -487, -1739},
    {2, 1, 0, -2, -399, 0}, {0, 0, 2, -2, -381, -4421}, {1, 1, 1, 0, 351, 0},
    {3, 0, -2, 0, -340, 0}, {4, 0, -3, 0, 330, 0}, {2, -1, 2, 0, 327, 0},
    {0, 2, 1, 0, -323, 1165}, {1, 1, -1, 0, 299, 0}, {2, 0, 3, 0, 294, 0},
    {2, 0, -1, -2, 0, 8752},
};
/* The latitude's 1e-6 degrees (table 47.B). */
static const struct {
    int8_t d, m, n, f;
    int32_t b;
} MOON_B[] = {
    {0, 0, 0, 1, 5128122}, {0, 0, 1, 1, 280602}, {0, 0, 1, -1, 277693}, {2, 0, 0, -1, 173237},
    {2, 0, -1, 1, 55413}, {2, 0, -1, -1, 46271}, {2, 0, 0, 1, 32573}, {0, 0, 2, 1, 17198},
    {2, 0, 1, -1, 9266}, {0, 0, 2, -1, 8822}, {2, -1, 0, -1, 8216}, {2, 0, -2, -1, 4324},
    {2, 0, 1, 1, 4200}, {2, 1, 0, -1, -3359}, {2, -1, -1, 1, 2463}, {2, -1, 0, 1, 2211},
    {2, -1, -1, -1, 2065}, {0, 1, -1, -1, -1870}, {4, 0, -1, -1, 1828}, {0, 1, 0, 1, -1794},
    {0, 0, 0, 3, -1749}, {0, 1, -1, 1, -1565}, {1, 0, 0, 1, -1491}, {0, 1, 1, 1, -1475},
    {0, 1, 1, -1, -1410}, {0, 1, 0, -1, -1344}, {1, 0, 0, -1, -1335}, {0, 0, 3, 1, 1107},
    {4, 0, 0, -1, 1021}, {4, 0, -1, 1, 833}, {0, 0, 1, -3, 777}, {4, 0, -2, 1, 671},
    {2, 0, 0, -3, 607}, {2, 0, 2, -1, 596}, {2, -1, 1, -1, 491}, {2, 0, -2, 1, -451},
    {0, 0, 3, -1, 439}, {2, 0, 2, 1, 422}, {2, 0, -3, -1, 421}, {2, 1, -1, 1, -366},
    {2, 1, 0, 1, -351}, {4, 0, 0, 1, 331}, {2, -1, 1, 1, 315}, {2, -2, 0, -1, 302},
    {0, 0, 1, 3, -283}, {2, 1, 1, -1, -229}, {1, 1, 0, -1, 223}, {1, 1, 0, 1, 223},
    {0, 1, -2, -1, -220}, {2, 1, -1, -1, -220}, {1, 0, 1, 1, -185}, {2, -1, -2, -1, 181},
    {0, 1, 2, 1, -177}, {4, 0, -2, -1, 176}, {4, -1, -1, -1, 166}, {1, 0, 1, -1, -164},
    {4, 0, 1, -1, 132}, {1, 0, -1, -1, -119}, {4, -1, 0, -1, 115}, {2, -2, 0, 1, 107},
};

static float by_eccentricity(int m, float E)
{
    if (m == 0) {
        return 1.0f;
    }
    return m == 1 || m == -1 ? E : E * E;
}

static void moon_at(double T, sky_pos_t *p)
{
    const float L = turn(218.3164477 + 481267.88123421 * T - 0.0015786 * T * T);
    const float D = turn(297.8501921 + 445267.1114034 * T - 0.0018819 * T * T);
    const float M = turn(357.5291092 + 35999.0502909 * T - 0.0001536 * T * T);
    const float N = turn(134.9633964 + 477198.8675055 * T + 0.0087414 * T * T);
    const float F = turn(93.272095 + 483202.0175233 * T - 0.0036539 * T * T);
    const float E = 1.0f - 0.002516f * (float)T;
    float l = 0;
    float r = 0;
    float b = 0;
    for (unsigned i = 0; i < sizeof MOON_LR / sizeof MOON_LR[0]; i++) {
        const float a = MOON_LR[i].d * D + MOON_LR[i].m * M + MOON_LR[i].n * N + MOON_LR[i].f * F;
        const float w = by_eccentricity(MOON_LR[i].m, E);
        l += w * (float)MOON_LR[i].l * sind(a);
        r += w * (float)MOON_LR[i].r * cosd(a);
    }
    for (unsigned i = 0; i < sizeof MOON_B / sizeof MOON_B[0]; i++) {
        const float a = MOON_B[i].d * D + MOON_B[i].m * M + MOON_B[i].n * N + MOON_B[i].f * F;
        b += by_eccentricity(MOON_B[i].m, E) * (float)MOON_B[i].b * sind(a);
    }
    const float A1 = turn(119.75 + 131.849 * T);
    const float A2 = turn(53.09 + 479264.29 * T);
    const float A3 = turn(313.45 + 481266.484 * T);
    l += 3958 * sind(A1) + 1962 * sind(L - F) + 318 * sind(A2);
    b += -2235 * sind(L) + 382 * sind(A3) + 175 * sind(A1 - F) + 175 * sind(A1 + F) + 127 * sind(L - N) - 115 * sind(L + N);
    p->lon = turn((double)L + (double)(l * 1e-6f + nutation(T)));
    p->lat = b * 1e-6f;
    p->km = 385000.56f + r * 0.001f;
}

/* a, e, I, L, longitude of perihelion, of the node; then what each changes in
 * a century. JPL, valid from 1800 to 2050 and a few minutes worse by 2100. */
static const double ELEMENTS[6][12] = {
    {.38709927, .20563593, 7.00497902, 252.2503235, 77.45779628, 48.33076593, .00000037, .00001906, -.00594749, 149472.67411175, .16047689, -.12534081},
    {.72333566, .00677672, 3.39467605, 181.9790995, 131.60246718, 76.67984255, .0000039, -.00004107, -.0007889, 58517.81538729, .00268329, -.27769418},
    {1.52371034, .0933941, 1.84969142, -4.55343205, -23.94362959, 49.55953891, .00001847, .00007882, -.00813131, 19140.30268499, .44441088, -.29257343},
    {5.202887, .04838624, 1.30439695, 34.39644051, 14.72847983, 100.47390909, -.00011607, -.00013253, -.00183714, 3034.74612775, .21252668, .20469106},
    {9.53667594, .05386179, 2.48599187, 49.95424423, 92.59887831, 113.66242448, -.0012506, -.00050991, .00193609, 1222.49362201, -.41897216, -.28867794},
    {1.00000261, .01671123, -.00001531, 100.46457166, 102.93768193, 0, .00000562, -.00004392, -.01294668, 35999.37244981, .32327364, 0},
};
#define EARTH 5

static void heliocentric(int i, double T, float out[3])
{
    const double *k = ELEMENTS[i];
    const float a = (float)(k[0] + k[6] * T);
    const float e = (float)(k[1] + k[7] * T);
    const float I = (float)(k[2] + k[8] * T);
    const double w = k[4] + k[10] * T;
    const float O = (float)(k[5] + k[11] * T);
    const float M = turn(k[3] + k[9] * T - w) * RAD;
    float E = M + e * sinf(M);
    for (int n = 0; n < 6; n++) {
        E -= (E - e * sinf(E) - M) / (1 - e * cosf(E));
    }
    const float x = a * (cosf(E) - e);
    const float y = a * sqrtf(1 - e * e) * sinf(E);
    const float o = (float)w - O;
    const float so = sind(o);
    const float co = cosd(o);
    const float sO = sind(O);
    const float cO = cosd(O);
    const float ci = cosd(I);
    out[0] = (co * cO - so * sO * ci) * x + (-so * cO - co * sO * ci) * y;
    out[1] = (co * sO + so * cO * ci) * x + (-so * sO + co * cO * ci) * y;
    out[2] = so * sind(I) * x + co * sind(I) * y;
}

static float norm3(const float v[3])
{
    return sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
}

static float planet_mag(sky_body_t b, float r_delta, float i, const sky_pos_t *p, double T)
{
    const float m = 5 * log10f(r_delta);
    switch (b) {
    case SKY_MERCURY: return -0.42f + m + 0.0380f * i - 0.000273f * i * i + 2e-6f * i * i * i;
    case SKY_VENUS: return -4.40f + m + 0.0009f * i + 0.000239f * i * i - 6.5e-7f * i * i * i;
    case SKY_MARS: return -1.52f + m + 0.016f * i;
    case SKY_JUPITER: return -9.40f + m + 0.005f * i;
    default: break;
    }
    /* Saturn's rings, more or less open towards us, are half its light. */
    const float inc = 28.075f - 0.013f * (float)T;
    const float nod = 169.508f + 1.395f * (float)T;
    const float sB = fabsf(sind(inc) * cosd(p->lat) * sind(p->lon - nod) - cosd(inc) * sind(p->lat));
    return -8.88f + m + 0.044f * i - 2.60f * sB + 1.25f * sB * sB;
}

static void planet_at(sky_body_t b, double T, sky_pos_t *p)
{
    float e[3];
    float h[3];
    float g[3];
    float d = 0;
    heliocentric(EARTH, T, e);
    for (int pass = 0; pass < 2; pass++) { /* the second, when its light left */
        heliocentric(b - SKY_MERCURY, T - d * 0.0057755 / 36525.0, h);
        for (int i = 0; i < 3; i++) {
            g[i] = h[i] - e[i];
        }
        d = norm3(g);
    }
    const float r = norm3(h);
    const float R = norm3(e);
    p->lon = turn(atan2d(g[1], g[0]) + 1.397 * T);
    p->lat = asind(g[2] / d);
    p->km = d * AU_KM;
    p->mag = planet_mag(b, r * d, acosd((r * r + d * d - R * R) / (2 * r * d)), p, T);
    sky_pos_t s;
    sun_at(T, &s);
    p->elong = acosd(cosd(p->lat) * cosd(p->lon - s.lon));
}

void sky_pos(sky_body_t b, double t, sky_pos_t *out)
{
    const double T = centuries(t);
    memset(out, 0, sizeof *out);
    if (b == SKY_SUN) {
        sun_at(T, out);
    } else if (b == SKY_MOON) {
        moon_at(T, out);
    } else if (b < SKY_BODIES) {
        planet_at(b, T, out);
    }
    equatorial(out, obliquity(T));
}

/* -------------------------------------------------------------- the horizon */

static float sidereal(double t) /* at Greenwich */
{
    return turn(280.46061837 + 360.98564736629 * days2000(t));
}

sky_hz_t sky_hz_fixed(float ra, float dec, double t, const sky_place_t *at)
{
    const float H = sidereal(t) + at->lon - ra;
    const float sp = sind(at->lat);
    const float cp = cosd(at->lat);
    const float sd = sind(dec);
    const float cd = cosd(dec);
    const float cH = cosd(H);
    sky_hz_t h;
    h.alt = asind(sp * sd + cp * cd * cH);
    h.az = atan2d(sind(H) * cd, cH * sp * cd - sd * cp) + 180.0f;
    return h;
}

sky_hz_t sky_hz(const sky_target_t *what, double t, const sky_place_t *at)
{
    if (what->body == SKY_FIXED) {
        return sky_hz_fixed(what->ra, what->dec, t, at);
    }
    sky_pos_t p;
    sky_pos(what->body, t, &p);
    sky_hz_t h = sky_hz_fixed(p.ra, p.dec, t, at);
    if (p.km < 1e6f) { /* the moon: from the ground, not from the centre */
        h.alt -= asind(EARTH_KM / p.km * cosd(h.alt));
    }
    return h;
}

float sky_seen(float alt)
{
    if (alt < -1.0f) {
        return alt;
    }
    const float x = (alt + 10.3f / (alt + 5.11f)) * RAD;
    return alt + 1.02f * cosf(x) / sinf(x) / 60.0f;
}

/* ------------------------------------------------------------- the searches */

int sky_crossings(sky_fn_t fn, const void *ctx, double a, double b, double step, sky_cross_t *out, int max)
{
    int n = 0;
    float p = fn(a, ctx);
    for (double x = a; x < b && n < max; x += step) {
        const double y = x + step < b ? x + step : b;
        const float q = fn(y, ctx);
        if ((p < 0) != (q < 0)) {
            double lo = x;
            double hi = y;
            while (hi - lo > 0.5) {
                const double mid = (lo + hi) / 2;
                if ((fn(mid, ctx) < 0) == (p < 0)) {
                    lo = mid;
                } else {
                    hi = mid;
                }
            }
            out[n].t = (lo + hi) / 2;
            out[n++].up = q >= 0;
        }
        p = q;
    }
    return n;
}

/* The largest of fn between a and b, to a second. */
static double maximum(sky_fn_t fn, const void *ctx, double a, double b)
{
    while (b - a > 1.0) {
        const double x = a + (b - a) / 3;
        const double y = b - (b - a) / 3;
        if (fn(x, ctx) < fn(y, ctx)) {
            a = x;
        } else {
            b = y;
        }
    }
    return (a + b) / 2;
}

typedef struct {
    const sky_target_t *what;
    const sky_place_t *at;
    float alt;
} alt_ctx_t;

static float alt_over(double t, const void *ctx)
{
    const alt_ctx_t *c = ctx;
    return sky_hz(c->what, t, c->at).alt - c->alt;
}

int sky_alt_crossings(const sky_target_t *what, float alt, double a, double b, const sky_place_t *at,
    sky_cross_t *out, int max)
{
    const alt_ctx_t c = {what, at, alt};
    return sky_crossings(alt_over, &c, a, b, 900, out, max);
}

double sky_highest(const sky_target_t *what, double a, double b, const sky_place_t *at)
{
    const alt_ctx_t c = {what, at, 0};
    return maximum(alt_over, &c, a, b);
}

/* ----------------------------------------------------- the moon, the seasons */

static double elong_at(double t)
{
    sky_pos_t s;
    sky_pos_t m;
    sky_pos(SKY_SUN, t, &s);
    sky_pos(SKY_MOON, t, &m);
    return turn((double)m.lon - s.lon);
}

float sky_moon_elong(double t) { return (float)elong_at(t); }

float sky_moon_lit(double t)
{
    sky_pos_t s;
    sky_pos_t m;
    sky_pos(SKY_SUN, t, &s);
    sky_pos(SKY_MOON, t, &m);
    const float psi = acosd(cosd(m.lat) * cosd(m.lon - s.lon));
    const float i = atan2d(s.km * sind(psi), m.km - s.km * cosd(psi));
    return (1 + cosd(i)) / 2;
}

/* The moon gains 12.19 degrees a day on the sun, give or take one: each step
 * leaves a tenth of the error at worst. */
static double settle_phase(double t, int k)
{
    for (int i = 0; i < 8; i++) {
        const double e = half_turn((float)elong_at(t) - 90.0f * k);
        t -= e / 12.1907 * SKY_DAY;
        if (fabs(e) < 2e-5) {
            break;
        }
    }
    return t;
}

double sky_next_phase(double t, int k)
{
    const double ahead = turn(90.0 * k - elong_at(t)) / 12.1907 * SKY_DAY;
    double p = settle_phase(t + ahead, k);
    if (p <= t) {
        p = settle_phase(p + 29.53 * SKY_DAY, k);
    }
    return p;
}

static double sun_reaches(double t, float lon)
{
    for (int i = 0; i < 8; i++) {
        sky_pos_t s;
        sky_pos(SKY_SUN, t, &s);
        t -= half_turn(s.lon - lon) / 0.98565 * SKY_DAY;
    }
    return t;
}

double sky_season(int year, int k)
{
    return sun_reaches(sky_utc(year, 3 + 3 * k, 21, 0), 90.0f * k);
}

/* -------------------------------------------------------------- the eclipses */

/* From the place to a body, in kilometres along the equator's axes. */
static void from_place(const sky_pos_t *p, double t, const sky_place_t *at, float out[3])
{
    const float th = sidereal(t) + at->lon;
    const float u = atan2d(0.99664719f * sind(at->lat), cosd(at->lat));
    const float rc = EARTH_KM * cosd(u);
    out[0] = p->km * cosd(p->dec) * cosd(p->ra) - rc * cosd(th);
    out[1] = p->km * cosd(p->dec) * sind(p->ra) - rc * sind(th);
    out[2] = p->km * sind(p->dec) - EARTH_KM * 0.99664719f * sind(u);
}

static float covered(float sep, float rs, float rm)
{
    if (sep >= rs + rm) {
        return 0;
    }
    if (sep <= fabsf(rs - rm)) {
        return rm >= rs ? 1.0f : rm * rm / (rs * rs);
    }
    const float A = acosd((sep * sep + rs * rs - rm * rm) / (2 * sep * rs)) * RAD;
    const float B = acosd((sep * sep + rm * rm - rs * rs) / (2 * sep * rm)) * RAD;
    return (rs * rs * (A - sinf(2 * A) / 2) + rm * rm * (B - sinf(2 * B) / 2)) / (3.14159265f * rs * rs);
}

void sky_sun_eclipse_at(double t, const sky_place_t *at, sky_sun_ecl_t *out)
{
    sky_pos_t p;
    float s[3];
    float m[3];
    float d = 0;
    sky_pos(SKY_SUN, t, &p);
    from_place(&p, t, at, s);
    sky_pos(SKY_MOON, t, &p);
    from_place(&p, t, at, m);
    const float ds = norm3(s);
    const float dm = norm3(m);
    for (int i = 0; i < 3; i++) { /* the chord: near zero, a cosine says nothing */
        const float x = s[i] / ds - m[i] / dm;
        d += x * x;
    }
    out->sep = 2 * asind(sqrtf(d) / 2);
    out->rs = asind(SUN_KM / ds);
    out->rm = asind(MOON_KM / dm);
    out->cover = covered(out->sep, out->rs, out->rm);
    out->sun = sky_hz_fixed(atan2d(s[1], s[0]), asind(s[2] / ds), t, at);
    const sky_hz_t h = sky_hz_fixed(atan2d(m[1], m[0]), asind(m[2] / dm), t, at);
    out->dx = half_turn(h.az - out->sun.az) * cosd(out->sun.alt);
    out->dy = h.alt - out->sun.alt;
}

typedef struct {
    const sky_place_t *at;
    int sign; /* of the moon's radius: +1 touches from outside, -1 is inside */
} ecl_ctx_t;

static float ecl_near(double t, const void *ctx)
{
    const ecl_ctx_t *c = ctx;
    sky_sun_ecl_t e;
    sky_sun_eclipse_at(t, c->at, &e);
    return -e.sep;
}

static float ecl_touch(double t, const void *ctx)
{
    const ecl_ctx_t *c = ctx;
    sky_sun_ecl_t e;
    sky_sun_eclipse_at(t, c->at, &e);
    return (c->sign > 0 ? e.rs + e.rm : fabsf(e.rs - e.rm)) - e.sep;
}

bool sky_sun_eclipse(double new_moon, const sky_place_t *at, sky_sun_local_t *out)
{
    memset(out, 0, sizeof *out);
    sky_pos_t m;
    sky_pos(SKY_MOON, new_moon, &m);
    /* How far the shadow's axis passes from the Earth's centre: the moon's
     * path leans 5 degrees 45 minutes on the ecliptic as the sun sees it. */
    if (fabsf(m.lat) * 0.995f > asind(EARTH_KM / m.km) + 0.533f) {
        return false;
    }
    ecl_ctx_t c = {at, 1};
    sky_cross_t x[2];
    out->max = maximum(ecl_near, &c, new_moon - 4 * 3600, new_moon + 4 * 3600);
    if (sky_crossings(ecl_touch, &c, out->max - 3 * 3600, out->max + 3 * 3600, 900, x, 2) < 2) {
        return true;
    }
    out->begin = x[0].t;
    out->end = x[1].t;
    /* What of it happens with the sun up: it rises or sets once at most. */
    const sky_target_t sun = {SKY_SUN, 0, 0};
    double a = out->begin;
    double b = out->end;
    sky_cross_t r[1];
    if (sky_alt_crossings(&sun, SKY_RISE_SUN, a, b, at, r, 1)) {
        *(r[0].up ? &a : &b) = r[0].t;
    } else if (sky_hz(&sun, out->max, at).alt < SKY_RISE_SUN) {
        return true;
    }
    out->best = out->max < a ? a : out->max;
    out->best = out->best > b ? b : out->best;
    sky_sun_ecl_t e;
    sky_sun_eclipse_at(out->best, at, &e);
    out->cover = e.cover;
    out->kind = SKY_ECL_PARTIAL;
    c.sign = -1;
    if (sky_crossings(ecl_touch, &c, out->max - 900, out->max + 900, 900, x, 2) == 2) {
        out->tot_begin = x[0].t;
        out->tot_end = x[1].t;
        if (e.sep <= fabsf(e.rs - e.rm)) {
            out->kind = e.rm >= e.rs ? SKY_ECL_TOTAL : SKY_ECL_ANNULAR;
        }
    }
    return true;
}

void sky_shadow_at(double t, sky_shadow_t *out)
{
    sky_pos_t s;
    sky_pos_t m;
    sky_pos(SKY_SUN, t, &s);
    sky_pos(SKY_MOON, t, &m);
    const float pm = 0.99834f * asind(EARTH_KM / m.km);
    const float ps = 0.00244f;
    const float rs = asind(SUN_KM / s.km);
    out->x = half_turn(m.lon - s.lon - 180.0f) * cosd(m.lat);
    out->y = m.lat;
    out->moon = asind(MOON_KM / m.km);
    /* Danjon's: the air makes the Earth's shadow a hundredth larger. */
    out->umbra = 1.01f * pm + ps - rs;
    out->penumbra = 1.01f * pm + ps + rs;
}

static float shadow_sep(const sky_shadow_t *s) { return sqrtf(s->x * s->x + s->y * s->y); }

static float shadow_near(double t, const void *ctx)
{
    (void)ctx;
    sky_shadow_t s;
    sky_shadow_at(t, &s);
    return -shadow_sep(&s);
}

/* ctx: 0 touches the penumbra, 1 the umbra, 2 is wholly in the umbra. */
static float shadow_touch(double t, const void *ctx)
{
    const int what = *(const int *)ctx;
    sky_shadow_t s;
    sky_shadow_at(t, &s);
    static const int8_t MOON[] = {1, 1, -1};
    return (what == 0 ? s.penumbra : s.umbra) + (float)MOON[what] * s.moon - shadow_sep(&s);
}

bool sky_moon_eclipse(double full_moon, const sky_place_t *at, sky_moon_ecl_t *out)
{
    memset(out, 0, sizeof *out);
    sky_shadow_t s;
    sky_shadow_at(full_moon, &s);
    if (shadow_sep(&s) > 2.0f) {
        return false;
    }
    out->max = maximum(shadow_near, NULL, full_moon - 3600, full_moon + 3600);
    sky_shadow_at(out->max, &s);
    const float sep = shadow_sep(&s);
    out->umbral = (s.umbra + s.moon - sep) / (2 * s.moon);
    out->penumbral = (s.penumbra + s.moon - sep) / (2 * s.moon);
    if (out->penumbral <= 0) {
        return false;
    }
    double *const pairs[] = {out->pen, out->par, out->tot};
    for (int i = 0; i < 3; i++) {
        sky_cross_t x[2];
        if (sky_crossings(shadow_touch, &i, out->max - 4 * 3600, out->max + 4 * 3600, 600, x, 2) == 2) {
            pairs[i][0] = x[0].t;
            pairs[i][1] = x[1].t;
        }
    }
    /* What there is to see is the partial, or the penumbra without one. */
    const double *const p = out->par[0] != 0 ? out->par : out->pen;
    const double a = p[0] != 0 ? p[0] : out->max;
    const double b = p[0] != 0 ? p[1] : out->max;
    const sky_target_t moon = {SKY_MOON, 0, 0};
    out->whole = true;
    for (int i = 0; i <= 12; i++) {
        const bool up = sky_hz(&moon, a + (b - a) * i / 12, at).alt > SKY_RISE_MOON;
        out->any = out->any || up;
        out->whole = out->whole && up;
    }
    return true;
}

/* --------------------------------------------------- the showers, the year */

/* The International Meteor Organization's main showers: solar longitude of
 * the peak, rate and radiant. */
const sky_shower_t SKY_SHOWER[SKY_SHOWERS] = {
    {283.15f, 80, 230, 49},  /* Quadrantids */
    {32.32f, 18, 271, 34},   /* Lyrids */
    {45.5f, 50, 338, -1},    /* Eta Aquariids */
    {140.0f, 100, 48, 58},   /* Perseids */
    {208.0f, 20, 95, 16},    /* Orionids */
    {235.27f, 10, 152, 22},  /* Leonids */
    {262.2f, 150, 112, 33},  /* Geminids */
};

double sky_shower_peak(int year, int i)
{
    /* Near the day first: a shower comes back to its date every year. */
    const float lon = SKY_SHOWER[i].sun_lon;
    const float from_january = lon >= 280.0f ? lon - 280.0f : lon + 80.0f;
    const double t = sky_utc(year, 1, 1, 0) + from_january / 0.98565 * SKY_DAY;
    return sun_reaches(t, lon + 0.01397f * (float)(year - 2000));
}

typedef struct {
    sky_event_t *out;
    int n, max;
    double a, b;
} list_t;

static sky_event_t *add(list_t *l, double t, sky_ev_kind_t kind, int sub)
{
    if (t < l->a || t >= l->b || l->n >= l->max) {
        return NULL;
    }
    int i = l->n++;
    while (i > 0 && l->out[i - 1].t > t) {
        l->out[i] = l->out[i - 1];
        i--;
    }
    l->out[i] = (sky_event_t){.t = t, .kind = (uint8_t)kind, .sub = (uint8_t)sub};
    return &l->out[i];
}

static void add_phase(list_t *l, double t, int k, const sky_place_t *at)
{
    sky_event_t *e = add(l, t, SKY_EV_PHASE, k);
    if (e && k == 2) {
        sky_pos_t m;
        sky_pos(SKY_MOON, t, &m);
        e->a = m.km;
        e->super = m.km < SKY_SUPERMOON_KM;
        sky_moon_ecl_t x;
        e = sky_moon_eclipse(t, at, &x) ? add(l, x.max, SKY_EV_MOON_ECLIPSE, x.any) : NULL;
        if (e) {
            e->a = x.umbral;
        }
    } else if (e && k == 0) {
        sky_sun_local_t x;
        e = sky_sun_eclipse(t, at, &x) ? add(l, x.kind ? x.best : t, SKY_EV_SUN_ECLIPSE, x.kind) : NULL;
        if (e) {
            e->a = x.cover;
        }
    }
}

int sky_events(double a, double b, const sky_place_t *at, sky_event_t *out, int max)
{
    list_t l = {out, 0, max, a, b};
    int y0;
    int y1;
    int m;
    int d;
    sky_ymd(a, &y0, &m, &d);
    sky_ymd(b, &y1, &m, &d);
    for (int y = y0; y <= y1; y++) {
        for (int i = 0; i < SKY_SHOWERS; i++) {
            const double t = sky_shower_peak(y, i);
            sky_event_t *e = add(&l, t, SKY_EV_SHOWER, i);
            if (e) {
                e->a = sky_moon_lit(t);
            }
        }
        for (int k = 0; k < 4; k++) {
            add(&l, sky_season(y, k), SKY_EV_SEASON, k);
        }
    }
    int k = (int)(elong_at(a) / 90.0) + 1; /* the first to come */
    for (double t = a; (t = sky_next_phase(t, k & 3)) < b; k++) {
        add_phase(&l, t, k & 3, at);
    }
    return l.n;
}

/* ------------------------------------------------------------------ the dates */

/* Days from 1970 to a date and back: Howard Hinnant's, in the era of 400
 * years, which never needs a table of months. */
double sky_utc(int y, int m, int d, int hour)
{
    y -= m <= 2;
    const int era = y / 400;
    const int yoe = y - era * 400;
    const int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return (era * 146097 + doe - 719468) * SKY_DAY + hour * 3600.0;
}

void sky_ymd(double t, int *y, int *m, int *d)
{
    const int z = (int)floor(t / SKY_DAY) + 719468;
    const int era = z / 146097;
    const int doe = z - era * 146097;
    const int yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const int doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const int mp = (5 * doy + 2) / 153;
    *d = doy - (153 * mp + 2) / 5 + 1;
    *m = mp < 10 ? mp + 3 : mp - 9;
    *y = yoe + era * 400 + (*m <= 2);
}

int sky_weekday(double t)
{
    const int d = (int)floor(t / SKY_DAY) + 3; /* 1 January 1970 was a Thursday */
    return (d % 7 + 7) % 7;
}
