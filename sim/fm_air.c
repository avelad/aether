/* fm_air.h. */
#include "fm_air.h"

#include <math.h>
#include <string.h>

#define PI2 (2 * 3.14159265358979)

static const uint16_t OFFSET[4] = {0x0FC, 0x198, 0x168, 0x1B4};

/* The check word as the standard's encoder makes it: a shift register fed with
 * the sixteen bits of data. */
uint32_t fm_air_block(uint16_t data, int which)
{
    uint32_t reg = 0;
    for (int i = 15; i >= 0; i--) {
        const uint32_t feed = (reg >> 9 ^ data >> i) & 1;
        reg = (reg << 1) & 0x3FF;
        if (feed) {
            reg ^= 0x1B9; /* x^8 + x^7 + x^5 + x^4 + x^3 + 1 */
        }
    }
    return (uint32_t)data << 10 | (reg ^ OFFSET[which]);
}

static uint16_t two(const char *s, size_t at)
{
    return (uint16_t)((uint8_t)s[at] << 8 | (uint8_t)s[at + 1]);
}

/* Two groups of name to one of text; a changing name turns every 24 groups. */
static void next_group(fm_air_voice_t *v)
{
    const fm_air_station_t *st = v->st;
    const uint32_t g = v->group++;
    const uint16_t common = (uint16_t)(1u << 10 | (uint32_t)st->pty << 5);
    uint16_t b[4] = {st->pi, common, 0xE0CD, 0x2020};
    if (g % 3 == 2 && st->text) {
        char rt[65];
        const size_t n = strlen(st->text);
        memset(rt, ' ', sizeof rt);
        memcpy(rt, st->text, n);
        rt[n] = '\r';
        const uint32_t segs = (uint32_t)(n + 4) / 4;
        const uint32_t s = g / 3 % segs;
        b[1] = (uint16_t)(2u << 12 | common | s);
        b[2] = two(rt, s * 4);
        b[3] = two(rt, s * 4 + 2);
    } else {
        int names = 0;
        while (names < 4 && st->names[names]) {
            names++;
        }
        const uint32_t s = g % 4;
        b[1] = (uint16_t)(common | 1u << 3 | s);
        b[3] = two(st->names[g / 48 % (uint32_t)names], s * 2);
    }
    for (int i = 0; i < 4; i++) {
        const uint32_t w = fm_air_block(b[i], i);
        for (int k = 0; k < 26; k++) {
            v->bits[26 * i + k] = w >> (25 - k) & 1;
        }
    }
}

/* The multiplex, -1..1 of 75 kHz. */
static double multiplex(fm_air_voice_t *v)
{
    const fm_air_station_t *st = v->st;
    const double t = v->base;
    v->base += (1 + st->ppm * 1e-6) / FM_AIR_RATE;
    double m = 0.4 * sin(PI2 * st->tone_hz * t) * (0.6 + 0.4 * sin(PI2 * t));
    if (st->mono) {
        return m;
    }
    m += 0.09 * sin(PI2 * 19000 * t);
    if (!st->names[0]) {
        return m;
    }
    v->bit_turn += 1187.5 * (1 + st->ppm * 1e-6) / FM_AIR_RATE;
    if (v->bit_turn >= 1) {
        v->bit_turn -= 1;
        if (++v->bit_at == 104) {
            v->bit_at = 0;
            next_group(v);
        }
        v->level ^= v->bits[v->bit_at];
    }
    const double shape = sin(PI2 * v->bit_turn);
    return m + 0.05 * (v->level ? shape : -shape) * cos(PI2 * 57000 * t);
}

void fm_air_tune(fm_air_t *a, uint32_t hz)
{
    a->hz = hz;
    a->voices = 0;
    for (int i = 0; i < a->n && a->voices < 3; i++) {
        const fm_air_station_t *st = &a->stations[i];
        const int32_t off = (int32_t)(st->hz - hz);
        if (off > 150000 || off < -150000) {
            continue;
        }
        fm_air_voice_t *v = &a->voice[a->voices++];
        memset(v, 0, sizeof *v);
        v->st = st;
        if (st->names[0]) {
            next_group(v);
        }
    }
}

static float noise(uint32_t *seed)
{
    float sum = 0;
    for (int i = 0; i < 4; i++) {
        *seed = *seed * 1664525u + 1013904223u;
        sum += (float)(*seed >> 16) / 65536.0f - 0.5f;
    }
    return sum * 1.7320508f; /* variance one */
}

void fm_air_read(fm_air_t *a, int8_t *iq, size_t pairs)
{
    for (size_t n = 0; n < pairs; n++) {
        double i = a->noise * noise(&a->seed);
        double q = a->noise * noise(&a->seed);
        for (int k = 0; k < a->voices; k++) {
            fm_air_voice_t *v = &a->voice[k];
            const double off = (double)v->st->hz - a->hz;
            v->carrier += (off + 75000 * multiplex(v)) / FM_AIR_RATE;
            v->carrier -= floor(v->carrier);
            /* The channel filter: 125 kHz either side, falling over 25. */
            const double edge = fabs(off) <= 100000 ? 1 : 0.1;
            i += edge * v->st->amplitude * cos(PI2 * v->carrier);
            q += edge * v->st->amplitude * sin(PI2 * v->carrier);
        }
        iq[2 * n] = (int8_t)lrint(fmax(-127, fmin(127, i)));
        iq[2 * n + 1] = (int8_t)lrint(fmax(-127, fmin(127, q)));
    }
}
