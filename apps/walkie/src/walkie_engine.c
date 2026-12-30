#include "walkie_engine.h"

#include <math.h>
#include <string.h>

#define PI_F 3.14159265358979f

/* ---- tables ----------------------------------------------------------- */

/* The standard 38 CTCSS tones PMR446 radios carry, in tenths of a hertz. */
static const uint16_t k_ctcss[WALKIE_CTCSS_TONES] = {
    670,
    719,
    744,
    770,
    797,
    825,
    854,
    885,
    915,
    948,
    974,
    1000,
    1035,
    1072,
    1109,
    1148,
    1188,
    1230,
    1273,
    1318,
    1365,
    1413,
    1462,
    1514,
    1567,
    1622,
    1679,
    1738,
    1799,
    1862,
    1928,
    2035,
    2107,
    2181,
    2257,
    2336,
    2418,
    2503,
};

uint32_t walkie_channel_hz(int n)
{
    if (n < 1 || n > WALKIE_CHANNELS) {
        return 0;
    }
    return 446006250u + (uint32_t)(n - 1) * 12500u;
}

int walkie_ctcss_dhz(int n)
{
    if (n < 1 || n > WALKIE_CTCSS_TONES) {
        return 0;
    }
    return k_ctcss[n - 1];
}

int walkie_code_dcs(int n)
{
    return walkie_dcs_octal(n - WALKIE_CTCSS_TONES - 1);
}

/* ---- biquads (RBJ cookbook) ------------------------------------------- */

static void bq_set(walkie_bq_t *q, float b0, float b1, float b2, float a0, float a1, float a2)
{
    q->b0 = b0 / a0;
    q->b1 = b1 / a0;
    q->b2 = b2 / a0;
    q->a1 = a1 / a0;
    q->a2 = a2 / a0;
    q->z1 = q->z2 = 0;
}

static void bq_lowpass(walkie_bq_t *q, float fs, float f, float Q)
{
    float w = 2 * PI_F * f / fs;
    float c = cosf(w);
    float al = sinf(w) / (2 * Q);
    bq_set(q, (1 - c) / 2, 1 - c, (1 - c) / 2, 1 + al, -2 * c, 1 - al);
}

static void bq_highpass(walkie_bq_t *q, float fs, float f, float Q)
{
    float w = 2 * PI_F * f / fs;
    float c = cosf(w);
    float al = sinf(w) / (2 * Q);
    bq_set(q, (1 + c) / 2, -(1 + c), (1 + c) / 2, 1 + al, -2 * c, 1 - al);
}

static inline float bq_run(walkie_bq_t *q, float x)
{
    float y = q->b0 * x + q->z1;
    q->z1 = q->b1 * x - q->a1 * y + q->z2;
    q->z2 = q->b2 * x - q->a2 * y;
    return y;
}

/* Fourth-order Butterworth as two sections. */
#define BW4_Q1 0.5411961f
#define BW4_Q2 1.3065630f

/* Pre-emphasis zero at 300 Hz, normalised to unity gain at 1 kHz; the de-
 * emphasis is its exact inverse, so a voice that goes out comes back flat. */
#define EMPH_CORNER_HZ 300.0f
#define EMPH_REF_HZ    1000.0f

static void emph_coeffs(float fs, float *a, float *g)
{
    float al = expf(-2 * PI_F * EMPH_CORNER_HZ / fs);
    float w = 2 * PI_F * EMPH_REF_HZ / fs;
    float re = 1 - al * cosf(w);
    float im = al * sinf(w);
    *a = al;
    *g = sqrtf(re * re + im * im);
}

/* ---- squelch ---------------------------------------------------------- */

/* Short: with no carrier the discriminator outputs full-scale noise, so every
 * millisecond of hang after the transmitter lets go is heard as a hiss. FM keeps
 * a constant envelope through speech pauses; the hang only has to bridge a fade. */
