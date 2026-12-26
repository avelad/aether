#include "dect_air.h"

#include <math.h>
#include <string.h>

static void put(uint64_t *w, int first_a, int last_a, uint64_t v)
{
    /* Bit a8 is the tail's first, a47 its last; the highest goes first. */
    for (int a = last_a; a >= first_a; a--, v >>= 1) {
        *w |= (v & 1) << (47 - a);
    }
}
uint64_t air_system(int slot, int carrier, uint32_t carriers)
{
    uint64_t w = 0;
    put(&w, 11, 11, slot >= 12);
    put(&w, 12, 15, (uint64_t)(slot % 12));
    for (int c = 0; c < 10; c++) {
        put(&w, 22 + c, 22 + c, carriers >> c & 1);
    }
    put(&w, 34, 39, (uint64_t)carrier);
    put(&w, 42, 47, (uint64_t)(carrier + 3) % 10);
    return w;
}
uint64_t air_abilities(uint32_t higher)
{
    uint64_t w = 0;
    put(&w, 8, 11, 3);
    put(&w, 12, 31, 0x12345);
    put(&w, 32, 47, higher);
    return w;
}
uint64_t air_multiframe(uint32_t number)
{
    uint64_t w = 0;
    put(&w, 8, 11, 6);
    put(&w, 24, 47, number);
    return w;
}

void air_a_field(int kind, uint64_t tail, uint8_t a[8])
{
    uint8_t bit[64] = {0};
    for (int i = 0; i < 3; i++) {
        bit[i] = (uint8_t)(kind >> (2 - i) & 1);
    }
    for (int i = 0; i < 40; i++) {
        bit[8 + i] = (uint8_t)(tail >> (39 - i) & 1);
    }
    /* x^16 + x^10 + x^8 + x^7 + x^3 + 1 into the bits followed by zeros */
    static const uint8_t G[17] = {1, 0, 0, 0, 0, 0, 1, 0, 1, 1, 0, 0, 0, 1, 0, 0, 1};
    uint8_t d[64];
    memcpy(d, bit, sizeof d);
    for (int i = 0; i < 48; i++) {
        for (int k = 0; k < 17 && d[i]; k++) {
            if (k) {
                d[i + k] ^= G[k];
            }
        }
    }
    memcpy(bit + 48, d + 48, 16);
    bit[63] ^= 1;
    memset(a, 0, 8);
    for (int i = 0; i < 64; i++) {
        a[i / 8] |= (uint8_t)(bit[i] << (7 - i % 8));
    }
}

/* The Gaussian filter's answer to a bit's edge, BT = 0.5; t in bits. */
static double edge(double t)
{
    return .5 * erf(t * 3.14159265358979 * .5 * sqrt(2 / log(2)));
}
void air_slot(float *iq, int n, double rate, double at, double hz, double gain, bool handset,
    const uint8_t a[8])
{
    enum { BITS = 32 + 64 + 324 };
    static double level[BITS + 2];
    const uint32_t s = handset ? 0x55551675u : 0xaaaae98au;
    uint32_t salt = a[1] * 77u + a[5];
    level[0] = level[BITS + 1] = 0; /* no bit: the carrier itself */
    for (int i = 0; i < BITS; i++) {
        int b;
        if (i < 32) {
            b = s >> (31 - i) & 1;
        } else if (i < 96) {
            b = a[(i - 32) / 8] >> (7 - i % 8) & 1;
        } else {
            salt = salt * 1664525 + 1013904223;
            b = salt >> 31;
        }
        level[i + 1] = b ? 1 : -1;
    }
    const double sps = rate / 1152000;
    double phase = .7;
    for (int i = (int)ceil(at); i < at + BITS * sps; i++) {
        const double t = (i - at) / sps; /* in bits */
        const int k = (int)t;
        double f = 0;
        for (int j = k - 2; j <= k + 2; j++) {
            if (j >= 0 && j < BITS) {
                f += level[j + 1] * (edge(t - j) - edge(t - j - 1));
            }
        }
        phase += 2 * 3.14159265358979 * (288000 * f + hz) / rate;
        if (i >= 0 && i < n) {
            iq[2 * i] += (float)(gain * cos(phase));
            iq[2 * i + 1] += (float)(gain * sin(phase));
        }
    }
}
