/* sx1262_fm_dsp.h has the contract; docs/apps/WALKIE.md the measurements. */
#include "sx1262_fm_dsp.h"

#include <math.h>
#include <string.h>

/* ---- receive ---------------------------------------------------------- */

#define BUSY_DB 4.0f

bool sx_fm_busy(sx_fm_floor_t *f, float dbm)
{
    if (!f->primed) {
        /* A channel already in use when the app opens is not the floor: the
         * chip's own noise in this filter reads -121 to -127 dBm. */
        f->floor = dbm < -115.0f ? dbm : -115.0f;
        f->primed = true;
    }
    if (dbm > f->floor + BUSY_DB) {
        return true;
    }
    f->floor += (dbm < f->floor ? 0.3f : 0.03f) * (dbm - f->floor);
    return false;
}

void sx_fm_rejected(sx_fm_floor_t *f, float dbm)
{
    f->floor += 0.2f * (dbm - f->floor);
}

/* The attenuation the best reception was measured at: at 4.5 dB the edge is
 * too flat, at 25 dB voice peaks fall into the noise. */
#define EDGE_DB 11.0f

int sx_fm_pick(float centre, const float at[SX_FM_PROBES], float floor)
{
    /* Past the edge a carrier is gone, and what is left is the floor. Noise, or
     * a neighbour's splatter, reads much the same everywhere. */
    const float over = centre - floor;
    const float beyond = centre - 0.5f * (at[SX_FM_PROBES - 2] + at[SX_FM_PROBES - 1]);
    if (over < BUSY_DB || beyond < fmaxf(3.5f, fminf(12.0f, 0.7f * over))) {
        return 0;
    }
    float want = 0.6f * over;
    if (want > EDGE_DB) {
        want = EDGE_DB;
    }
    float before = 0.0f;
    int hz = SX_FM_PROBE_HZ(0) - 1000;
    for (int i = 0; i < SX_FM_PROBES; i++) {
        const float lost = centre - at[i];
        if (lost >= want) {
            /* Gone a kilohertz early means a carrier below the channel. */
            if (i == 0 && lost >= 2.0f * EDGE_DB) {
                return 0;
            }
            const float span = lost - before;
            return hz + (int)(1000.0f * (span > 0.1f ? (want - before) / span : 1.0f));
        }
        before = lost > 0.0f ? lost : 0.0f;
        hz = SX_FM_PROBE_HZ(i);
    }
    return 0;
}

/* The filter's edge at EDGE_DB: 7.3 dB a kilohertz (measured). */
#define HZ_PER_DB  137.0f
#define FM16_PER_HZ (65536.0f / 31250.0f)
#define OUT_RATE   15625.0f

void sx_fm_rx_init(sx_fm_rx_t *rx)
{
    memset(rx, 0, sizeof *rx);
}

size_t sx_fm_rx(sx_fm_rx_t *rx, float dbm, int16_t out[2])
{
    if (!rx->primed) {
        rx->primed = true;
        rx->mean = dbm;
    }
    /* Slow enough (6 Hz) to leave the 67 Hz tone alone. */
    rx->mean += (2.0f * 3.14159265f * 6.0f / SX_FM_RX_RATE) * (dbm - rx->mean);
    float x = (dbm - rx->mean) * HZ_PER_DB * FM16_PER_HZ;
    /* Nobody deviates 5 kHz: that is a peak falling off the edge. */
    const float peak = 5000.0f * FM16_PER_HZ;
    x = fminf(fmaxf(x, -peak), peak);

    size_t n = 0;
    while (rx->phase < 1.0f && n < 2) {
        out[n++] = (int16_t)lrintf(rx->prev + (x - rx->prev) * rx->phase);
        rx->phase += SX_FM_RX_RATE / OUT_RATE;
    }
    rx->phase -= 1.0f;
    rx->prev = x;
    return n;
}

float sx_fm_sum_db(float a, float b)
{
    return 10.0f * log10f(powf(10.0f, a / 10.0f) + powf(10.0f, b / 10.0f));
}

double sx_fm_power(float dbm)
{
    /* The app shows dB under full scale; -40 dBm is ours. */
    return 32768.0 * 32768.0 * pow(10.0, ((double)dbm + 40.0) / 10.0);
}

/* ---- transmit --------------------------------------------------------- */

#define TX_TAPS   (8 * SX_FM_TX_BYTES)
#define TX_CUT    (4500.0f / 100000.0f)      /* cycles a bit: the voice ends at 3.4 kHz */
#define TX_STEPS  (2500.0f * 33554432.0f / 32000000.0f)
#define PI_F      3.14159265f

void sx_fm_tx_init(sx_fm_tx_t *tx)
{
    memset(tx, 0, sizeof *tx);
    float h[TX_TAPS];
    float sum = 0.0f;
    for (int k = 0; k < TX_TAPS; k++) {
        const float m = (float)k - (TX_TAPS - 1) / 2.0f;
        const float w = 0.54f - 0.46f * cosf(2.0f * PI_F * (float)k / (TX_TAPS - 1));
        h[k] = w * sinf(2.0f * PI_F * TX_CUT * m) / (PI_F * m);     /* m is never 0: even length */
        sum += h[k];
    }
    for (int b = 0; b < SX_FM_TX_BYTES; b++) {
        for (int v = 0; v < 256; v++) {
            float s = 0.0f;
            for (int k = 0; k < 8; k++) {
                s += (v >> k) & 1 ? h[8 * b + k] : -h[8 * b + k];
            }
            tx->part[b][v] = s * TX_STEPS / sum;
        }
    }
    /* Alternating bits are a silent carrier. */
    tx->hi = tx->lo = 0xAAAAAAAAAAAAAAAAull;
}

size_t sx_fm_tx(sx_fm_tx_t *tx, uint8_t bits, int16_t out[2])
{
    size_t n = 0;
    int left = 8;
    while (left > 0) {
        /* Up to the next value's last bit in one go. */
        const int due = SX_FM_TX_BITS - tx->due;
        const int k = left < due ? left : due;
        left -= k;
        tx->hi = tx->hi << k | tx->lo >> (64 - k);
        tx->lo = tx->lo << k | ((uint32_t)bits >> left & ((1u << k) - 1u));
        tx->due += k;
        if (tx->due < SX_FM_TX_BITS) {
            break;
        }
        tx->due = 0;
        float s = 0.0f;
        uint64_t w = tx->lo;
        for (int b = 0; b < SX_FM_TX_BYTES; b++) {
            if (b == 8) {
                w = tx->hi;
            }
            s += tx->part[b][w & 0xFFu];
            w >>= 8;
        }
        out[n++] = (int16_t)lrintf(s);
    }
    return n;
}
