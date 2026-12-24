/*
 * SGP4 as in "Revisiting Spacetrack Report #3" (Vallado, Crawford, Hujsak and
 * Kelso, AIAA 2006-6753), with the WGS-72 constants the published orbits are
 * made with, and without the part for satellites over 225 minutes a turn.
 *
 * The board has no double-precision unit: the angles that grow with time are
 * brought under a turn in double, and from there on everything is in float,
 * which holds a low orbit to a few metres.
 */
#include "sky_orbit.h"

#include <math.h>
#include <string.h>

#define PI2  6.283185307179586
#define RAD  0.017453292519943f
#define DEG  57.29577951308232f
#define RE   6378.135 /* WGS-72 */
#define XKE  0.07436691613317342
#define J2   0.001082616
#define J4   (-0.00000165597)
#define J3J2 (-0.00000253881 / 0.001082616)

/* ------------------------------------------------------------------ the CSV */

typedef enum { C_NAME, C_EPOCH, C_MOTION, C_ECC, C_INCL, C_NODE, C_ARGP, C_MEAN, C_NORAD, C_BSTAR } col_t;

static bool digit(char c) { return c >= '0' && c <= '9'; }
static bool ends(char c) { return c == ',' || c == '\r' || c == '\n' || c == '\0'; }

const char *sky_csv_next(const char *line)
{
    const char *p = strchr(line, '\n');
    return p && p[1] ? p + 1 : NULL;
}

bool sky_csv_header(const char *line, int8_t col[SKY_CSV_COLS])
{
    static const char *const NAME[SKY_CSV_COLS] = {"OBJECT_NAME", "EPOCH", "MEAN_MOTION", "ECCENTRICITY", "INCLINATION",
        "RA_OF_ASC_NODE", "ARG_OF_PERICENTER", "MEAN_ANOMALY", "NORAD_CAT_ID", "BSTAR"};
    int found = 0;
    memset(col, -1, SKY_CSV_COLS);
    for (int8_t k = 0; k < 40; k++) {
        size_t n = 0;
        while (!ends(line[n])) {
            n++;
        }
        for (int i = 0; i < SKY_CSV_COLS; i++) {
            if (strlen(NAME[i]) == n && strncmp(NAME[i], line, n) == 0 && col[i] < 0) {
                col[i] = k;
                found++;
            }
        }
        if (line[n] != ',') {
            break;
        }
        line += n + 1;
    }
    return found == SKY_CSV_COLS;
}

static const char *column(const char *line, int k)
{
    while (k > 0 && !ends(*line)) {
        while (!ends(*line)) {
            line++;
        }
        if (*line != ',') {
            return NULL;
        }
        line++;
        k--;
    }
    while (k > 0 && *line == ',') { /* empty columns */
        line++;
        k--;
    }
    return k ? NULL : line;
}

/* ".93929E-4", "15.49970573": the API has no strtod(). */
static bool number(const char *p, double *out)
{
    double v = 0;
    int e = 0;
    int digits = 0;
    const bool minus = p && *p == '-';
    if (!p) {
        return false;
    }
    p += minus || *p == '+';
    for (; digit(*p); p++, digits++) {
        v = v * 10 + (*p - '0');
    }
    if (*p == '.') {
        for (p++; digit(*p); p++, digits++) {
            v = v * 10 + (*p - '0');
            e--;
        }
    }
    if (!digits || digits > 18) {
        return false;
    }
    if (*p == 'E' || *p == 'e') {
        p++;
        const bool less = *p == '-';
        p += less || *p == '+';
        int x = 0;
        for (; digit(*p) && x < 100; p++) {
            x = x * 10 + (*p - '0');
        }
        e += less ? -x : x;
    }
    if (!ends(*p) || e < -60 || e > 60) {
        return false;
    }
    double scale = 1;
    for (int k = e < 0 ? -e : e; k > 0; k--) {
        scale *= 10;
    }
    v = e < 0 ? v / scale : v * scale;
    *out = minus ? -v : v;
    return true;
}

static int digits_of(const char *p, int n)
{
    int v = 0;
    for (int i = 0; i < n; i++) {
        if (!digit(p[i])) {
            return -1;
        }
        v = v * 10 + (p[i] - '0');
    }
    return v;
}

