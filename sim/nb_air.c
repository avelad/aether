/* The made-up NB-IoT base station (nb_air.h). */
#include "nb_air.h"

#include <complex.h>
#include <math.h>
#include <string.h>

typedef float complex fc;
#define TAU 6.283185307179586

static float turn(double x) /* a fraction of a turn, radians */
{
    return (float)((x - floor(x)) * TAU);
}
static fc unit(double x)
{
    const float a = turn(x);
    return cosf(a) + I * sinf(a);
}

/* ---- 36.211 7.2 ---- */

static void scrambling(uint32_t init, uint8_t *c, int n)
{
    static _Thread_local uint8_t x1[1600 + 1700 + 31];
    static _Thread_local uint8_t x2[1600 + 1700 + 31];
    memset(x1, 0, 31);
    x1[0] = 1;
    for (int i = 0; i < 31; i++) {
        x2[i] = init >> i & 1;
    }
    for (int i = 0; i < 1600 + n; i++) {
        x1[i + 31] = x1[i + 3] ^ x1[i];
        x2[i + 31] = x2[i + 3] ^ x2[i + 2] ^ x2[i + 1] ^ x2[i];
    }
    for (int i = 0; i < n; i++) {
        c[i] = x1[1600 + i] ^ x2[1600 + i];
    }
}

/* ---- 36.212 5.1 ---- */

static uint32_t remainder_of(const uint8_t *b, int n, uint32_t poly, int len)
{
    uint32_t r = 0;
    for (int i = 0; i < n + len; i++) {
        const uint32_t in = i < n ? b[i] : 0;
        const uint32_t out = r >> (len - 1) & 1;
        r = (r << 1 | in) & (uint32_t)((1ull << len) - 1);
        r ^= out ? poly : 0;
    }
    return r;
}
/* k bits, check included, to e: tail-biting code, interleaver, repeats. */
static void encode(const uint8_t *b, int k, uint8_t *e, int len)
{
    static const uint8_t COLUMN[32] = {1, 17, 9, 25, 5, 21, 13, 29, 3, 19, 11, 27, 7, 23, 15, 31, 0, 16, 8, 24, 4,
        20, 12, 28, 2, 18, 10, 26, 6, 22, 14, 30};
    static const uint8_t TAPS[3][7] = {{1, 0, 1, 1, 0, 1, 1}, {1, 1, 1, 1, 0, 0, 1}, {1, 1, 1, 0, 1, 0, 1}};
    uint8_t w[3 * 720];
    int n = 0;
    const int rows = (k + 31) / 32;
    const int empty = rows * 32 - k;
    for (int s = 0; s < 3; s++) {
        for (int c = 0; c < 32; c++) {
            for (int r = 0; r < rows; r++) {
                const int i = r * 32 + COLUMN[c] - empty;
                if (i < 0) {
                    continue;
                }
                uint8_t v = 0;
                for (int d = 0; d < 7; d++) {
                    v ^= TAPS[s][d] & b[(i - d + k) % k];
                }
                w[n++] = v;
            }
        }
    }
    for (int i = 0; i < len; i++) {
        e[i] = w[i % n];
    }
}

/* ---- the messages ---- */