#define SQ_HANG_MS  40
#define SQ_CLOSE_DB 2.0f

void walkie_squelch_init(walkie_squelch_t *sq)
{
    memset(sq, 0, sizeof *sq);
    sq->floor_db = -120;
}

bool walkie_squelch_update(walkie_squelch_t *sq, float p, int level, uint32_t now_ms)
{
    if (!sq->primed) {
        sq->floor_db = p;
        sq->primed = true;
    }
    if (level <= 0) {
        sq->open = true;
        return true;
    }
    if (level > 9) {
        level = 9;
    }
    float margin = 2.0f + 1.5f * (float)level;

    if (!sq->open) {
        /* Follow the noise down fast and up slowly, never up into a signal. */
        if (p < sq->floor_db) {
            sq->floor_db += 0.3f * (p - sq->floor_db);
        } else if (p < sq->floor_db + margin) {
            sq->floor_db += 0.03f * (p - sq->floor_db);
        }
        if (p > sq->floor_db + margin) {
            sq->open = true;
            sq->hang_until_ms = now_ms + SQ_HANG_MS;
        }
    } else {
        if (p > sq->floor_db + margin - SQ_CLOSE_DB) {
            sq->hang_until_ms = now_ms + SQ_HANG_MS;
        } else if ((int32_t)(now_ms - sq->hang_until_ms) >= 0) {
            sq->open = false;
        }
    }
    return sq->open;
}

/* ---- receiver --------------------------------------------------------- */

#define DISC_SCALE ((float)WALKIE_IQ_RATE / 4.0f / (2 * PI_F * WALKIE_FDEV_HZ))
#define SUB_DECIM  16
#define SUB_RATE   ((float)WALKIE_IQ_RATE / 4 / 2 / SUB_DECIM)
#define SUB_STEP   64
#define CIC_IN     4096.0f
/* Both DC blocks below. */
#define DC_BLOCK_HZ 20.0f

void walkie_rx_init(walkie_rx_t *rx)
{
    memset(rx, 0, sizeof *rx);

    /* 7 kHz low-pass at 125 kS/s: the 12.5 kHz channel plus Carson margin. */
    const float fc = 7000.0f / WALKIE_IQ_RATE;
    float sum = 0;
    for (int k = 0; k < WALKIE_FIR_TAPS; k++) {
        float m = (float)k - (WALKIE_FIR_TAPS - 1) / 2.0f;
        float s = (m == 0) ? 2 * fc : sinf(2 * PI_F * fc * m) / (PI_F * m);
        float w = 0.54f - 0.46f * cosf(2 * PI_F * (float)k / (WALKIE_FIR_TAPS - 1));
        rx->h[k] = s * w;
        sum += rx->h[k];
    }
    for (int k = 0; k < WALKIE_FIR_TAPS; k++) {
        rx->h[k] /= sum;
    }

    const float fs1 = (float)WALKIE_IQ_RATE / 4;
    bq_lowpass(&rx->lp5[0], fs1, 5000, BW4_Q1);
    bq_lowpass(&rx->lp5[1], fs1, 5000, BW4_Q2);

    const float fs2 = fs1 / 2;
    emph_coeffs(fs2, &rx->de_a, &rx->de_g);
    bq_highpass(&rx->hp[0], fs2, 300, BW4_Q1);
    bq_highpass(&rx->hp[1], fs2, 300, BW4_Q2);
    bq_lowpass(&rx->lp34, fs2, 3400, 0.7071f);

    for (int i = 0; i < WALKIE_SUB_N; i++) {
        rx->win[i] = 0.5f - 0.5f * cosf(2 * PI_F * (float)i / (WALKIE_SUB_N - 1));
    }
    walkie_dcs_rx_init(&rx->dcs, SUB_RATE, DC_BLOCK_HZ);
}

/* Hann-windowed Goertzel over the last WALKIE_SUB_N sub-audio samples, at the
 * exact frequency of every tone. */
