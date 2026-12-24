#include "drones_air.h"

#include <math.h>
#include <string.h>

/* ---- the channel code: TS 36.212 5.1, one block size ---- */

static uint32_t crc24a(const uint8_t *p, int n)
{
    uint32_t r = 0;
    for (int i = 0; i < 8 * n; i++) {
        const uint32_t bit = p[i / 8] >> (7 - i % 8) & 1;
        const uint32_t top = r >> 23 & 1;
        r = r << 1 & 0xffffff;
        if (top ^ bit) {
            r ^= 0x864cfb;
        }
    }
    return r;
}
/* One constituent encoder: parity of 1408 bits, then its three tail pairs. */
static void encoder(const uint8_t *u, uint8_t *z, uint8_t tx[3], uint8_t tz[3])
{
    int a = 0;
    int b = 0;
    int c = 0;
    for (int i = 0; i < 1408 + 3; i++) {
        const int in = i < 1408 ? u[i] : b ^ c;
        const int fb = in ^ b ^ c;
        const int out = fb ^ a ^ c;
        if (i < 1408) {
            z[i] = (uint8_t)out;
        } else {
            tx[i - 1408] = (uint8_t)in;
            tz[i - 1408] = (uint8_t)out;
        }
        c = b;
        b = a;
        a = fb;
    }
}
void air_code(const uint8_t block[AIR_BLOCK], uint8_t bits[AIR_CODED])
{
    enum { K = 1408, D = 1412, R = 45, KP = 1440 };
    uint8_t bytes[176];
    uint8_t u[K];
    uint8_t v[K];
    uint8_t d[3][D];
    uint8_t x1[3];
    uint8_t z1[3];
    uint8_t x2[3];
    uint8_t z2[3];
    memcpy(bytes, block, AIR_BLOCK);
    const uint32_t crc = crc24a(block, AIR_BLOCK);
    bytes[173] = (uint8_t)(crc >> 16);
    bytes[174] = (uint8_t)(crc >> 8);
    bytes[175] = (uint8_t)crc;
    for (int i = 0; i < K; i++) {
        u[i] = bytes[i / 8] >> (7 - i % 8) & 1;
    }
    for (int64_t i = 0; i < K; i++) {
        v[i] = u[(43 * i + 88 * i * i) % K];
    }
    memcpy(d[0], u, K);
    encoder(u, d[1], x1, z1);
    encoder(v, d[2], x2, z2);
    const uint8_t tail[3][4] = {
        {x1[0], z1[1], x2[0], z2[1]}, {z1[0], x1[2], z2[0], x2[2]}, {x1[1], z1[2], x2[1], z2[2]}};
    for (int s = 0; s < 3; s++) {
        memcpy(d[s] + K, tail[s], 4);
    }
    /* Sub-block interleavers: rows written, columns read in reversed-bit
     * order; 28 places at the start hold nothing (2). */
    static uint8_t w[3 * KP];
    for (int k = 0; k < KP; k++) {
        int col = 0;
        for (int i = 0; i < 5; i++) {
            col |= (k / R >> i & 1) << (4 - i);
        }
        const int at = k % R * 32 + col;
        const int at2 = (at + 1) % KP;
        w[k] = at < 28 ? 2 : d[0][at - 28];
        w[KP + 2 * k] = at < 28 ? 2 : d[1][at - 28];
        w[KP + 2 * k + 1] = at2 < 28 ? 2 : d[2][at2 - 28];
    }
    int n = 0;
    for (int j = 2 * R; n < AIR_CODED; j++) {
        if (w[j % (3 * KP)] != 2) {
            bits[n++] = w[j % (3 * KP)];
        }
    }
    static uint8_t a[1600 + AIR_CODED + 31];
    static uint8_t b[1600 + AIR_CODED + 31];
    memset(a, 0, 31);
    a[0] = 1;
    for (int i = 0; i < 31; i++) {
        b[i] = 0x12345678u >> i & 1;
    }
    for (int i = 0; i < 1600 + AIR_CODED; i++) {
        a[i + 31] = a[i + 3] ^ a[i];
        b[i + 31] = b[i + 3] ^ b[i + 2] ^ b[i + 1] ^ b[i];
        if (i >= 1600) {
            bits[i - 1600] ^= a[i] ^ b[i];
        }
    }
}

/* ---- the waveform ---- */

static const double PI = 3.14159265358979323846;

void air_frame(const uint8_t block[AIR_BLOCK], bool nine, air_frame_t *f)
{
    uint8_t bits[AIR_CODED];
    air_code(block, bits);
    f->nine = nine;
    int n = 0;
    for (int l = 0; l < 9; l++) {
        for (int m = 0; m < 600; m++) {
            double *r = &f->cr[l * 600 + m];
            double *i = &f->ci[l * 600 + m];
            const int k = m < 300 ? m : m - 600;
            if (l == 3 || l == 5) { /* the references: roots 600 and 147 over 601 */
                const double p = -PI * (l == 3 ? 600 : 147) * k * (k + 1) / 601;
                *r = cos(p);
                *i = sin(p);
            } else if (l == 0) { /* carries nothing anyone reads */
                *r = m % 3 ? .70710678 : -.70710678;
                *i = m % 7 ? .70710678 : -.70710678;
            } else {
                *r = bits[n++] ? -.70710678 : .70710678;
                *i = bits[n++] ? -.70710678 : .70710678;
            }
        }
    }
}

