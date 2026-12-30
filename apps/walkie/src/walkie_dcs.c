#include "walkie_dcs.h"

#include <math.h>
#include <string.h>

#define PI_F 3.14159265358979f
#define BITS WALKIE_DCS_BITS
#define LOOP WALKIE_DCS_LOOP
#define MASK ((1u << BITS) - 1u)

/* The 83 codes of a 121-code PMR446 radio, in the order it numbers them:
 * 39 is 023 and 121 is 754. No two are the same word begun elsewhere. */
static const uint16_t k_octal[WALKIE_DCS_CODES] = {
    0023, 0025, 0026, 0031, 0032, 0043, 0047, 0051, 0054, 0065, 0071, 0072, 0073, 0074, 0114, 0115, 0116,
    0125, 0131, 0132, 0134, 0143, 0152, 0155, 0156, 0162, 0165, 0172, 0174, 0205, 0223, 0226, 0243, 0244,
    0245, 0251, 0261, 0263, 0265, 0271, 0306, 0311, 0315, 0331, 0343, 0346, 0351, 0364, 0365, 0371, 0411,
    0412, 0413, 0423, 0431, 0432, 0445, 0464, 0465, 0466, 0503, 0506, 0516, 0532, 0546, 0565, 0606, 0612,
    0624, 0627, 0631, 0632, 0654, 0662, 0664, 0703, 0712, 0723, 0731, 0732, 0734, 0743, 0754,
};

int walkie_dcs_octal(int i)
{
    return i >= 0 && i < WALKIE_DCS_CODES ? k_octal[i] : 0;
}

uint32_t walkie_dcs_word(int octal)
{
    /* Nine code bits and the fixed 100, least significant first, then the
     * eleven check bits of the Golay code x^11+x^9+x^7+x^6+x^5+x+1. */
    const uint32_t data = 0x800u | ((uint32_t)octal & 0x1FFu);
    uint32_t msg = 0;
    for (int i = 0; i < 12; i++) {
        msg = msg << 1 | (data >> i & 1u);
    }
    uint32_t rem = msg << 11;
    for (int i = 22; i >= 11; i--) {
        if (rem >> i & 1u) {
            rem ^= 0xAE3u << (i - 11);
        }
    }
    return msg << 11 | rem;
}

static uint32_t rotate(uint32_t w, int k)
{
    return k ? (w << k | w >> (BITS - k)) & MASK : w;
}

/* __builtin_popcount() calls a libgcc helper the app API does not carry. */
static int ones(uint32_t w)
{
    int n = 0;
    for (; w; w &= w - 1) {
        n++;
    }
    return n;
}

/* ---- receiver --------------------------------------------------------- */

#define LOW_PASS_HZ 200.0f
/* A look every half word, over the last two. */
#define LOOK_EVERY (LOOP / 2)
/* Of 1 for a perfect match. Another code reaches 0.4 at most: two words differ
 * in 7 bits or more however they are turned. */
#define MATCH    0.72f
#define HITS_ON  2
#define HITS_MAX 3

/* The low-pass section's response at `w` radians a sample. */
static void section_response(const walkie_dcs_rx_t *rx, float w, float *re, float *im)
{
    const float c1 = cosf(w);
    const float s1 = -sinf(w);
    const float c2 = cosf(2 * w);
    const float s2 = -sinf(2 * w);
    const float nr = rx->b0 + rx->b1 * c1 + rx->b2 * c2;
    const float ni = rx->b1 * s1 + rx->b2 * s2;
    const float dr = 1 + rx->a1 * c1 + rx->a2 * c2;
    const float di = rx->a1 * s1 + rx->a2 * s2;
    const float m = dr * dr + di * di;
    *re = (nr * dr + ni * di) / m;
    *im = (ni * dr - nr * di) / m;
}

/* One bit of a repeating word, through every filter on the way: the sum of the
 * loop's harmonics, 5.84 Hz apart. */
static void make_pulse(walkie_dcs_rx_t *rx, float fs, float dc_hz)
{
    memset(rx->pulse, 0, sizeof rx->pulse);
    for (int k = 1; k < LOOP / 2; k++) {
        const float f = (float)k * WALKIE_DCS_BAUD / BITS;
        const float amp = sinf(PI_F * (float)k / BITS) / (float)k;
        float lr;
        float li;
        section_response(rx, 2 * PI_F * f / fs, &lr, &li);
        /* Twice the section. */
        float re = lr * lr - li * li;
        float im = 2 * lr * li;
        /* The DC block, jx / (1 + jx) = (x^2 + jx) / (1 + x^2). */
        const float x = f / dc_hz;
        const float hr = x * x / (1 + x * x);
        const float hi = x / (1 + x * x);
        const float r = re * hr - im * hi;
        im = re * hi + im * hr;
        re = r;
        for (int i = 0; i < LOOP; i++) {
            const float a = 2 * PI_F * (float)(k * i % LOOP) / LOOP;
            rx->pulse[i] += amp * (re * cosf(a) - im * sinf(a));
        }
    }
}

/* A code's signal is its bits' pulses added up, so its energy comes from the
 * pulse's and the word's autocorrelations. */