static void ctcss_update(walkie_rx_t *rx)
{
    float p[WALKIE_CTCSS_TONES];
    float x[WALKIE_SUB_N];
    int w = rx->sub_wr;
    float mean = 0;
    for (int i = 0; i < WALKIE_SUB_N; i++) {
        mean += rx->sub[i];
    }
    mean /= WALKIE_SUB_N;
    for (int i = 0; i < WALKIE_SUB_N; i++) {
        x[i] = (rx->sub[(w + i) % WALKIE_SUB_N] - mean) * rx->win[i];
    }

    int best = 0;
    for (int t = 0; t < WALKIE_CTCSS_TONES; t++) {
        float f = (float)k_ctcss[t] / 10.0f;
        float coef = 2 * cosf(2 * PI_F * f / SUB_RATE);
        float s1 = 0;
        float s2 = 0;
        for (int i = 0; i < WALKIE_SUB_N; i++) {
            float s0 = x[i] + coef * s1 - s2;
            s2 = s1;
            s1 = s0;
        }
        p[t] = s1 * s1 + s2 * s2 - coef * s1 * s2;
        if (p[t] > p[best]) {
            best = t;
        }
    }

    /* Everything not next to the winner is the noise the winner must clear. */
    float fb = (float)k_ctcss[best] / 10.0f;
    float far = 0;
    int nfar = 0;
    for (int t = 0; t < WALKIE_CTCSS_TONES; t++) {
        float d = (float)k_ctcss[t] / 10.0f - fb;
        if (d < 0) {
            d = -d;
        }
        if (d >= 10.0f) {
            far += p[t];
            nfar++;
        }
    }
    far = nfar ? far / (float)nfar : 0;

    /* A = 2|X| / sum(w), and sum of a Hann window is N/2. */
    float amp = 4.0f * sqrtf(p[best]) / WALKIE_SUB_N;
    rx->best_amp = amp;
    bool hit = amp >= 0.02f && p[best] >= 10.0f * far;

    if (hit && rx->cand == best + 1) {
        if (rx->cand_hits < 8) {
            rx->cand_hits++;
        }
    } else if (hit) {
        rx->cand = best + 1;
        rx->cand_hits = 1;
    } else if (rx->cand_hits > 0) {
        rx->cand_hits--;
    }
    if (rx->cand_hits >= 2) {
        rx->heard = rx->cand;
        rx->heard_amp = amp;
    } else if (rx->cand_hits == 0) {
        rx->heard = 0;
        rx->cand = 0;
        rx->heard_amp = 0;
    }
}

/* Third-order CIC, 16:1, on integers so the integrators wrap harmlessly. */
static void sub_push(walkie_rx_t *rx, float x)
{
    if (x > 4) {
        x = 4;
    }
    if (x < -4) {
        x = -4;
    }
    uint32_t v = (uint32_t)(int32_t)lrintf(x * CIC_IN);
    rx->ci[0] += v;
    rx->ci[1] += rx->ci[0];
    rx->ci[2] += rx->ci[1];
    if (++rx->cdec < SUB_DECIM) {
        return;
    }
    rx->cdec = 0;

    uint32_t a = rx->ci[2];
    uint32_t b = a - rx->cc[0];
    rx->cc[0] = a;
    uint32_t c = b - rx->cc[1];
    rx->cc[1] = b;
    uint32_t d = c - rx->cc[2];
    rx->cc[2] = c;
    float y = (float)(int32_t)d / (CIC_IN * 4096.0f);

    walkie_dcs_rx_push(&rx->dcs, y);
    rx->sub[rx->sub_wr] = y;
    rx->sub_wr = (rx->sub_wr + 1) % WALKIE_SUB_N;
    if (rx->sub_count < WALKIE_SUB_N) {
        rx->sub_count++;
    }
    if (++rx->sub_since >= SUB_STEP) {
        rx->sub_since = 0;
        if (rx->sub_count == WALKIE_SUB_N) {
            ctcss_update(rx);
        }
    }
}

