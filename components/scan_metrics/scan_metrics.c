#include "scan_metrics.h"

#include <math.h>

/* ---------------------------------------------------------------- smoothing */

void scan_ema_reset(scan_ema_t *e)
{
    if (!e) {
        return;
    }
    e->value = 0.0f;
    e->seeded = false;
}

float scan_ema_push(scan_ema_t *e, float sample, float alpha)
{
    if (!e) {
        return sample;
    }

    /* A filter is not a place to reject input. Clamp and carry on. */
    if (!(alpha >= 0.0f)) {
        alpha = 0.0f;   /* also catches NaN */
    }
    if (alpha > 1.0f) {
        alpha = 1.0f;
    }

    if (!e->seeded) {
        /* Seed with the reading, never with zero — see the header. */
        e->value = sample;
        e->seeded = true;
        return e->value;
    }

    e->value += alpha * (sample - e->value);
    return e->value;
}

/* ---------------------------------------------------------------- distance */

float scan_distance_m(int rssi_dbm, int tx_power_1m_dbm, float path_loss_exp)
{
    /* An exponent at or below zero would invert or explode the model. Fall back
     * to the indoor default rather than returning a nonsense distance. */
    if (!(path_loss_exp > 0.1f)) {
        path_loss_exp = SCAN_PLE_INDOOR;
    }

    float ratio = (float)(tx_power_1m_dbm - rssi_dbm) / (10.0f * path_loss_exp);
    float d = powf(10.0f, ratio);

    /* Stronger than the 1 m reference means closer than a metre, not negative. */
    if (!(d >= 0.0f)) {
        d = 0.0f;    /* NaN-safe */
    }
    return d;
}

/* ------------------------------------------------------- channel  crowding */

int scan_chan_center_mhz(int channel)
{
    if (channel >= 1 && channel <= 13) {
        return 2407 + 5 * channel;
    }
    /* 14 is the Japanese outlier: 12 MHz above 13, not 5. The formula does not
     * reach it, and pretending it does is a classic off-by-7-MHz. */
    if (channel == 14) {
        return 2484;
    }
    return 0;
}

float scan_chan_overlap(int channel, scan_sec_t sec, int victim)
{
    int ec = scan_chan_center_mhz(channel);
    int vc = scan_chan_center_mhz(victim);
    if (ec == 0 || vc == 0) {
        return 0.0f;
    }

    /* The 40 MHz block is centred on the boundary between the two halves, i.e.
     * 10 MHz to whichever side the secondary sits — NOT on the primary. */
    int half = SCAN_CHAN_WIDTH_MHZ / 2;                 /* 11 */
    if (sec == SCAN_SEC_ABOVE) {
        ec += 10;
        half = SCAN_CHAN_WIDTH_MHZ;
    } else if (sec == SCAN_SEC_BELOW) {
        ec -= 10;
        half = SCAN_CHAN_WIDTH_MHZ;
    }

    int elo = ec - half;
    int ehi = ec + half;
    int vlo = vc - SCAN_CHAN_WIDTH_MHZ / 2;
    int vhi = vc + SCAN_CHAN_WIDTH_MHZ / 2;

    int lo = elo > vlo ? elo : vlo;
    int hi = ehi < vhi ? ehi : vhi;
    int overlap = hi - lo;
    if (overlap <= 0) {
        return 0.0f;
    }
    if (overlap >= SCAN_CHAN_WIDTH_MHZ) {
        return 1.0f;
    }

    return (float)overlap / (float)SCAN_CHAN_WIDTH_MHZ;
}

float scan_channel_noise_dbm(const scan_ap_t *aps, size_t n, int victim)
{
    if (scan_chan_center_mhz(victim) == 0) {
        return SCAN_NOISE_FLOOR;
    }

    /* Sum in linear milliwatts. Averaging dBm would be meaningless: two APs at
     * -60 dBm together are -57, not -60. */
    double total_mw = 0.0;
    for (size_t i = 0; aps && i < n; i++) {
        float frac = scan_chan_overlap(aps[i].channel, (scan_sec_t)aps[i].sec, victim);
        if (frac <= 0.0f) {
            continue;
        }
        total_mw += (double)frac * pow(10.0, (double)aps[i].rssi / 10.0);
    }

    if (total_mw <= 0.0) {
        return SCAN_NOISE_FLOOR;
    }

    float dbm = (float)(10.0 * log10(total_mw));
    /* A single very weak AP can compute below the floor; clamping keeps every
     * channel on one comparable scale. */
    return dbm < SCAN_NOISE_FLOOR ? SCAN_NOISE_FLOOR : dbm;
}

size_t scan_channel_rank(const scan_ap_t *aps, size_t n, bool allow_13, int *out, size_t out_len)
{
    if (!out || out_len == 0) {
        return 0;
    }

    /* 14 is never a recommendation: Japan-only and 802.11b-only. */
    const int last = allow_13 ? 13 : 11;

    int chans[13];
    float score[13];
    size_t count = 0;
    for (int ch = 1; ch <= last; ch++) {
        chans[count] = ch;
        score[count] = scan_channel_noise_dbm(aps, n, ch);
        count++;
    }

    /* Insertion sort: quietest first, and stable, so equally clear channels come
     * back in ascending order instead of an arbitrary one. Thirteen elements
     * never justify anything cleverer. */
    for (size_t i = 1; i < count; i++) {
        float sk = score[i];
        int ck = chans[i];
        size_t j = i;
        while (j > 0 && score[j - 1] > sk) {
            score[j] = score[j - 1];
            chans[j] = chans[j - 1];
            j--;
        }
        score[j] = sk;
        chans[j] = ck;
    }

    size_t written = count < out_len ? count : out_len;
    for (size_t i = 0; i < written; i++) {
        out[i] = chans[i];
    }
    return written;
}
