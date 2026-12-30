/* fsk_slicer.h has the chain. */
#include "fsk_slicer.h"

#include <math.h>
#include <string.h>

#define FRAME_END_US 20000u
/* The tones' distance, in nominal deviations (nominal: 2). The clamp keeps a
 * lone tone, or a wrong guess at the first one, on its own side of the middle. */
#define SPREAD_MIN   0.6f
#define SPREAD_MAX   3.0f
/* Each tone goes to a reading past it at once and comes back slowly, so a long
 * run of one tone, or a noisy start, does not lose the other. */
#define TONE_OUT     (1.0f / 4.0f)
#define TONE_BACK    (1.0f / 256.0f)
/* Samples from the verdict to acting on it. Opening: enough of the carrier for
 * its two tones to show. Closing: what is still held of it goes out first. Both
 * with the ~20 samples the steadiness takes itself, inside FSK_SLICER_HOLD. */
#define OPEN_AFTER   48u
#define CLOSE_AFTER  72u
#define SEED         36u /* of OPEN_AFTER, the newest: the first ones still sum noise */
#define HYSTERESIS   0.1f /* of the distance, each side of the middle */

/* The angle of (x, y) in turns, within 0.0002: a cubic fit per octant. */
static float turns(float y, float x)
{
    const float ax = fabsf(x);
    const float ay = fabsf(y);
    const float big = ax > ay ? ax : ay;
    if (big <= 0.0f) {
        return 0.0f;
    }
    const float r = (ax > ay ? ay : ax) / big;
    float a = r * (0.125f + (1.0f - r) * (0.03894f + 0.01055f * r));
    if (ay > ax) {
        a = 0.25f - a;
    }
    if (x < 0.0f) {
        a = 0.5f - a;
    }
    return y < 0.0f ? -a : a;
}

void fsk_slicer_init(fsk_slicer_t *s, uint32_t deviation_hz, fsk_slicer_run_cb emit, void *ctx)
{
    memset(s, 0, sizeof *s);
    s->emit = emit;
    s->ctx = ctx;
    s->narrow = deviation_hz <= FSK_NARROW_DEV_HZ;
    const uint32_t rate = s->narrow ? FSK_SLICER_RATE_HZ / 4u : FSK_SLICER_RATE_HZ;
    s->sample_us = 1000000u / rate;
    /* 20 us against a tyre sensor's 50 us half bit; 128 us against FM238's
     * 4.8 kbps, whose tones are a fiftieth of the band apart. */
    s->sum_n = s->narrow ? 8u : 5u;
    s->dev = (float)deviation_hz / (float)rate;
    /* Noise averages 0.89 / sqrt(sum_n), a carrier with S / N = 1 one half. */
    s->on = s->narrow ? 0.60f : 0.64f;
    s->off = s->narrow ? 0.48f : 0.54f;
}

static void send(fsk_slicer_t *s)
{
    if (s->run) {
        const int32_t us = (int32_t)(s->run * s->sample_us);
        s->emit(s->level ? us : -us, s->ctx);
        s->run = 0;
    }
}

static void step(fsk_slicer_t *s, bool level)
{
    if (level != s->level) {
        send(s);
        s->level = level;
    }
    s->run++;
    /* A long low ends the frame; a long high goes out in pieces the receivers
     * of the runs join. */
    if (s->run * s->sample_us >= FRAME_END_US) {
        send(s);
    }
}

void fsk_slicer_restart(fsk_slicer_t *s)
{
    send(s);
    s->level = false;
    s->carrier = false;
    s->steady = 0.0f;
    s->turning = 0;
    s->skip = 0;
    memset(s->ci, 0, sizeof s->ci);
    memset(s->cc, 0, sizeof s->cc);
    memset(s->re, 0, sizeof s->re);
    memset(s->im, 0, sizeof s->im);
    memset(s->pw, 0, sizeof s->pw);
    memset(s->hold, 0, sizeof s->hold);
    s->sre = 0;
    s->sim = 0;
    s->spw = 0;
}

/* The carrier opens: the tones from what is held. Both, when the hold has
 * both; else the one it has, on the side of the channel it sits. */