static void bits_of(const nb_air_msg_t *m, uint8_t *b)
{
    for (int i = 0; i < m->bits; i++) {
        b[i] = m->b[i / 8] >> (7 - i % 8) & 1;
    }
    const uint32_t r = remainder_of(b, m->bits, 0x864CFB, 24);
    for (int i = 0; i < 24; i++) {
        b[m->bits + i] = r >> (23 - i) & 1;
    }
}
void nb_air_hex(nb_air_msg_t *m, int bits, const char *hex)
{
    memset(m, 0, sizeof *m);
    m->bits = bits;
    for (int i = 0; hex[i] && i / 2 < (int)sizeof m->b; i++) {
        const int v = hex[i] <= '9' ? hex[i] - '0' : hex[i] - 'a' + 10;
        m->b[i / 2] |= (uint8_t)(i & 1 ? v : v << 4);
    }
}
static void put(nb_air_msg_t *m, int *at, uint32_t v, int n)
{
    while (n--) {
        m->b[*at / 8] |= (uint8_t)((v >> n & 1) << (7 - *at % 8));
        ++*at;
    }
}
void nb_air_sib1(nb_air_cell_t *c, int mcc, int mnc, int tac, uint32_t cell, bool barred, int count, int period)
{
    nb_air_msg_t *m = &c->name;
    int at = 0;
    memset(m, 0, sizeof *m);
    static const uint16_t SIZE[4] = {208, 328, 440, 680};
    m->bits = SIZE[c->sib1 / 3];
    put(m, &at, 1, 2); /* c1, SIB1 */
    put(m, &at, 0, 10); /* nothing optional */
    put(m, &at, 5, 8);
    put(m, &at, 0, 3); /* one network */
    put(m, &at, 1, 1);
    put(m, &at, 1, 1);
    put(m, &at, (uint32_t)(mcc / 100 << 8 | mcc / 10 % 10 << 4 | mcc % 10), 12);
    put(m, &at, 0, 1);
    put(m, &at, (uint32_t)(mnc / 10 << 4 | mnc % 10), 8);
    put(m, &at, 1, 1);
    put(m, &at, (uint32_t)tac, 16);
    put(m, &at, cell, 28);
    put(m, &at, !barred, 1);
    put(m, &at, 0, 1);
    put(m, &at, 0, 6);
    put(m, &at, 0, 5);
    put(m, &at, 20 - 1, 8);
    put(m, &at, (uint32_t)count - 1, 3);
    c->window = 16;
    c->offset = 0;
    c->count = count;
    for (int i = 0; i < count; i++) {
        put(m, &at, (uint32_t)period, 3);
        put(m, &at, 1, 2);
        put(m, &at, 1, 5);
        put(m, &at, i ? 2 : 0, 3);
        put(m, &at, i ? 1 : 5, 3);
        c->si[i].period = 64 << period;
        c->si[i].every = 4;
    }
    put(m, &at, 0, 3);
}

/* ---- one subframe's elements ---- */

typedef struct {
    fc a[14][12]; /* both antennas', added up as they come */
} grid_t;

/* The two antennas come with these turns: together they never cancel in all. */
static fc path(int port, int k)
{
    return port ? 0.8f * unit(0.3 + 0.004 * k) : unit(0.05 - 0.002 * k);
}
static bool is_nrs(const nb_air_cell_t *c, int l, int k)
{
    const int in = l % 7;
    if (in < 5) {
        return false;
    }
    for (int p = 0; p < c->ports; p++) {
        const int v = (in == 5) == (p == 0) ? 0 : 3;
        if (k % 6 == (v + c->pci) % 6) {
            return true;
        }
    }
    return false;
}
/* 4G's own pilots, from `ports` antennas (36.211 6.10.1.2). */
static bool is_crs(const nb_air_cell_t *c, int l, int k, int ports)
{
    const int in = l % 7;
    if (in == 0 || in == 4) {
        return ports > 1 ? (k + 12 - c->pci % 6) % 3 == 0 : (k + 12 - c->pci % 6) % 6 == (in == 0 ? 0 : 3);
    }
    return in == 1 && ports == 4 && (k + 12 - c->pci % 6) % 3 == 0;
}
static fc qpsk(int a, int b)
{
    return ((a ? -1.f : 1.f) + (b ? -1.f : 1.f) * I) * (float)M_SQRT1_2;
}
/* Symbols s into the elements left of those from `first` on, from one or two
 * antennas (36.211 6.3.3 and 6.3.4): how many it took. turned: by the MIB's
 * quarter turns, one an element, or NULL. */
