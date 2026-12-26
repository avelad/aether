/* fm_demod.h. Integer filters on the P4's vector unit, the discriminator in
 * single float. */
#include "fm_demod.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define PI_F 3.14159265358979f
#define Q15  32768.0f

#define PILOT_WINDOW 1250 /* 10 ms at 125 kS/s: 100 Hz wide */
#define RDS_KEEP     24   /* one in 24 of 125 kS/s */
#define RDS_STEP     57   /* 57 kHz in 1/125ths of a turn a sample */

/* The discriminator's counts a radian. */
#define COUNTS_PER_RAD (32767.0f / PI_F)
/* 75 kHz of deviation, a station's most, lands at 80 % of full scale: that is
 * 1.885 rad a sample at 250 kS/s, and the audio filter leaves four more bits. */
#define AUDIO_GAIN (0.8f * 32767.0f / (2 * PI_F * 75 / 250 * COUNTS_PER_RAD * 16.0f))

/* sum(x[i] * h[i]) >> shift. n is a multiple of 8, h is 16-byte aligned, x need
 * not be. Checked on V1 against the C below: equal in 2,000 random cases. */
#if defined(__riscv) && defined(ESP_PLATFORM)
/* FreeRTOS keeps the vector registers of a task and not this one, so it is set
 * for every run. */
static inline void vector_ready(void)
{
    __asm__ volatile(
        "esp.movx.r.cfg t6\n"
        "or t6, t6, 2\n" /* unaligned loads */
        "esp.movx.w.cfg t6\n" ::
            : "t6");
}
static inline __attribute__((always_inline)) int32_t dot(const int16_t *x, const int16_t *h, int n, int shift)
{
    /* The esp.* forms take only some registers; these are esp-dsp's. */
    register const int16_t *px __asm__("t3") = x;
    register const int16_t *ph __asm__("t4") = h;
    register int k __asm__("t5") = n >> 3;
    register int sh __asm__("t6") = shift;
    __asm__ volatile(
        "esp.zero.xacc\n"
        "esp.vld.128.ip q0, %[x], 16\n"
        "1: esp.vld.128.ip q1, %[h], 16\n"
        "addi %[k], %[k], -1\n"
        "esp.vmulas.s16.xacc.ld.ip q0, %[x], 16, q0, q1\n"
        "bgtz %[k], 1b\n"
        "esp.srs.s.xacc %[k], %[s]\n"
        : [x] "+r"(px), [h] "+r"(ph), [k] "+r"(k)
        : [s] "r"(sh)
        : "memory");
    return k;
}
#else
static inline void vector_ready(void)
{
}
static inline int32_t dot(const int16_t *x, const int16_t *h, int n, int shift)
{
    int64_t a = 0;
    for (int i = 0; i < n; i++) {
        a += (int32_t)x[i] * h[i];
    }
    return (int32_t)(a >> shift);
}
#endif

static int16_t sat16(int32_t v)
{
    if (v > INT16_MAX) {
        return INT16_MAX;
    }
    return v < INT16_MIN ? INT16_MIN : (int16_t)v;
}

/* A Hamming-windowed sinc cutting at `fc` of the sample rate. */
static void lowpass(float *t, int n, float fc, float gain)
{
    float sum = 0;
    for (int i = 0; i < n; i++) {
        const float x = (float)i - (float)(n - 1) * 0.5f;
        const float sinc = fabsf(x) < 1e-6f ? 2 * fc : sinf(2 * PI_F * fc * x) / (PI_F * x);
        t[i] = (0.54f + 0.46f * cosf(2 * PI_F * x / (float)n)) * sinc;
        sum += t[i];
    }
    for (int i = 0; i < n; i++) {
        t[i] *= gain / sum;
    }
}

static void taps(int16_t *h, float *scratch, int n, float fc)
{
    lowpass(scratch, n, fc, Q15);
    for (int i = 0; i < n; i++) {
        h[i] = sat16((int32_t)lrintf(scratch[i]));
    }
}