static void add(const air_frame_t *f, float *iq, int n, double at, double hz, double gain)
{
    /* Prefixes and symbols in seconds; the eight start at 0. */
    double from = f->nine ? -(1024 + 80) / 15.36e6 : 0;
    for (int l = f->nine ? 0 : 1; l < 9; l++) {
        const int prefix = l == 0 || l == 8 || (l == 1 && !f->nine) ? 80 : 72;
        const double body = from + prefix / 15.36e6;
        const double to = body + 1024 / 15.36e6;
        for (int i = (int)ceil(at + from * 16e6); i < at + to * 16e6; i++) {
            if (i < 0 || i >= n) {
                continue;
            }
            const double t = (i - at) / 16e6;
            const double w = 2 * PI * 15e3 * (t - body);
            double cr = cos(-300 * w);
            double ci = sin(-300 * w);
            const double sr = cos(w);
            const double si = sin(w);
            double re = 0;
            double im = 0;
            for (int m = 0; m < 601; m++) {
                if (m != 300) {
                    const int q = l * 600 + m - (m > 300);
                    re += f->cr[q] * cr - f->ci[q] * ci;
                    im += f->cr[q] * ci + f->ci[q] * cr;
                }
                const double x = cr * sr - ci * si;
                ci = cr * si + ci * sr;
                cr = x;
            }
            const double p = 2 * PI * hz * t;
            const double g = gain / sqrt(600);
            iq[2 * i] += (float)(g * (re * cos(p) - im * sin(p)));
            iq[2 * i + 1] += (float)(g * (re * sin(p) + im * cos(p)));
        }
        from = to;
    }
}
void air_add(const air_frame_t *f, float *iq, int n, double at, double hz, double gain, bool echo)
{
    add(f, iq, n, at, hz, gain);
    if (echo) {
        add(f, iq, n, at + 7.3, hz, .5 * gain); /* 0.46 us, 6 dB down */
    }
}

void air_link(float *iq, int n, double at, double hz, double gain, int carriers, double apart, int root)
{
    const double body = 16e6 / apart;
    const double period = body * 1096 / 1024;
    uint32_t salt = 77;
    for (int l = 0; at + l * period < n; l++) {
        const double from = at + l * period;
        const bool zc = root && (l == 0 || l == 3 || l == 10 || l == 16 || l == 23);
        for (int m = 0; m < carriers; m++) {
            double p = -PI * root * fmod((double)m * (m + 1), 2 * carriers) / carriers;
            const double f = (m - (carriers - 1) / 2) * apart + hz;
            if (!zc) {
                salt = salt * 1664525 + 1013904223;
                p = PI / 2 * (salt >> 30);
            }
            if (fabs(f) > 7.9e6) {
                continue; /* the receiver's filter */
            }
            const double w = 2 * PI * f / 16e6;
            const int first = from < 0 ? 0 : (int)ceil(from);
            double cr = cos(p + w * (first - from - period + body));
            double ci = sin(p + w * (first - from - period + body));
            const double sr = cos(w);
            const double si = sin(w);
            for (int i = first; i < n && i < from + period; i++) {
                iq[2 * i] += (float)(gain * cr / sqrt(carriers));
                iq[2 * i + 1] += (float)(gain * ci / sqrt(carriers));
                const double x = cr * sr - ci * si;
                ci = cr * si + ci * sr;
                cr = x;
            }
        }
    }
}

/* ---- messages ---- */

static void put(uint8_t *p, int64_t v, int n)
{
    for (int i = 0; i < n; i++) {
        p[i] = (uint8_t)(v >> (8 * i));
    }
}
static void close_message(uint8_t block[AIR_BLOCK])
{
    uint32_t r = 0x3692;
    const int n = block[0] + 1;
    for (int i = 0; i < 8 * n; i++) {
        const uint32_t bit = (r ^ (block[i / 8] >> (i % 8))) & 1;
        r >>= 1;
        if (bit) {
            r ^= 0x8408;
        }
    }
    put(block + n, r, 2);
}
static int32_t radians(double deg)
{
    return (int32_t)lrint(deg * PI / 180 * 1e7);
}
void air_open(const air_open_t *o, uint8_t block[AIR_BLOCK])
{
    memset(block, 0, AIR_BLOCK);
    uint8_t *p = block + 1;
    block[0] = 88;
    p[0] = 0x10;
    p[1] = 2;
    put(p + 2, 77, 2);
    put(p + 4, o->state, 2);
    memcpy(p + 6, o->serial, strlen(o->serial));
    put(p + 22, radians(o->lon), 4);
    put(p + 26, radians(o->lat), 4);
    put(p + 30, o->altitude_m, 2);
    put(p + 32, o->height_dm, 2);
    put(p + 34, o->north, 2);
    put(p + 36, o->east, 2);
    put(p + 40, 16900, 2);
    put(p + 42, 1650894901980, 8);
    put(p + 50, radians(o->pilot_lat), 4);
    put(p + 54, radians(o->pilot_lon), 4);
    put(p + 58, radians(o->pilot_lon), 4);
    put(p + 62, radians(o->pilot_lat), 4);
    p[66] = (uint8_t)o->product;
    close_message(block);
}
void air_encrypted(bool key, const uint8_t session[4], uint32_t salt, uint8_t block[AIR_BLOCK])
{
    memset(block, 0, AIR_BLOCK);
    uint8_t *p = block + 1;
    block[0] = key ? 170 : 135;
    p[0] = key ? 0x13 : 0x10;
    memcpy(p + 1, key ? "CRYP" : "INFP", 4);
    memcpy(p + 5, session, 4);
    for (int i = 9; i < (key ? 163 : 128); i++) {
        salt = salt * 1664525 + 1013904223;
        p[i] = (uint8_t)(salt >> 24);
    }
    close_message(block);
}