/* "2026-12-23T23:04:57.873216", in UTC. */
static bool date(const char *p, double *out)
{
    for (int i = 0; i < 19; i++) {
        if (!p || ends(p[i])) {
            return false;
        }
    }
    const int y = digits_of(p, 4);
    const int m = digits_of(p + 5, 2);
    const int d = digits_of(p + 8, 2);
    const int h = digits_of(p + 11, 2);
    const int mi = digits_of(p + 14, 2);
    double s;
    if (y < 1957 || m < 1 || m > 12 || d < 1 || d > 31 || h < 0 || mi < 0 || !number(p + 17, &s)) {
        return false;
    }
    *out = sky_utc(y, m, d, h) + mi * 60 + s;
    return true;
}

/* ---------------------------------------------------------------- the orbit */

static float turn(double x) { return (float)(x - PI2 * floor(x / PI2)); }

static double cube(double x) { return x * x * x; }

/* The terms that do not change with time. The names are the paper's, less
 * their ending. */
static bool prepare(sky_sat_t *s, double motion)
{
    const double e = s->ecc;
    const double cosi = cosf(s->incl);
    const double sini = sinf(s->incl);
    const double cos2 = cosi * cosi;
    const double cos4 = cos2 * cos2;
    const double om = 1 - e * e;
    const double rtom = sqrt(om);
    const double con41 = 3 * cos2 - 1;
    const double con42 = 1 - 5 * cos2;

    /* The published motion is Kozai's; the theory wants Brouwer's. */
    const double ak = pow(XKE / motion, 2.0 / 3);
    const double d1 = 0.75 * J2 * con41 / (rtom * om);
    double del = d1 / (ak * ak);
    const double adel = ak * (1 - del * del - del * (1.0 / 3 + 134 * del * del / 81));
    del = d1 / (adel * adel);
    const double n = motion / (1 + del);
    const double a = pow(XKE / n, 2.0 / 3);
    const double p = a * om;
    const double rp = a * (1 - e);
    if (rp < 1) {
        return false;
    }

    /* The air, thicker for the ones that come lower. */
    double low = 78 / RE + 1;
    double q = (120 - 78) / RE;
    const double perigee = (rp - 1) * RE;
    if (perigee < 156) {
        const double h = perigee < 98 ? 20 : perigee - 78;
        q = (120 - h) / RE;
        low = h / RE + 1;
    }
    const double tsi = 1 / (a - low);
    const double eta = a * e * tsi;
    const double eta2 = eta * eta;
    const double eeta = e * eta;
    const double psi = fabs(1 - eta2);
    const double coef = q * q * q * q * tsi * tsi * tsi * tsi;
    const double coef1 = coef / pow(psi, 3.5);
    const double c2 = coef1 * n *
        (a * (1 + 1.5 * eta2 + eeta * (4 + eta2)) + 0.375 * J2 * tsi / psi * con41 * (8 + 3 * eta2 * (8 + eta2)));
    const double c1 = s->bstar * c2;
    const double c3 = e > 1e-4 ? -2 * coef * tsi * J3J2 * n * sini / e : 0;
    const double x1mth2 = 1 - cos2;
    s->c4 = 2 * n * coef1 * a * om *
        (eta * (2 + 0.5 * eta2) + e * (0.5 + 2 * eta2) -
            J2 * tsi / (a * psi) *
                (-3 * con41 * (1 - 2 * eeta + eta2 * (1.5 - 0.5 * eeta)) +
                    0.75 * x1mth2 * (2 * eta2 - eeta * (1 + eta2)) * cos(2 * s->argp)));
    s->c5 = 2 * coef1 * a * om * (1 + 2.75 * (eta2 + eeta) + eeta * eta2);
    s->c1 = c1;

    const double p2 = 1 / (p * p);
    const double t1 = 1.5 * J2 * p2 * n;
    const double t2 = 0.5 * t1 * J2 * p2;
    const double t3 = -0.46875 * J4 * p2 * p2 * n;
    s->dmean = n + 0.5 * t1 * rtom * con41 + 0.0625 * t2 * rtom * (13 - 78 * cos2 + 137 * cos4);
    s->dargp = -0.5 * t1 * con42 + 0.0625 * t2 * (7 - 114 * cos2 + 395 * cos4) + t3 * (3 - 36 * cos2 + 49 * cos4);
    const double h1 = -t1 * cosi;
    s->dnode = h1 + (0.5 * t2 * (4 - 19 * cos2) + 2 * t3 * (3 - 7 * cos2)) * cosi;
    s->omg = (float)(s->bstar * c3 * cos(s->argp));
    s->xm = e > 1e-4 ? (float)(-2.0 / 3 * coef * s->bstar / eeta) : 0;
    s->node2 = 3.5 * om * h1 * c1;
    s->t2 = 1.5 * c1;
    const double under = fabs(cosi + 1) > 1.5e-12 ? 1 + cosi : 1.5e-12;
    s->xl = (float)(-0.25 * J3J2 * sini * (3 + 5 * cosi) / under);
    s->ay = (float)(-0.5 * J3J2 * sini);
    s->delmo = (float)cube(1 + eta * cos(s->mean));
    s->sin_mean = (float)sin(s->mean);
    s->simple = rp < 220 / RE + 1;
    if (!s->simple) {
        const double cc = c1 * c1;
        s->d2 = 4 * a * tsi * cc;
        const double x = s->d2 * tsi * c1 / 3;
        s->d3 = (17 * a + low) * x;
        s->d4 = 0.5 * x * a * tsi * (221 * a + 31 * low) * c1;
        s->t3 = s->d2 + 2 * cc;
        s->t4 = 0.25 * (3 * s->d3 + c1 * (12 * s->d2 + 10 * cc));
        s->t5 = 0.2 * (3 * s->d4 + 12 * c1 * s->d3 + 6 * s->d2 * s->d2 + 15 * cc * (2 * s->d2 + cc));
    }
    s->n = n;
    s->a = (float)a;
    s->eta = (float)eta;
    s->sin_i = (float)sini;
    s->cos_i = (float)cosi;
    s->con41 = (float)con41;
    s->x1mth2 = (float)x1mth2;
    s->x7thm1 = (float)(7 * cos2 - 1);

    /* Two degrees of room: the Earth is not round, and the orbit breathes. */
    const float up = 1 / (float)(a * (1 + e));
    s->reach = atan2f(sqrtf(1 - up * up), up) * DEG + 2;
    s->rate = ((float)(n * (1 + e) * (1 + e) / (om * rtom)) / 60 * 1.02f + 7.2921e-5f) * DEG;
    return true;
}