static int map(const nb_air_cell_t *c, grid_t *g, int first, int crs, int nrs_ports, const fc *s, const fc *turned)
{
    nb_air_cell_t as = *c;
    as.ports = nrs_ports;
    int n = 0;
    int l0 = 0;
    int k0 = 0;
    for (int l = first; l < 14; l++) {
        for (int k = 0; k < 12; k++) {
            if (is_nrs(&as, l, k) || (crs && is_crs(c, l, k, crs))) {
                continue;
            }
            const fc r = turned ? turned[n] : 1;
            if (c->ports == 1) {
                g->a[l][k] = s[n] * r * path(0, k);
            } else if (!(n & 1)) {
                l0 = l;
                k0 = k;
            } else {
                const fc a = s[n - 1];
                const fc b = s[n];
                const fc r0 = turned ? turned[n - 1] : 1;
                const float h = (float)M_SQRT1_2;
                g->a[l0][k0] = h * r0 * (a * path(0, k0) - conjf(b) * path(1, k0));
                g->a[l][k] = h * r * (b * path(0, k) + conjf(a) * path(1, k));
            }
            n++;
        }
    }
    return n;
}
static int count_of(const nb_air_cell_t *c, int first, int crs, int nrs_ports)
{
    nb_air_cell_t as = *c;
    as.ports = nrs_ports;
    int n = 0;
    for (int l = first; l < 14; l++) {
        for (int k = 0; k < 12; k++) {
            n += !is_nrs(&as, l, k) && !(crs && is_crs(c, l, k, crs));
        }
    }
    return n;
}
static void npss(grid_t *g)
{
    static const int8_t S[11] = {1, 1, 1, 1, -1, -1, 1, 1, 1, -1, 1};
    for (int l = 3; l < 14; l++) {
        for (int n = 0; n < 11; n++) {
            g->a[l][n] = S[l - 3] * unit(-5.0 * n * (n + 1) / 22) * path(0, 0);
        }
        g->a[l][11] = 0;
    }
}
static void nsss(const nb_air_cell_t *c, int frame, grid_t *g)
{
    /* The rows of table 10.2.7.2.1-1 are those of the Hadamard matrix. */
    static const int ROW[4] = {0, 31, 63, 127};
    const int u = c->pci % 126 + 3;
    for (int n = 0; n < 132; n++) {
        const int m = n % 131;
        const float b = __builtin_popcount((unsigned)(n % 128 & ROW[c->pci / 126])) & 1 ? -1 : 1;
        g->a[3 + n / 12][n % 12] =
            b * unit(-0.25 * (frame / 2 % 4) * n) * unit(-(double)u * m * (m + 1) / 262) * path(0, 0);
    }
}
static void npbch(const nb_air_cell_t *c, int frame, grid_t *g)
{
    uint8_t b[50] = {0};
    const int sfn = frame % 1024;
    int at = 0;
#define PUT(v, n) \
    for (int i_ = (n) - 1; i_ >= 0; i_--) { \
        b[at++] = (uint8_t)((v) >> i_ & 1); \
    }
    PUT(sfn >> 6, 4)
    PUT(frame / 1024 % 4, 2)
    PUT(c->sib1, 4)
    PUT(9, 5)
    PUT(0, 1)
    PUT(c->place, 2)
    const int raster = (c->raster + 7500) / 5000;
    switch (c->place) {
    case 1:
        PUT(0, 1) /* as many 4G antennas as its own */
        PUT(raster, 2)
        PUT(0, 2)
        break;
    case 2:
        PUT(raster, 2)
        PUT(0, 3)
        break;
    default:
        PUT(0, 5)
        break;
    }
    const uint32_t check = remainder_of(b, 34, 0x1021, 16) ^ (c->ports == 2 ? 0xffffu : 0);
    at = 34;
    PUT(check, 16)
#undef PUT
    static _Thread_local uint8_t e[1600];
    static _Thread_local uint8_t scr[1600];
    encode(b, 50, e, 1600);
    scrambling((uint32_t)c->pci, scr, 1600);
    const int part = sfn % 64 / 8;
    fc s[100];
    fc turns[100];
    uint8_t t[200];
    const uint32_t f = (uint32_t)frame % 8 + 1;
    scrambling(((uint32_t)(c->pci + 1) * f * f * f * 512 + (uint32_t)c->pci) & 0x7fffffff, t, 200);
    for (int i = 0; i < 100; i++) {
        const int j = 200 * part + 2 * i;
        s[i] = qpsk(e[j] ^ scr[j], e[j + 1] ^ scr[j + 1]);
        turns[i] = t[2 * i] ? (t[2 * i + 1] ? -I : I) : (t[2 * i + 1] ? -1.f : 1.f);
    }
    map(c, g, 3, 4, 2, s, c->r13 ? NULL : turns);
}
/* Subframe `part` of a block that began in subframe `sub0` of frame `frame0`. */
static void npdsch(const nb_air_cell_t *c, const nb_air_msg_t *m, int part, int subs, int frame0, int sub0,
    int first, grid_t *g)
{
    const int crs = c->place < 2 ? c->ports : 0;
    const int n = count_of(c, first, crs, c->ports);
    static _Thread_local uint8_t b[704];
    static _Thread_local uint8_t e[8 * 336];
    static _Thread_local uint8_t scr[8 * 336];
    bits_of(m, b);
    encode(b, m->bits + 24, e, 2 * n * subs);
    const uint32_t nf = (uint32_t)frame0 % 1024;
    const uint32_t init = c->r13 ? 0xffffu * 16384 + nf % 2 * 8192 + (uint32_t)sub0 * 512 + (uint32_t)c->pci
                                 : 0xffffu * 32768 + (uint32_t)(c->pci + 1) * (nf % 61 + 1);
    static _Thread_local uint8_t x1[1600 + 8 * 336 + 31];
    static _Thread_local uint8_t x2[1600 + 8 * 336 + 31];
    memset(x1, 0, 31);
    x1[0] = 1;
    for (int i = 0; i < 31; i++) {
        x2[i] = (init & 0x7fffffff) >> i & 1;
    }
    for (int i = 0; i < 1600 + 2 * n * subs; i++) {
        x1[i + 31] = x1[i + 3] ^ x1[i];
        x2[i + 31] = x2[i + 3] ^ x2[i + 2] ^ x2[i + 1] ^ x2[i];
    }
    for (int i = 0; i < 2 * n * subs; i++) {
        scr[i] = x1[1600 + i] ^ x2[1600 + i];
    }
    fc s[168];
    for (int i = 0; i < n; i++) {
        const int j = 2 * n * part + 2 * i;
        s[i] = qpsk(e[j] ^ scr[j], e[j + 1] ^ scr[j + 1]);
    }
    map(c, g, first, crs, c->ports, s, NULL);
}

