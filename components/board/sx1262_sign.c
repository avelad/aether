/* sx1262_sign.h has the contract; docs/apps/WALKIE.md the measurements. */
#include "sx1262_sign.h"

#include <string.h>

/* What one bad photograph reaches: the CIC's three channel samples and the
 * filter's taps. */
#define REACH (3 + FM_TAPS)
/* Output samples a gap may hold back; a longer one is not a register read. */
#define OWED_MAX 64

void sx_sign_init(sx_sign_t *s)
{
    memset(s, 0, sizeof *s);
    for (unsigned b = 0; b < 256; b++) {
        int i = 0;
        int q = 0;
        unsigned high = 0;
        for (unsigned k = 0; k < 4; k += 2) {
            const int sign = (b >> k & 1u) ? 1 : -1;
            const bool busy = b >> k & 2u;
            high += busy;
            if (busy != (b >> (k + 4) & 2u ? true : false)) {
                continue;       /* an edge less than 12.5 ns before it */
            }
            *(busy ? &i : &q) += sign;
        }
        s->votes[b] = high << 20 | (uint32_t)(q + 2) << 10 | (uint32_t)(i + 2);
    }
    s->ring.buf = s->out;
    s->bad = REACH;             /* the filters fill */
}

/* The mixer's gain: a clean sign pair reaches 362 * 64. */
#define GAIN 64

static int sign_of(int votes)
{
    return (votes > 0) - (votes < 0);
}

/* One sign pair, mixed down to the channel. False when BUSY was no clock. */
static bool sign_pair(sx_sign_t *s, const uint8_t *p, int16_t iq[2])
{
    static const int16_t k_cos[16] = {
        256, 237, 181, 98, 0, -98, -181, -237, -256, -237, -181, -98, 0, 98, 181, 237};
    uint32_t v = 0;
    unsigned b = s->held;
    for (int k = 0; k < SX_SIGN_BYTES; k++) {
        const unsigned next = p[k];
        v += s->votes[b] + s->votes[(b >> 4 | next << 4) & 0xFFu];
        b = next;
    }
    s->held = (uint8_t)b;
    /* How many vote for I and how many for Q drifts with the two clocks, so
     * only who won counts. */
    const int i = sign_of((int)(v & 0x3FFu) - 4 * SX_SIGN_BYTES);
    const int q = sign_of((int)(v >> 10 & 0x3FFu) - 4 * SX_SIGN_BYTES);
    const unsigned high = v >> 20;
    const int c = k_cos[s->phase];
    const int n = k_cos[(s->phase + 12) & 15u];
    s->phase = (s->phase + 1) & 15u;
    if (high < 5 || high > 15) {        /* a clock is high in about 10 of the 20 */
        iq[0] = iq[1] = 0;
        return false;
    }
    iq[0] = (int16_t)((i * c + q * n) * GAIN);
    iq[1] = (int16_t)((q * c - i * n) * GAIN);
    return true;
}

static size_t emit(sx_sign_t *s, int16_t v, int16_t *audio, size_t max)
{
    size_t n = 0;
    const int steps = s->owed + 1;
    for (int k = 1; k <= steps && n < max; k++) {
        audio[n++] = (int16_t)(s->last + (v - s->last) * k / steps);
    }
    s->owed = 0;
    s->last = v;
    return n;
}

size_t sx_sign_block(sx_sign_t *s, const uint8_t *photos, size_t bytes, int16_t *audio, size_t max)
{
    size_t n = 0;
    for (const uint8_t *end = photos + bytes; photos < end;) {
        int16_t iq[8];          /* one channel sample: the CIC takes four */
        bool good = true;
        for (int k = 0; k < 4; k++, photos += SX_SIGN_BYTES) {
            good = sign_pair(s, photos, iq + 2 * k) && good;
        }
        fm_block(&s->fm, &s->ring, iq, 4);
        if (!good) {
            s->bad = REACH;
        } else if (s->bad) {
            s->bad--;
        }
        if (s->ring.head == s->ring.tail) {
            continue;           /* every second one gives audio */
        }
        const int16_t v = s->ring.buf[s->ring.tail++ & (FM_RING_N - 1)];
        if (s->bad && s->owed < OWED_MAX) {
            s->owed++;
            continue;
        }
        n += emit(s, s->bad ? s->last : v, audio + n, max - n);
    }
    return n;
}

/* A steady carrier: a limiter's 4/pi and the mixer's 256. */
#define CLEAN (1.27324f * 256.0f * GAIN)

float sx_sign_power(sx_sign_t *s)
{
    const float sum = (float)s->fm.pw_hi * 4294967296.0f + (float)s->fm.pw_lo;
    const uint32_t n = s->fm.pn;
    s->fm.pw_hi = s->fm.pw_lo = s->fm.pn = 0;
    return n ? sum / ((float)n * CLEAN * CLEAN) : -1.0f;
}