bool sky_csv_line(const char *line, const int8_t col[SKY_CSV_COLS], sky_sat_t *out)
{
    double v[SKY_CSV_COLS] = {0};
    memset(out, 0, sizeof *out);
    for (int i = C_MOTION; i < SKY_CSV_COLS; i++) {
        if (!number(column(line, col[i]), &v[i])) {
            return false;
        }
    }
    const char *name = column(line, col[C_NAME]);
    if (!name || !date(column(line, col[C_EPOCH]), &out->epoch) || v[C_MOTION] <= 6.4 || v[C_MOTION] > 18 || v[C_ECC] < 0 ||
        v[C_ECC] >= 0.9 || v[C_INCL] < 0 || v[C_INCL] > 180 || v[C_NORAD] < 1 || v[C_NORAD] > 999999999) {
        return false;
    }
    size_t n = 0;
    while (n + 1 < sizeof out->name && !ends(name[n])) {
        out->name[n] = name[n];
        n++;
    }
    const double rad = PI2 / 360;
    out->norad = (int32_t)v[C_NORAD];
    out->incl = (float)(v[C_INCL] * rad);
    out->ecc = (float)v[C_ECC];
    out->node = v[C_NODE] * rad;
    out->argp = v[C_ARGP] * rad;
    out->mean = v[C_MEAN] * rad;
    out->bstar = v[C_BSTAR];
    return prepare(out, v[C_MOTION] * PI2 / 1440);
}

/* What the pull of the Earth's shape does within a turn, added to where a
 * smooth orbit has it. */