/* The place of a frame among SIB1's repeats, or -1 (36.213 16.4.1.3). */
static int sib1_part(const nb_air_cell_t *c, int frame)
{
    static const int REPEATS[3] = {4, 8, 16};
    const int n = REPEATS[c->sib1 % 3];
    const int start = n == 16 ? c->pci % 2 : c->pci % (n == 8 ? 2 : 4) * 16;
    for (int r = 0; r < n; r++) {
        const int d = (frame % 256 + 256 - start - r * 256 / n) % 256;
        if (d < 16 && d % 2 == 0) {
            return d / 2;
        }
    }
    return -1;
}
static bool carries(const nb_air_cell_t *c, int frame, int sub)
{
    return sub != 0 && sub != 5 && !(sub == 9 && frame % 2 == 0) && !(sub == 4 && sib1_part(c, frame) >= 0) &&
           !(c->blocked >> sub & 1);
}
/* Which subframe of which block it is, walking on from each repeat's start. */
static bool si_part(const nb_air_cell_t *c, int which, int frame, int sub, int *part, int *frame0, int *sub0)
{
    const int subs = c->si[which].m.bits <= 120 ? 2 : 8;
    for (int back = 0; back < 3; back++) {
        const int f = frame - back;
        const int in = f - c->offset - which * c->window;
        const int at = ((in % c->si[which].period) + c->si[which].period) % c->si[which].period;
        if (at >= c->window || at % c->si[which].every) {
            continue;
        }
        int n = -1;
        *sub0 = -1;
        for (int k = 0; k <= back * 10 + sub; k++) {
            if (carries(c, f + k / 10, k % 10)) {
                n++;
                *sub0 = *sub0 < 0 ? k % 10 : *sub0;
            }
        }
        if (n >= 0 && n < subs && carries(c, frame, sub)) {
            *part = n;
            *frame0 = f;
            return true;
        }
    }
    return false;
}
static void subframe(const nb_air_cell_t *c, int frame, int sub, grid_t *g)
{
    memset(g, 0, sizeof *g);
    const int first = c->place < 2 ? 3 : 0;
    if (sub == 5) {
        npss(g);
        return;
    }
    if (sub == 9 && frame % 2 == 0) {
        nsss(c, frame, g);
        return;
    }
    if (sub == 0) {
        npbch(c, frame, g);
    } else {
        int part = sub == 4 ? sib1_part(c, frame) : -1;
        int frame0 = frame - 2 * part;
        int sub0 = 4;
        if (part >= 0) {
            npdsch(c, &c->name, part, 8, frame0, sub0, first, g);
        } else {
            bool mine = false;
            for (int i = 0; i < c->count && !mine; i++) {
                if (si_part(c, i, frame, sub, &part, &frame0, &sub0)) {
                    npdsch(c, &c->si[i].m, part, c->si[i].m.bits <= 120 ? 2 : 8, frame0, sub0,
                        c->place < 2 ? c->control : 0, g);
                    mine = true;
                }
            }
            if (!mine) { /* somebody's */
                fc s[168];
                uint32_t x = (uint32_t)(frame * 10 + sub) * 2654435761u + (uint32_t)c->pci;
                for (int i = 0; i < 168; i++) {
                    x = x * 1664525u + 1013904223u;
                    s[i] = qpsk(x >> 30 & 1, x >> 31 & 1);
                }
                map(c, g, first, c->place < 2 ? c->ports : 0, c->ports, s, NULL);
            }
        }
    }
    /* Its pilots (36.211 10.2.6). */
    for (int j = 0; j < 4; j++) {
        const int l = 5 + j % 2;
        const int ns = 2 * sub + j / 2;
        uint8_t r[440];
        scrambling(1024u * (uint32_t)(7 * (ns + 1) + l + 1) * (2u * (uint32_t)c->pci + 1) + 2u * (uint32_t)c->pci + 1, r, 440);
        for (int p = 0; p < c->ports; p++) {
            const int v = (l == 5) == (p == 0) ? 0 : 3;
            for (int m = 0; m < 2; m++) {
                const int k = 6 * m + (v + c->pci) % 6;
                g->a[l + j / 2 * 7][k] = qpsk(r[2 * (109 + m)], r[2 * (109 + m) + 1]) * path(p, k);
            }
        }
    }
}