/* 15.625 kS/s demodulated audio `a` (1.0 = 2.5 kHz) -> the code, voice filters,
 * 16 kHz out. */
static size_t rx_voice(walkie_rx_t *rx, float a, int16_t *out, size_t n_out, size_t out_max)
{
    const float step = (float)WALKIE_IQ_RATE / 8 / WALKIE_AUDIO_RATE;
    sub_push(rx, a);

    float v = rx->de_g * a + rx->de_a * rx->de_y1;
    rx->de_y1 = v;
    v = bq_run(&rx->hp[1], bq_run(&rx->hp[0], v));
    v = bq_run(&rx->lp34, v);

    rx->r_y0 = rx->r_y1;
    rx->r_y1 = v;
    while (rx->r_t < 1.0f) {
        float y = rx->r_y0 + (rx->r_y1 - rx->r_y0) * rx->r_t;
        rx->r_t += step;
        if (n_out < out_max) {
            if (y > 1) {
                y = 1;
            }
            if (y < -1) {
                y = -1;
            }
            out[n_out++] = (int16_t)lrintf(y * 32767.0f);
        }
    }
    rx->r_t -= 1.0f;
    return n_out;
}

size_t walkie_rx_process(walkie_rx_t *rx, const int16_t *iq, size_t pairs, int16_t *out, size_t out_max)
{
    size_t n_out = 0;

    for (size_t n = 0; n < pairs; n++) {
        float i = (float)iq[2 * n] * (1.0f / 32768.0f);
        float q = (float)iq[2 * n + 1] * (1.0f / 32768.0f);

        rx->buf_i[rx->wr] = rx->buf_i[rx->wr + WALKIE_FIR_TAPS] = i;
        rx->buf_q[rx->wr] = rx->buf_q[rx->wr + WALKIE_FIR_TAPS] = q;
        rx->wr = (rx->wr + 1) % WALKIE_FIR_TAPS;
        if (++rx->dec < 4) {
            continue;
        }
        rx->dec = 0;

        const float *bi = rx->buf_i + rx->wr;
        const float *bq = rx->buf_q + rx->wr;
        float fi = 0;
        float fq = 0;
        for (int k = 0; k < WALKIE_FIR_TAPS; k++) {
            fi += rx->h[k] * bi[k];
            fq += rx->h[k] * bq[k];
        }
        rx->pw += (double)(fi * fi + fq * fq);
        rx->pn++;

        /* z[n] * conj(z[n-1]): the phase step is the instantaneous frequency. */
        float re = fi * rx->prev_i + fq * rx->prev_q;
        float im = fq * rx->prev_i - fi * rx->prev_q;
        rx->prev_i = fi;
        rx->prev_q = fq;
        float d = atan2f(im, re) * DISC_SCALE;

        /* A carrier offset is a constant here; take it out. */
        float dc = d - rx->dc_x1 + 0.99598f * rx->dc_y1;
        rx->dc_x1 = d;
        rx->dc_y1 = dc;

        float a = bq_run(&rx->lp5[1], bq_run(&rx->lp5[0], dc));
        rx->half ^= 1;
        if (rx->half) {
            continue;   /* every second sample: 15.625 kS/s */
        }
        n_out = rx_voice(rx, a, out, n_out, out_max);
    }
    return n_out;
}

/* The chip's discriminator reads 65536 per turn per 31.25 kS/s sample;
 * DISC_SCALE's units are 2.5 kHz of deviation. */
#define FM_UNIT (65536.0f * WALKIE_FDEV_HZ / ((float)WALKIE_IQ_RATE / 4))
/* The same 20 Hz DC block at half the rate. */
#define FM_DC_POLE (0.99598f * 0.99598f)

