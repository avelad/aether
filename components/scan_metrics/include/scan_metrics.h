/*
 * scan_metrics — the arithmetic behind the BLE and Wi-Fi analysers.
 *
 * Pure C: no LVGL, no ESP-IDF, no radio. Host-tested next to alarm_sched,
 * conv_engine, cal_dates and chrono, for the same reason they are — every one of
 * these is a small formula that is easy to get subtly wrong and impossible to
 * eyeball on a device.
 *
 * Three jobs, all shared between app_ble and app_wifi:
 *
 *   - SMOOTHING. Raw RSSI jumps ten dB between consecutive advertisements from
 *     a stationary device. An exponential moving average settles it. The trap is
 *     the first sample: seed the filter with zero and every device is born at
 *     0 dBm and crawls down to its real value over a second of screen time, so
 *     scan_ema_push() seeds with the reading itself.
 *
 *   - DISTANCE. The log-distance path-loss model, which is what every BLE
 *     analyser uses and what nothing can do better from RSSI alone. It is an
 *     ESTIMATE with error measured in metres: reflections, bodies and antenna
 *     orientation all move it. Callers must present it as approximate.
 *
 *   - CHANNEL CROWDING. Wi-Fi channels in 2.4 GHz overlap — that is the whole
 *     point of the analyser's channel view. Counting APs per channel is the
 *     naive answer and it is wrong: an AP on channel 4 interferes with channel 6
 *     nearly as much as one sitting on 6. This weights by actual spectral
 *     overlap and by power, so the recommendation is defensible.
 *
 * 2.4 GHz only, deliberately: the C6 has no other band. See PHASE5-ANALYSIS
 * §10.1 — 80/160/320 MHz exist solely in 5 and 6 GHz and can never be observed
 * on this board.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---------------------------------------------------------------- smoothing */

/* An EMA that knows whether it has ever seen a sample. Zero-initialise it
 * (`scan_ema_t e = {0};`) and the first push seeds rather than averages. */
typedef struct {
    float value;
    bool  seeded;
} scan_ema_t;

/* Feed one sample. `alpha` is the weight of the NEW sample, 0..1: higher reacts
 * faster and jitters more. 0.25 is a reasonable default for advertisements
 * arriving every few hundred ms. Returns the updated average.
 *
 * The first call returns `sample` exactly — see the header comment. Out-of-range
 * alpha is clamped rather than rejected, because a filter is not a place to fail
 * a scan. */
float scan_ema_push(scan_ema_t *e, float sample, float alpha);

/* Forget everything, as when a device disappears and comes back. */
void scan_ema_reset(scan_ema_t *e);

/* ---------------------------------------------------------------- distance */

/* Typical path-loss exponents. Free space is 2.0; walls, furniture and people
 * push it up. These are the values the UI should offer, not magic numbers
 * scattered through app code. */
#define SCAN_PLE_FREE_SPACE   2.0f
#define SCAN_PLE_INDOOR_OPEN  2.4f
#define SCAN_PLE_INDOOR       2.7f   /* the sensible default */
#define SCAN_PLE_CLUTTERED    3.2f

/* Log-distance path loss:  d = 10 ^ ((tx_power_1m - rssi) / (10 * n))
 *
 * `tx_power_1m` is the device's measured power at one metre, in dBm — negative,
 * typically around -59. iBeacon and Eddystone BROADCAST this value, so use
 * theirs when you have it; otherwise a default is a guess and the answer
 * inherits that guess.
 *
 * Returns metres, always >= 0. A reading stronger than tx_power_1m yields a
 * distance under a metre rather than a negative one. */
float scan_distance_m(int rssi_dbm, int tx_power_1m_dbm, float path_loss_exp);

/* ------------------------------------------------------- channel  crowding */

/* Centre frequency in MHz for a 2.4 GHz channel, or 0 if the channel is not one
 * that exists. Channels 1-13 are 2407 + 5*ch; channel 14 is the Japanese
 * outlier at 2484 and does NOT follow the formula. */
int scan_chan_center_mhz(int channel);

/* Where an AP's secondary channel sits, mirroring esp_wifi's `second` field so
 * no translation table stands between the driver and this code.
 *
 * Width is DERIVED from this rather than stored beside it: a 40 MHz emission is
 * 40 MHz precisely because it has a secondary half, and storing both invites the
 * impossible state of "40 MHz wide, no secondary". */
typedef enum {
    SCAN_SEC_NONE  = 0,   /* 20 MHz, centred on the primary */
    SCAN_SEC_ABOVE = 1,   /* HT40+, the 40 MHz block sits 10 MHz above primary */
    SCAN_SEC_BELOW = 2,   /* HT40-, 10 MHz below */
} scan_sec_t;

/* A 2.4 GHz channel is 22 MHz wide — the 802.11 figure, not the 20 MHz of the
 * OFDM subcarriers. The distinction decides real advice: at 20 MHz, channels
 * four apart would abut exactly and the rater would happily suggest channel 5
 * beside a loud AP on channel 1. At 22 MHz they overlap by 2 MHz, which is why
 * 1/6/11 is the only clean triple in the band and 1/5/9/13 is not. */
#define SCAN_CHAN_WIDTH_MHZ 22

/* How much of the channel `victim` is covered by a transmission whose primary
 * is `channel` with secondary placement `sec`. Returns 0.0 .. 1.0.
 *
 * This is the number that makes the channel view honest: same channel is 1.0,
 * one away 0.77, three away 0.32, four away 0.09, five away 0.0 — and an HT40
 * AP reaches a whole channel further than a 20 MHz one, asymmetrically, which
 * is exactly the interference users cannot explain without a picture.
 *
 * A bonded HT40 block is modelled as 2 x 22 = 44 MHz, not 40, so that one width
 * convention runs through the whole file. Model it as exactly 40 and an HT40 AP
 * comes out covering LESS of its own primary channel than a 20 MHz AP would,
 * which is both physically wrong and a confusing thing to read off a graph. */
float scan_chan_overlap(int channel, scan_sec_t sec, int victim);

/* One observed access point, as much of it as the crowding maths needs. */
typedef struct {
    int8_t  channel;   /* primary channel, 1..14 */
    int8_t  rssi;      /* dBm, negative */
    uint8_t sec;       /* scan_sec_t */
} scan_ap_t;

/* Total interference seen on `victim`, in dBm, summing every AP's power scaled
 * by how much of the channel it actually covers.
 *
 * Powers are summed in linear milliwatts and converted back, which is the only
 * correct way — averaging dBm values is meaningless. Returns SCAN_NOISE_FLOOR
 * when nothing overlaps at all, so a clear channel has a finite, comparable
 * score instead of negative infinity. Lower is better. */
#define SCAN_NOISE_FLOOR (-100.0f)
float scan_channel_noise_dbm(const scan_ap_t *aps, size_t n, int victim);

/* Rank the usable channels from least to most crowded, writing at most
 * `out_len` channel numbers into `out`. Returns how many were written.
 *
 * `allow_13` includes channels 12 and 13, which are legal in Europe but not in
 * North America — a regulatory question the caller answers, not this file.
 * Channel 14 is never recommended: it is Japan-only and 802.11b-only. */
size_t scan_channel_rank(const scan_ap_t *aps, size_t n,
                         bool allow_13, int *out, size_t out_len);

#ifdef __cplusplus
}
#endif
