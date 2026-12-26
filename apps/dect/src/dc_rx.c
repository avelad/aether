#include "dc_rx.h"

#include <math.h>

#include "dc_dsp.h"

#define SYNC      0xAAAAE98Au /* a base's S-field */
#define SYNC_BITS 32
#define LIKENESS  0.72f  /* of noise, one place in some hundreds of bursts */
#define FLAT      5.3e6f /* what the receiver's filter leaves whole */
/* The channel's filter: whole up to here, and nothing past the roll. */
#define CUT       0.62e6f
#define ROLL      0.35e6f
#define FULL      (512.0f * 512.0f)
#define BLOCKS    16
#define GATE      3.0f  /* over the floor there may be a frame */
#define CLIMB     1.05f /* how fast the floor forgets, a burst */

static cf s_x[DC_BURST];
static cf s_z[DC_BURST / 4];
static float s_f[DC_BURST / 4]; /* the frequency from each sample to the next */

uint16_t dc_crc(const uint8_t a[DC_A_BYTES])
{
    uint32_t r = 0;
    for (int i = 0; i < 48; i++) {
        const uint32_t bit = (uint32_t)a[i / 8] >> (7 - i % 8) & 1;
        const uint32_t top = r >> 15 & 1;
        r = r << 1 & 0xffff;
        if (top ^ bit) {
            r ^= 0x0589;
        }
    }
    return (uint16_t)(r ^ 1);
}

/* One carrier out of the transform, at a fourth or an eighth of the rate. */
static void channel(int off_bin, float rest_hz, float bin_hz, int m)
{
    for (int i = 0; i < m; i++) {
        const int k = i < m / 2 ? i : i - m;
        const float f = fabsf((float)k * bin_hz + rest_hz);
        float w = 1;
        if (f >= CUT + ROLL) {
            w = 0;
        } else if (f > CUT) {
            w = sinf((CUT + ROLL - f) / ROLL * DC_PI / 2);
            w *= w;
        }
        w /= DC_BURST;
        const cf v = s_x[(off_bin + k) & (DC_BURST - 1)];
        s_z[i] = (cf){v.im * w, v.re * w}; /* swapped: the inverse transform */
    }
    dc_fft(s_z, m);
    for (int i = 0; i < m; i++) {
        s_z[i] = (cf){s_z[i].im, s_z[i].re};
    }
}

static float at(float p)
{
    const int i = (int)p;
    const float g = p - (float)i;
    return s_f[i] * (1 - g) + s_f[i + 1] * g;
}
/* The bits of a frame whose S-field was found at p; false if they are wrong. */
static bool bits(float p, float sps, float *mean, uint8_t a[DC_A_BYTES])
{
    float m = 0;
    for (int i = 0; i < SYNC_BITS; i++) {
        m += at(p + ((float)i + .5f) * sps - .5f);
    }
    m /= SYNC_BITS;
    for (int i = 0; i < DC_A_BYTES; i++) {
        a[i] = 0;
        for (int k = 0; k < 8; k++) {
            const float v = at(p + ((float)(SYNC_BITS + 8 * i + k) + .5f) * sps - .5f);
            a[i] = (uint8_t)(a[i] << 1 | (v > m));
        }
    }
    *mean = m;
    return dc_crc(a) == (uint16_t)(a[6] << 8 | a[7]);
}
/* How alike the 32 bits from sample n are to a base's S-field. */
static float likeness(int n, const int *whole, const float *part)
{
    float sum = 0;
    float with = 0;
    float squares = 0;
    for (int i = 0; i < SYNC_BITS; i++) {
        const float *f = &s_f[n + whole[i]];
        const float v = f[0] * (1 - part[i]) + f[1] * part[i];
        sum += v;
        with += SYNC >> (31 - i) & 1 ? v : -v;
        squares += v * v;
    }
    /* The S-field has as many ones as zeros, so its mean takes nothing away. */
    const float spread = squares - sum * sum / SYNC_BITS;
    return spread > 0 ? with / sqrtf(SYNC_BITS * spread) : 0;
}