size_t walkie_rx_process_fm(walkie_rx_t *rx, const int16_t *disc, size_t n, int16_t *out, size_t out_max)
{
    size_t n_out = 0;
    for (size_t k = 0; k < n; k++) {
        float d = (float)disc[k] * (1.0f / FM_UNIT);
        float dc = d - rx->dc_x1 + FM_DC_POLE * rx->dc_y1;
        rx->dc_x1 = d;
        rx->dc_y1 = dc;
        n_out = rx_voice(rx, dc, out, n_out, out_max);
    }
    return n_out;
}

void walkie_rx_add_power(walkie_rx_t *rx, double sum, uint32_t n)
{
    rx->pw += sum * (1.0 / (32768.0 * 32768.0));
    rx->pn += n;
}

float walkie_rx_power_db(walkie_rx_t *rx)
{
    if (!rx->pn) {
        return -120;
    }
    float p = (float)(rx->pw / rx->pn);
    rx->pw = 0;
    rx->pn = 0;
    return 10.0f * log10f(p + 1e-12f);
}

int walkie_rx_code_heard(const walkie_rx_t *rx)
{
    const int dcs = walkie_dcs_rx_heard(&rx->dcs);
    return dcs >= 0 ? WALKIE_CTCSS_TONES + 1 + dcs : rx->heard;
}
float walkie_rx_ctcss_level(const walkie_rx_t *rx)
{
    return rx->best_amp;
}

/* ---- transmitter ------------------------------------------------------ */

#define TX_PEAK       0.90f
#define TX_TONE_LEVEL 0.12f
/* 500 Hz of deviation: an analogue PMR446 radio opens for it every time (from
 * V1's LR2021). */
#define TX_DCS_LEVEL  0.20f
#define TX_DCS_PEAK   0.21f     /* its low-pass overshoots by 4 % */
#define TX_DCS_LP_HZ  250.0f
#define TX_TAIL       (WALKIE_AUDIO_RATE * 180 / 1000)

void walkie_tx_init(walkie_tx_t *tx, int code)
{
    memset(tx, 0, sizeof *tx);
    bq_highpass(&tx->hp[0], WALKIE_AUDIO_RATE, 300, BW4_Q1);
    bq_highpass(&tx->hp[1], WALKIE_AUDIO_RATE, 300, BW4_Q2);
    emph_coeffs(WALKIE_AUDIO_RATE, &tx->pre_a, &tx->pre_g);
    tx->gain = 4.0f;
    tx->y = 1.0f;

    int dhz = walkie_ctcss_dhz(code);
    tx->tone_amp = dhz ? TX_TONE_LEVEL : 0;
    tx->tone_step = 2.0f * PI_F * ((float)dhz / 10.0f) / WALKIE_AUDIO_RATE;
    tx->vmax = TX_PEAK - tx->tone_amp;

    const int dcs = walkie_code_dcs(code);
    tx->tail = -1;
    if (dcs) {
        tx->dcs_word = walkie_dcs_word(dcs);
        bq_lowpass(&tx->dcs_lp, WALKIE_AUDIO_RATE, TX_DCS_LP_HZ, 0.7071f);
        tx->vmax = TX_PEAK - TX_DCS_PEAK;
    }
}

void walkie_tx_set_gain(walkie_tx_t *tx, float gain)
{
    tx->gain = gain;
}

void walkie_tx_push(walkie_tx_t *tx, const int16_t *pcm, size_t n)
{
    for (size_t k = 0; k < n; k++) {
        float x = (float)pcm[k] * (1.0f / 32768.0f) * tx->gain;
        x = bq_run(&tx->hp[1], bq_run(&tx->hp[0], x));
        float e = (x - tx->pre_a * tx->pre_x1) / tx->pre_g;
        tx->pre_x1 = x;
        /* Soft limiter: transparent for speech, hard ceiling for a shout. */
        e = tx->vmax * tanhf(e / tx->vmax);

        if (tx->count == WALKIE_TX_RING) {
            tx->head = (tx->head + 1) % WALKIE_TX_RING;
            tx->count--;
        }
        tx->ring[(tx->head + tx->count) % WALKIE_TX_RING] = e;
        tx->count++;
    }
}