static void make_norms(walkie_dcs_rx_t *rx)
{
    float self[BITS];
    for (int d = 0; d < BITS; d++) {
        self[d] = 0;
        for (int i = 0; i < LOOP; i++) {
            self[d] += rx->pulse[i] * rx->pulse[(i + 4 * d) % LOOP];
        }
    }
    for (int c = 0; c < WALKIE_DCS_CODES; c++) {
        const uint32_t w = walkie_dcs_word(k_octal[c]);
        float e = 0;
        for (int d = 0; d < BITS; d++) {
            e += self[d] * (float)(BITS - 2 * ones(w ^ rotate(w, d)));
        }
        rx->norm[c] = 1.0f / sqrtf(e);
    }
}

void walkie_dcs_rx_init(walkie_dcs_rx_t *rx, float fs, float dc_hz)
{
    memset(rx, 0, sizeof *rx);
    const float w = 2 * PI_F * LOW_PASS_HZ / fs;
    const float c = cosf(w);
    const float al = sinf(w) * 0.7071f;
    rx->b0 = rx->b2 = (1 - c) / 2 / (1 + al);
    rx->b1 = (1 - c) / (1 + al);
    rx->a1 = -2 * c / (1 + al);
    rx->a2 = (1 - al) / (1 + al);
    rx->step = fs / (4 * WALKIE_DCS_BAUD);
    make_pulse(rx, fs, dc_hz);
    make_norms(rx);
}

/* The best code for `z`, the signal against one bit's pulse at every quarter
 * bit, and its score before dividing by the signal's length. */
static int best_code(const walkie_dcs_rx_t *rx, const float z[LOOP], float *score)
{
    int best = -1;
    *score = 0;
    for (int phase = 0; phase < 4; phase++) {
        /* The sum of +-z for every value of 8, 8 and 7 bits of a word. */
        float part[3][256];
        for (int p = 0; p < 3; p++) {
            const int n = p == 2 ? BITS - 16 : 8;
            for (int v = 0; v < 1 << n; v++) {
                float s = 0;
                for (int b = 0; b < n; b++) {
                    const float a = z[4 * (BITS - 1 - (8 * p + b)) + phase];
                    s += v >> b & 1 ? a : -a;
                }
                part[p][v] = s;
            }
        }
        for (int c = 0; c < WALKIE_DCS_CODES; c++) {
            const uint32_t word = walkie_dcs_word(k_octal[c]);
            for (int k = 0; k < BITS; k++) {
                const uint32_t w = rotate(word, k);
                const float s = (part[0][w & 0xFFu] + part[1][w >> 8 & 0xFFu] + part[2][w >> 16]) * rx->norm[c];
                if (s > *score) {
                    *score = s;
                    best = c;
                }
            }
        }
    }
    return best;
}

static void look(walkie_dcs_rx_t *rx)
{
    float x[LOOP];
    float mean = 0;
    for (int i = 0; i < LOOP; i++) {
        x[i] = rx->ring[(rx->wr + i) % (2 * LOOP)] + rx->ring[(rx->wr + i + LOOP) % (2 * LOOP)];
        mean += x[i];
    }
    mean /= LOOP;
    float energy = 0;
    for (int i = 0; i < LOOP; i++) {
        x[i] -= mean;
        energy += x[i] * x[i];
    }
    float z[LOOP];
    for (int k = 0; k < LOOP; k++) {
        z[k] = 0;
        for (int i = 0; i < LOOP; i++) {
            z[k] += x[i] * rx->pulse[i >= k ? i - k : i - k + LOOP];
        }
    }
    float score;
    const int code = best_code(rx, z, &score) + 1;

    if (code && score >= MATCH * sqrtf(energy)) {
        if (code != rx->cand) {
            rx->cand = code;
            rx->hits = 0;
        }
        if (rx->hits < HITS_MAX) {
            rx->hits++;
        }
        if (rx->hits >= HITS_ON) {
            rx->heard = code;
        }
    } else if (rx->hits > 0) {
        rx->hits--;
        if (rx->hits == 0) {
            rx->heard = rx->cand = 0;
        }
    }
}

void walkie_dcs_rx_push(walkie_dcs_rx_t *rx, float x)
{
    for (int s = 0; s < 2; s++) {
        const float y = rx->b0 * x + rx->z[s][0];
        rx->z[s][0] = rx->b1 * x - rx->a1 * y + rx->z[s][1];
        rx->z[s][1] = rx->b2 * x - rx->a2 * y;
        x = y;
    }
    /* Fewer come out than go in: at most one a sample. */
    if (rx->pos < 1.0f) {
        rx->ring[rx->wr] = rx->prev + (x - rx->prev) * rx->pos;
        rx->wr = (rx->wr + 1) % (2 * LOOP);
        rx->pos += rx->step;
        if (rx->count < 2 * LOOP) {
            rx->count++;
        }
        if (++rx->since >= LOOK_EVERY && rx->count == 2 * LOOP) {
            rx->since = 0;
            look(rx);
        }
    }
    rx->pos -= 1.0f;
    rx->prev = x;
}

int walkie_dcs_rx_heard(const walkie_dcs_rx_t *rx)
{
    return rx->heard - 1;
}