bool fm_demod_init(fm_demod_t *s)
{
    memset(s, 0, sizeof *s);
    float *t = malloc(sizeof *t * FM_AU_PHASES * FM_AU_N);
    if (!t) {
        return false;
    }
    taps(s->h_ch, t, FM_CH_N, 0.44f);
    taps(s->h_half, t, FM_HALF_N, 61.0f / 250);
    taps(s->h_rds, t, FM_RDS_N, 2.6f / 125);
    /* One filter at 48 x 125 kS/s cutting at 16.3 kHz, under the pilot. */
    lowpass(t, FM_AU_PHASES * FM_AU_N, 16.3f / 6000, FM_AU_PHASES * Q15);
    for (int p = 0; p < FM_AU_PHASES; p++) {
        for (int k = 0; k < FM_AU_N; k++) {
            s->h_au[p][k] = sat16((int32_t)lrintf(t[p + FM_AU_PHASES * (FM_AU_N - 1 - k)]));
        }
    }
    free(t);
    for (int i = 0; i < FM_AU_DEN; i++) {
        const float a = 2 * PI_F * (float)i / FM_AU_DEN;
        s->cosine[i] = cosf(a);
        s->sine[i] = sinf(a);
        s->cosine_q15[i] = (int16_t)lrintf(32767 * s->cosine[i]);
        s->sine_q15[i] = (int16_t)lrintf(32767 * s->sine[i]);
    }
    s->deemph_k = expf(-1.0f / (FM_AUDIO_HZ * 50e-6f));
    return true;
}

void fm_demod_reset(fm_demod_t *s)
{
    memset(s->ch_i, 0, offsetof(fm_demod_t, audio) - offsetof(fm_demod_t, ch_i));
}

/* atan2f to 1e-5 rad, without its branches or its cost. */
static inline float angle(float y, float x)
{
    const float ax = fabsf(x);
    const float ay = fabsf(y);
    const bool steep = ay > ax;
    const float den = steep ? ay : ax;
    if (den == 0) {
        return 0;
    }
    const float q = (steep ? ax : ay) / den;
    const float z = q * q;
    float a = q * (0.99997726f +
                      z * (-0.33262347f +
                              z * (0.19354346f + z * (-0.11643287f + z * (0.05265332f - 0.01172120f * z)))));
    if (steep) {
        a = PI_F / 2 - a;
    }
    if (x < 0) {
        a = PI_F - a;
    }
    return y < 0 ? -a : a;
}

static inline void pilot_step(fm_demod_t *s, float v)
{
    s->level += v;
    static const uint8_t KHZ[3] = {19, 17, 21};
    for (int k = 0; k < 3; k++) {
        const uint32_t a = s->corr_n * KHZ[k] % FM_AU_DEN;
        s->corr[2 * k] += v * s->cosine[a];
        s->corr[2 * k + 1] += v * s->sine[a];
    }
    if (++s->corr_n < PILOT_WINDOW) {
        return;
    }
    const float *c = s->corr;
    s->pilot += c[0] * c[0] + c[1] * c[1];
    s->gaps += 0.5f * (c[2] * c[2] + c[3] * c[3] + c[4] * c[4] + c[5] * c[5]);
    s->windows++;
    s->level_sum += s->level;
    s->level = 0;
    memset(s->corr, 0, sizeof s->corr);
    s->corr_n = 0;
}

static inline void rds_step(fm_demod_t *s, int16_t v)
{
    const uint32_t a = s->rds_mix;
    s->rds_mix = a + RDS_STEP >= FM_AU_DEN ? a + RDS_STEP - FM_AU_DEN : a + RDS_STEP;
    const uint32_t p = s->rds_pos;
    /* Written twice, so the last FM_RDS_N are always in one piece. */
    s->rds_i[p] = (int16_t)((v * s->cosine_q15[a]) >> 15);
    s->rds_i[p + FM_RDS_N] = s->rds_i[p];
    s->rds_q[p] = (int16_t)((-v * s->sine_q15[a]) >> 15);
    s->rds_q[p + FM_RDS_N] = s->rds_q[p];
    s->rds_pos = p + 1 == FM_RDS_N ? 0 : p + 1;
    if (++s->rds_count < RDS_KEEP) {
        return;
    }
    s->rds_count = 0;
    if (s->rds_n + 2 <= s->rds_cap) {
        s->rds[s->rds_n++] = sat16(dot(s->rds_i + s->rds_pos, s->h_rds, FM_RDS_N, 12));
        s->rds[s->rds_n++] = sat16(dot(s->rds_q + s->rds_pos, s->h_rds, FM_RDS_N, 12));
    }
}