/* ---- on the air ---- */

static float rough(uint32_t *seed)
{
    *seed = *seed * 1664525u + 1013904223u;
    return (float)*seed / 4294967296.f - 0.5f;
}
/* Three of them are near enough a bell. */
static float bell(uint32_t *seed)
{
    return 2 * (rough(seed) + rough(seed) + rough(seed));
}
static void add(const nb_air_cell_t *c, uint32_t khz, int64_t at, float complex *out, size_t pairs)
{
    grid_t g;
    int64_t have = -1;
    const double off = ((double)c->khz - khz) * 1e3 + c->raster + c->ppm * 1e-3 * khz;
    int symbol = -1;
    fc step[12];
    fc now[12];
    for (size_t i = 0; i < pairs; i++) {
        const double mine = (double)(at + (int64_t)i) / NB_AIR_RATE;
        const double t = mine * (1 + c->ppm * 1e-6) + c->ahead;
        const int64_t ms = (int64_t)floor(t * 1e3);
        const double in = (t * 1e3 - (double)ms) * 1920; /* in 1/1.92 MHz */
        if (ms != have) {
            subframe(c, (int)((c->frame + ms / 10) % 4096), (int)(ms % 10), &g);
            have = ms;
            symbol = -1;
        }
        const double half = in >= 960 ? in - 960 : in;
        int l = half < 138 ? 0 : 1 + (int)((half - 138) / 137);
        l = l > 6 ? 6 : l;
        const double body = half - (l ? 138 + 137 * (l - 1) + 9 : 10);
        l += in >= 960 ? 7 : 0;
        if (l != symbol) {
            symbol = l;
            for (int k = 0; k < 12; k++) {
                const double f = (k - 5.5) * 15000;
                now[k] = g.a[l][k] * unit(f * body / 1.92e6);
                step[k] = unit(f / NB_AIR_RATE);
            }
        }
        fc v = 0;
        for (int k = 0; k < 12; k++) {
            v += now[k];
            now[k] *= step[k];
        }
        out[i] += c->amplitude * 0.289f * v * unit(off * mine);
    }
}
void nb_air_read(const nb_air_cell_t *cells, int n, uint32_t khz, int64_t at, float noise, uint32_t *seed,
    int8_t *iq, size_t pairs)
{
    enum {
        PART = 512
    };
    while (pairs) {
        float complex v[PART] = {0};
        const size_t k = pairs < PART ? pairs : PART;
        for (int c = 0; c < n; c++) {
            const int d = (int)cells[c].khz - (int)khz;
            if (d >= -30 && d <= 30) { /* what the chip's filter leaves whole */
                add(&cells[c], khz, at, v, k);
            }
        }
        for (size_t i = 0; i < k; i++) {
            const float re = crealf(v[i]) + noise * bell(seed) + (float)iq[2 * i];
            const float im = cimagf(v[i]) + noise * bell(seed) + (float)iq[2 * i + 1];
            iq[2 * i] = (int8_t)fmaxf(-128, fminf(127, roundf(re)));
            iq[2 * i + 1] = (int8_t)fmaxf(-128, fminf(127, roundf(im)));
        }
        iq += 2 * k;
        at += (int64_t)k;
        pairs -= k;
    }
}
float nb_air_dbm(const nb_air_cell_t *cells, int n, uint32_t khz, float floor_dbm)
{
    for (int c = 0; c < n; c++) {
        if (cells[c].khz == khz && cells[c].dbm > floor_dbm) {
            floor_dbm = cells[c].dbm;
        }
    }
    return floor_dbm;
}