static bool within_turn(const sky_sat_t *s, float a, float e, float argp, float node, float mean, sky_eci_t *out)
{
    const float axn = e * cosf(argp);
    float k = 1 / (a * (1 - e * e));
    const float ayn = e * sinf(argp) + k * s->ay;
    const float u = turn((double)mean + (double)argp + (double)(k * s->xl * axn));
    float eo = u;
    float sine = 0;
    float cose = 1;
    for (int i = 0; i < 10; i++) {
        sine = sinf(eo);
        cose = cosf(eo);
        float d = (u - ayn * cose + axn * sine - eo) / (1 - cose * axn - sine * ayn);
        d = d > 0.95f ? 0.95f : d;
        d = d < -0.95f ? -0.95f : d;
        eo += d;
        if (fabsf(d) < 1e-6f) {
            break;
        }
    }
    sine = sinf(eo);
    cose = cosf(eo);
    const float ecose = axn * cose + ayn * sine;
    const float esine = axn * sine - ayn * cose;
    const float el2 = axn * axn + ayn * ayn;
    const float pl = a * (1 - el2);
    if (!(pl > 0)) {
        return false;
    }
    const float rl = a * (1 - ecose);
    const float betal = sqrtf(1 - el2);
    k = esine / (1 + betal);
    const float sinu = a / rl * (sine - ayn - axn * k);
    const float cosu = a / rl * (cose - axn + ayn * k);
    const float sin2u = 2 * cosu * sinu;
    const float cos2u = 1 - 2 * sinu * sinu;
    const float k1 = 0.5f * (float)J2 / pl;
    const float k2 = k1 / pl;
    const float r = rl * (1 - 1.5f * k2 * betal * s->con41) + 0.5f * k1 * s->x1mth2 * cos2u;
    const float su = atan2f(sinu, cosu) - 0.25f * k2 * s->x7thm1 * sin2u;
    const float no = node + 1.5f * k2 * s->cos_i * sin2u;
    const float in = s->incl + 1.5f * k2 * s->cos_i * s->sin_i * cos2u;
    if (!(r >= 1)) {
        return false;
    }
    const float sn = sinf(no);
    const float cn = cosf(no);
    const float si = sinf(in);
    const float ci = cosf(in);
    const float ss = sinf(su);
    const float cs = cosf(su);
    const float km = r * (float)RE;
    out->x = km * (cn * cs - sn * ci * ss);
    out->y = km * (sn * cs + cn * ci * ss);
    out->z = km * si * ss;
    out->normal[0] = sn * si;
    out->normal[1] = -cn * si;
    out->normal[2] = ci;
    return true;
}

bool sky_sat_at(const sky_sat_t *s, double when, sky_eci_t *out)
{
    const double t = (when - s->epoch) / 60;
    const double tt = t * t;
    double mean = s->mean + s->dmean * t;
    double argp = s->argp + s->dargp * t;
    double tempa = 1 - s->c1 * t;
    double tempe = s->bstar * s->c4 * t;
    double templ = s->t2 * tt;
    if (!s->simple) {
        const float c = 1 + s->eta * cosf(turn(mean));
        const double x = (double)s->omg * t + (double)(s->xm * (c * c * c - s->delmo));
        mean += x;
        argp -= x;
        tempa -= tt * (s->d2 + t * (s->d3 + t * s->d4));
        tempe += s->bstar * s->c5 * (double)(sinf(turn(mean)) - s->sin_mean);
        templ += tt * t * (s->t3 + t * (s->t4 + t * s->t5));
    }
    const float e = s->ecc - (float)tempe;
    if (!(e > -0.001f && e < 1) || tempa <= 0) {
        return false;
    }
    mean += s->n * templ;
    return within_turn(s, s->a * (float)(tempa * tempa), e < 1e-6f ? 1e-6f : e, turn(argp),
        turn(s->node + s->dnode * t + s->node2 * tt), turn(mean), out);
}

/* ----------------------------------------------------------------- the view */

/* The place's sidereal time, radians. */
static float sidereal(double t, float lon)
{
    return turn((280.46061837 + 360.98564736629 * (t / SKY_DAY - 10957.5) + (double)lon) * (PI2 / 360));
}

/* Its vertical. */
static void vertical(double t, const sky_place_t *at, float v[3])
{
    const float th = sidereal(t, at->lon);
    const float c = cosf(at->lat * RAD);
    v[0] = c * cosf(th);
    v[1] = c * sinf(th);
    v[2] = sinf(at->lat * RAD);
}