/* The frames on the carrier that is in s_z. */
static int frames(int m, float rate, float *floor, float *strongest, dc_frame_t *out, int max)
{
    const float sps = rate / DC_BIT_RATE;
    const int length = (int)(DC_BITS * sps);
    const int last = m - length - 1;
    int whole[SYNC_BITS];
    float part[SYNC_BITS];
    for (int i = 0; i < SYNC_BITS; i++) {
        const float p = ((float)i + .5f) * sps - .5f;
        whole[i] = (int)p;
        part[i] = p - (float)whole[i];
    }
    const int block = m / BLOCKS;
    float quiet = 1e30f;
    for (int b = 0; b < BLOCKS; b++) {
        float e = 0;
        for (int i = b * block; i < (b + 1) * block; i++) {
            e += mag2(s_z[i]);
        }
        quiet = e < quiet ? e : quiet;
    }
    /* A slot can fill the burst: the floor is the quietest of the last ones. */
    *floor = *floor > 0 && *floor * CLIMB < quiet ? *floor * CLIMB : quiet;
    const float gate = *floor / (float)block * GATE * (float)length;
    float power = 0;
    for (int i = 0; i < length; i++) {
        power += mag2(s_z[i]);
    }
    float most = power;
    int count = 0;
    int next = 0;  /* where another frame may start */
    int known = 0; /* samples whose frequency is worked out, from the start */
    float before = 0;
    float here = 0;
    for (int n = 0; n <= last; n++) {
        if (n) {
            power += mag2(s_z[n + length - 1]) - mag2(s_z[n - 1]);
        }
        most = power > most ? power : most;
        if (power < gate) {
            here = 0;
            continue;
        }
        known = known < n ? n : known;
        for (; known < m - 1 && known < n + length + (int)sps + 2; known++) {
            const cf d = mulc(s_z[known + 1], s_z[known]);
            s_f[known] = atan2f(d.im, d.re) * rate / (2 * DC_PI);
        }
        before = here;
        here = likeness(n, whole, part);
        /* A peak: neither the one before nor the one after is higher. */
        if (here < LIKENESS || here < before || n < next || count >= max ||
            likeness(n + 1, whole, part) > here) {
            continue;
        }
        static const float TRY[] = {0, -.5f, .5f, -1, 1};
        dc_frame_t *f = &out[count];
        for (int k = 0; k < 5; k++) {
            if ((float)n + TRY[k] >= 0 && bits((float)n + TRY[k], sps, &f->hz, f->a)) {
                f->at = (float)n + TRY[k];
                f->level = 10 * log10f(power / (float)length / FULL + 1e-12f);
                count++;
                next = n + length;
                break;
            }
        }
    }
    *strongest = 10 * log10f(most / (float)length / FULL + 1e-12f);
    return count;
}

int dc_receive(dc_rx_t *rx, const int16_t *iq, uint32_t centre_khz, uint32_t rate, dc_frame_t *out,
    int max, float level[DC_CARRIERS])
{
    int32_t re = 0;
    int32_t im = 0;
    for (int i = 0; i < DC_BURST; i++) {
        re += iq[2 * i];
        im += iq[2 * i + 1];
    }
    const cf mean = {(float)re / DC_BURST, (float)im / DC_BURST};
    for (int i = 0; i < DC_BURST; i++) {
        s_x[i] = (cf){(float)iq[2 * i] - mean.re, (float)iq[2 * i + 1] - mean.im};
    }
    dc_fft(s_x, DC_BURST);
    const int less = rate > 30000000 ? 8 : 4;
    const float bin = (float)rate / DC_BURST;
    int count = 0;
    for (int c = 0; c < DC_CARRIERS; c++) {
        const float off = ((float)dc_khz(c) - (float)centre_khz) * 1000;
        level[c] = DC_QUIET;
        if (fabsf(off) > FLAT * (less == 8 ? 2 : 1)) {
            continue;
        }
        const int k = (int)(off / bin + (off < 0 ? -.5f : .5f));
        const float rest = (float)k * bin - off;
        channel(k, rest, bin, DC_BURST / less);
        const int found = frames(DC_BURST / less, (float)rate / (float)less, &rx->floor[c], &level[c], out + count,
            max - count);
        for (int i = count; i < count + found; i++) {
            out[i].carrier = c;
            out[i].at *= (float)less;
            out[i].hz += rest;
        }
        count += found;
    }
    return count;
}