int walkie_tx_queued(const walkie_tx_t *tx)
{
    return tx->count;
}

bool walkie_tx_finish(walkie_tx_t *tx)
{
    if (!tx->dcs_word) {
        return true;
    }
    if (tx->tail < 0) {
        tx->tail = TX_TAIL;
        tx->tone_phase = 0;
        tx->tone_step = 2.0f * PI_F * WALKIE_DCS_BAUD / WALKIE_AUDIO_RATE;
    }
    return tx->tail == 0;
}

static void tone_advance(walkie_tx_t *tx)
{
    tx->tone_phase += tx->tone_step;
    if (tx->tone_phase > 2.0f * PI_F) {
        tx->tone_phase -= 2.0f * PI_F;
    }
}

/* The next sample of the DCS word, or of the turn-off tone after it. */
static float dcs_next(walkie_tx_t *tx)
{
    float x;
    if (tx->tail < 0) {
        const int bit = WALKIE_DCS_BITS - 1 - (int)tx->dcs_bit;
        x = tx->dcs_word >> bit & 1u ? 1.0f : -1.0f;
        tx->dcs_bit += WALKIE_DCS_BAUD / WALKIE_AUDIO_RATE;
        if (tx->dcs_bit >= WALKIE_DCS_BITS) {
            tx->dcs_bit -= WALKIE_DCS_BITS;
        }
    } else {
        x = sinf(tx->tone_phase);
        tone_advance(tx);
        if (tx->tail > 0) {
            tx->tail--;
        }
    }
    return TX_DCS_LEVEL * bq_run(&tx->dcs_lp, x);
}

/* The next voice sample with the code on it. A tone is at most 250 Hz: one
 * sine a sample and a straight line between them is as good as one a bit. */
static float tx_next(walkie_tx_t *tx)
{
    float v = 0;
    if (tx->count) {
        v = tx->ring[tx->head];
        tx->head = (tx->head + 1) % WALKIE_TX_RING;
        tx->count--;
    } else {
        tx->underruns++;
    }
    if (tx->tone_amp > 0) {
        v += tx->tone_amp * sinf(tx->tone_phase);
        tone_advance(tx);
    }
    if (tx->dcs_word) {
        v += dcs_next(tx);
    }
    return v;
}

void walkie_tx_pull(walkie_tx_t *tx, uint8_t *out, size_t nbytes)
{
    const float inc = (float)WALKIE_AUDIO_RATE / WALKIE_BIT_RATE;
    /* 100,000 rounds a second: the state stays in registers. */
    float phase = tx->phase;
    float prev = tx->prev;
    float cur = tx->cur;
    float s1 = tx->s1;
    float s2 = tx->s2;
    float y = tx->y;

    for (size_t b = 0; b < nbytes; b++) {
        uint32_t byte = 0;
        for (int bit = 0; bit < 8; bit++) {
            phase += inc;
            if (phase >= 1.0f) {        /* inc < 1: never two samples a bit */
                phase -= 1.0f;
                prev = cur;
                cur = tx_next(tx);
            }
            /* Second-order sigma-delta, one bit out. */
            s1 += prev + (cur - prev) * phase - y;
            s2 += s1 - y;
            const bool up = s2 >= 0;
            y = up ? 1.0f : -1.0f;
            byte = byte << 1 | (uint32_t)up;
        }
        out[b] = (uint8_t)byte;
    }

    tx->phase = phase;
    tx->prev = prev;
    tx->cur = cur;
    tx->s1 = s1;
    tx->s2 = s2;
    tx->y = y;
}