static void tones_seed(fsk_slicer_t *s)
{
    float hi = -1.0f;
    float lo = 1.0f;
    for (uint32_t i = FSK_SLICER_HOLD - SEED; i < FSK_SLICER_HOLD; i++) {
        const float f = s->hold[(s->held + i) % FSK_SLICER_HOLD];
        hi = f > hi ? f : hi;
        lo = f < lo ? f : lo;
    }
    if (hi - lo > SPREAD_MAX * s->dev) {
        const float f = 0.5f * (hi + lo);
        hi = f + 0.5f * SPREAD_MAX * s->dev;
        lo = hi - SPREAD_MAX * s->dev;
    } else if (hi - lo < SPREAD_MIN * s->dev) {
        const float f = 0.5f * (hi + lo);
        hi = f > 0.0f ? f : f + 2.0f * s->dev;
        lo = hi - 2.0f * s->dev;
    }
    s->hi = hi;
    s->lo = lo;
    /* What is held from before the carrier is noise: back from the newest to
     * the first reading that is neither tone, and the rest goes out low. */
    const float slack = 0.5f * (hi - lo);
    uint32_t good = SEED;
    while (good < FSK_SLICER_HOLD) {
        const float f = s->hold[(s->held + FSK_SLICER_HOLD - 1u - good) % FSK_SLICER_HOLD];
        if (f > hi + slack || f < lo - slack) {
            break;
        }
        good++;
    }
    s->skip = FSK_SLICER_HOLD - good;
}

static void tones_follow(fsk_slicer_t *s, float f)
{
    s->hi += (f - s->hi) * (f > s->hi ? TONE_OUT : TONE_BACK);
    s->lo += (f - s->lo) * (f < s->lo ? TONE_OUT : TONE_BACK);
    const float d = s->hi - s->lo;
    const float least = SPREAD_MIN * s->dev;
    const float most = SPREAD_MAX * s->dev;
    const float want = d > most ? most : least;
    if (d <= most && d >= least) {
        return;
    }
    /* The tone being received stays; the other one is a guess. */
    if (s->level) {
        s->lo = s->hi - want;
    } else {
        s->hi = s->lo + want;
    }
}

static void frequency(fsk_slicer_t *s, float f)
{
    const float old = s->hold[s->held];
    s->hold[s->held] = f;
    s->held = (s->held + 1u) % FSK_SLICER_HOLD;
    if (!s->carrier || s->skip) {
        s->skip -= s->skip ? 1u : 0u;
        step(s, false);
        return;
    }
    const float mid = 0.5f * (s->hi + s->lo);
    const float slack = HYSTERESIS * (s->hi - s->lo);
    step(s, s->level ? old > mid - slack : old > mid + slack);
    tones_follow(s, old);
}

/* One sample of the channel, within 11 bits: eight products still fit. */
static void sample(fsk_slicer_t *s, int32_t i, int32_t q)
{
    const uint32_t k = s->at;
    s->at = k + 1u == s->sum_n ? 0u : k + 1u;
    const int32_t re = i * s->pi + q * s->pq;
    const int32_t im = q * s->pi - i * s->pq;
    const int32_t pw = i * i + q * q;
    s->pi = i;
    s->pq = q;
    s->sre += re - s->re[k];
    s->sim += im - s->im[k];
    s->spw += pw - s->pw[k];
    s->re[k] = re;
    s->im[k] = im;
    s->pw[k] = pw;
    const float x = (float)s->sre;
    const float y = (float)s->sim;
    const float ratio = s->spw > 0 ? sqrtf(x * x + y * y) / (float)s->spw : 0.0f;
    s->steady += (ratio - s->steady) * (1.0f / 24.0f);
    if ((s->steady > (s->carrier ? s->off : s->on)) == s->carrier) {
        s->turning = 0;
    } else if (++s->turning >= (s->carrier ? CLOSE_AFTER : OPEN_AFTER)) {
        s->turning = 0;
        s->carrier = !s->carrier;
        if (s->carrier) {
            tones_seed(s);
        }
    }
    frequency(s, turns(y, x));
}

void fsk_slicer_feed(fsk_slicer_t *s, const int8_t *iq, uint32_t pairs)
{
    if (!s->narrow) {
        for (uint32_t n = 0; n < pairs; n++) {
            sample(s, iq[2u * n], iq[2u * n + 1u]);
        }
        return;
    }
    for (uint32_t n = 0; n < pairs; n++) {
        for (uint32_t c = 0; c < 2u; c++) {
            /* The integrators wrap, the combs take it back. */
            s->ci[c][0] = (int32_t)((uint32_t)s->ci[c][0] + (uint32_t)(int32_t)iq[2u * n + c]);
            s->ci[c][1] = (int32_t)((uint32_t)s->ci[c][1] + (uint32_t)s->ci[c][0]);
        }
        if (++s->cdec < 4u) {
            continue;
        }
        s->cdec = 0;
        int32_t out[2];
        for (uint32_t c = 0; c < 2u; c++) {
            const uint32_t a = (uint32_t)s->ci[c][1];
            const uint32_t d = a - (uint32_t)s->cc[c][0];
            const uint32_t e = d - (uint32_t)s->cc[c][1];
            s->cc[c][0] = (int32_t)a;
            s->cc[c][1] = (int32_t)d;
            out[c] = (int32_t)e;
        }
        sample(s, out[0], out[1]);
    }
}