sky_look_t sky_look(const sky_eci_t *e, double t, const sky_place_t *at)
{
    const float f = 1 / 298.257223563f; /* WGS-84, as the place's coordinates */
    const float e2 = f * (2 - f);
    const float th = sidereal(t, at->lon);
    const float st = sinf(th);
    const float ct = cosf(th);
    const float sp = sinf(at->lat * RAD);
    const float cp = cosf(at->lat * RAD);
    const float n = 6378.137f / sqrtf(1 - e2 * sp * sp);
    const float x = e->x - n * cp * ct;
    const float y = e->y - n * cp * st;
    const float z = e->z - n * (1 - e2) * sp;
    const float south = sp * (ct * x + st * y) - cp * z;
    const float east = ct * y - st * x;
    const float up = cp * (ct * x + st * y) + sp * z;
    sky_look_t o;
    const float flat = sqrtf(south * south + east * east);
    o.alt = atan2f(up, flat) * DEG;
    o.az = atan2f(-east, south) * DEG + 180;
    o.km = sqrtf(flat * flat + up * up);
    return o;
}

float sky_sat_away(const sky_sat_t *s, double t, const sky_place_t *at)
{
    sky_eci_t a;
    sky_eci_t b;
    const float half = 2; /* seconds to each side */
    if (!sky_sat_at(s, t - (double)half, &a) || !sky_sat_at(s, t + (double)half, &b)) {
        return 0;
    }
    return (sky_look(&b, t + (double)half, at).km - sky_look(&a, t - (double)half, at).km) * 1000 / (2 * half);
}

/* Towards the sun, which in a pass hardly moves. */
static void sunwards(double t, float v[3])
{
    sky_pos_t p;
    sky_pos(SKY_SUN, t, &p);
    const float c = cosf(p.dec * RAD);
    v[0] = c * cosf(p.ra * RAD);
    v[1] = c * sinf(p.ra * RAD);
    v[2] = sinf(p.dec * RAD);
}

/* Out of the Earth's shadow, taken as a cylinder. */
static bool lit(const sky_eci_t *e, const float sun[3])
{
    const float along = e->x * sun[0] + e->y * sun[1] + e->z * sun[2];
    const float r2 = e->x * e->x + e->y * e->y + e->z * e->z;
    return along > 0 || r2 - along * along > 6378.137f * 6378.137f;
}

bool sky_sat_lit(const sky_eci_t *e, double t)
{
    float sun[3];
    sunwards(t, sun);
    return lit(e, sun);
}

/* --------------------------------------------------------------- the passes */

static float alt_at(const sky_sat_t *s, const sky_place_t *at, double t)
{
    sky_eci_t e;
    return sky_sat_at(s, t, &e) ? sky_look(&e, t, at).alt : -90;
}

/* Between a time under the horizon and one over it, to a tenth of a second. */
static double horizon(const sky_sat_t *s, const sky_place_t *at, double under, double over)
{
    while (fabs(over - under) > 0.1) {
        const double m = (under + over) / 2;
        if (alt_at(s, at, m) > 0) {
            over = m;
        } else {
            under = m;
        }
    }
    return over;
}

static double highest(const sky_sat_t *s, const sky_place_t *at, double a, double b)
{
    while (b - a > 0.5) {
        const double x = a + (b - a) * 0.45;
        const double y = a + (b - a) * 0.55;
        if (alt_at(s, at, x) < alt_at(s, at, y)) {
            a = x;
        } else {
            b = y;
        }
    }
    return (a + b) / 2;
}