static inline void audio_step(fm_demod_t *s, const int16_t *now)
{
    s->au_phase += FM_AU_PHASES;
    if (s->au_phase < FM_AU_DEN) {
        return;
    }
    s->au_phase -= FM_AU_DEN;
    const float x = (float)dot(now - FM_AU_N + 1, s->h_au[FM_AU_PHASES - 1 - s->au_phase], FM_AU_N, 11);
    s->dc += (x - s->dc) * 0.0005f; /* what is left of a tuning error */
    s->deemph = s->deemph_k * s->deemph + (1 - s->deemph_k) * (x - s->dc);
    if (s->audio_n < s->audio_cap) {
        const float o = s->deemph * AUDIO_GAIN;
        s->audio[s->audio_n++] = sat16((int32_t)lrintf(o));
    }
}

static void block(fm_demod_t *s)
{
    float pi = s->prev_i;
    float pq = s->prev_q;
    int16_t *d = s->disc + FM_HALF_N;
    for (int n = 0; n < FM_BLOCK; n++) {
        const float x = (float)dot(s->ch_i + n + 1, s->h_ch, FM_CH_N, 8);
        const float y = (float)dot(s->ch_q + n + 1, s->h_ch, FM_CH_N, 8);
        d[n] = (int16_t)(angle(y * pi - x * pq, x * pi + y * pq) * COUNTS_PER_RAD);
        pi = x;
        pq = y;
    }
    s->prev_i = pi;
    s->prev_q = pq;

    int16_t *m = s->mpx + FM_RDS_N;
    for (int n = 0; n < FM_BLOCK / 2; n++) {
        m[n] = sat16(dot(s->disc + 2 * (n + 1), s->h_half, FM_HALF_N, 15));
        pilot_step(s, m[n]);
        rds_step(s, m[n]);
        audio_step(s, m + n);
    }
    memmove(s->mpx, s->mpx + FM_BLOCK / 2, FM_RDS_N * sizeof s->mpx[0]);
    memmove(s->disc, s->disc + FM_BLOCK, FM_HALF_N * sizeof s->disc[0]);
    memmove(s->ch_i, s->ch_i + FM_BLOCK, FM_CH_N * sizeof s->ch_i[0]);
    memmove(s->ch_q, s->ch_q + FM_BLOCK, FM_CH_N * sizeof s->ch_q[0]);
}

void fm_demod_run(fm_demod_t *s, const int8_t *iq, size_t bytes)
{
    vector_ready();
    size_t left = bytes / 2;
    while (left) {
        const size_t room = FM_BLOCK - s->fill;
        const size_t k = left < room ? left : room;
        int16_t *i = s->ch_i + FM_CH_N + s->fill;
        int16_t *q = s->ch_q + FM_CH_N + s->fill;
        for (size_t n = 0; n < k; n++) {
            i[n] = iq[2 * n];
            q[n] = iq[2 * n + 1];
        }
        iq += 2 * k;
        left -= k;
        s->fill += k;
        if (s->fill == FM_BLOCK) {
            block(s);
            s->fill = 0;
        }
    }
}

float fm_demod_pilot_db(const fm_demod_t *s)
{
    if (!s->windows) {
        return 0;
    }
    return 10 * log10f((s->pilot + 1e-6f) / (s->gaps + 1e-6f));
}

float fm_demod_offset_hz(const fm_demod_t *s)
{
    if (!s->windows) {
        return 0;
    }
    const float mean = s->level_sum / ((float)s->windows * PILOT_WINDOW);
    return mean / COUNTS_PER_RAD * 250000.0f / (2 * PI_F);
}

void fm_demod_pilot_clear(fm_demod_t *s)
{
    s->level_sum = 0;
    s->pilot = 0;
    s->gaps = 0;
    s->windows = 0;
}