/* The longest stretch of the pass it is seen in. */
static void eye(const sky_sat_t *s, const sky_place_t *at, sky_pass_t *p)
{
    static const sky_target_t SUN = {SKY_SUN, 0, 0};
    const float s0 = sky_hz(&SUN, p->rise, at).alt;
    const float s1 = sky_hz(&SUN, p->set, at).alt;
    if (p->alt < SKY_SEEN_MIN || (s0 > SKY_SEEN_SUN && s1 > SKY_SEEN_SUN)) {
        return;
    }
    float sun_at[3];
    sunwards(p->top, sun_at);
    const double step = p->set - p->rise > 1800 ? 20 : 10;
    double from = 0;
    float best = -90;
    double best_t = 0;
    for (double t = p->rise;; t += step) {
        sky_eci_t e;
        const float sun = s0 + (s1 - s0) * (float)((t - p->rise) / (p->set - p->rise));
        bool seen = t < p->set && sun < SKY_SEEN_SUN && sky_sat_at(s, t, &e);
        if (seen) {
            const float alt = sky_look(&e, t, at).alt;
            seen = alt >= SKY_SEEN_MIN && lit(&e, sun_at);
            if (seen && from <= 0) {
                from = t;
                best = -90;
            }
            if (seen && alt > best) {
                best = alt;
                best_t = t;
            }
        }
        if (!seen && from > 0) {
            if (t - step - from > p->to - p->from || !p->seen) {
                p->seen = true;
                p->from = from;
                p->to = t - step;
                p->best = p->top > p->from && p->top < p->to ? p->top : best_t;
            }
            from = 0;
        }
        if (t >= p->set) {
            break;
        }
    }
    if (p->seen) {
        const double when[3] = {p->from, p->best, p->to};
        float *const alt[3] = {&p->from_alt, &p->best_alt, &p->to_alt};
        float *const az[3] = {&p->from_az, &p->best_az, &p->to_az};
        for (int i = 0; i < 3; i++) {
            sky_eci_t e;
            if (!sky_sat_at(s, when[i], &e)) {
                continue;
            }
            const sky_look_t l = sky_look(&e, when[i], at);
            *alt[i] = l.alt;
            *az[i] = l.az;
        }
    }
}

/* It is over the horizon at t. */
static void whole_pass(const sky_sat_t *s, const sky_place_t *at, double t, sky_pass_t *p)
{
    enum { LONGEST = 240 }; /* minutes; the lowest take six and the highest two hours */
    memset(p, 0, sizeof *p);
    double a = t;
    double b = t;
    for (int i = 0; i < LONGEST && alt_at(s, at, a) > 0; i++) {
        a -= 60;
    }
    for (int i = 0; i < LONGEST && alt_at(s, at, b) > 0; i++) {
        b += 60;
    }
    p->rise = horizon(s, at, a, t);
    p->set = horizon(s, at, b, t);
    p->top = highest(s, at, p->rise, p->set);
    sky_eci_t e;
    if (sky_sat_at(s, p->top, &e)) {
        const sky_look_t l = sky_look(&e, p->top, at);
        p->alt = l.alt;
        p->az = l.az;
        p->km = l.km;
    }
    if (sky_sat_at(s, p->rise, &e)) {
        p->az_rise = sky_look(&e, p->rise, at).az;
    }
    if (sky_sat_at(s, p->set, &e)) {
        p->az_set = sky_look(&e, p->set, at).az;
    }
}

static float angle(float x, float y, float z, const float v[3])
{
    const float c = x * v[0] + y * v[1] + z * v[2];
    const float r2 = x * x + y * y + z * z - c * c;
    return atan2f(r2 > 0 ? sqrtf(r2) : 0, c) * DEG;
}

sky_pass_step_t sky_pass_next(const sky_sat_t *s, const sky_place_t *at, double *t, double end, float min, int tries,
    sky_pass_t *out)
{
    while (*t < end) {
        if (tries-- <= 0) {
            return SKY_PASS_MORE;
        }
        sky_eci_t e;
        if (!sky_sat_at(s, *t, &e)) {
            return SKY_PASS_END;
        }
        if (sky_look(&e, *t, at).alt > 0) {
            whole_pass(s, at, *t, out);
            *t = out->set + 60;
            if (out->alt >= min && out->rise < end) {
                eye(s, at, out);
                return SKY_PASS_FOUND;
            }
            continue;
        }
        /* It cannot be up before it has come this near, nor before the ground
         * has turned this near to the plane it moves in. */
        float v[3];
        vertical(*t, at, v);
        const float along = (angle(e.x, e.y, e.z, v) - s->reach) / s->rate;
        const float aside = (fabsf(90 - angle(e.normal[0], e.normal[1], e.normal[2], v)) - s->reach) / 0.0044f;
        const float wait = along > aside ? along : aside;
        *t += wait > 20 ? (double)wait : 20;
    }
    return SKY_PASS_END;
}
