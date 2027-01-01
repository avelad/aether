/*
 * FSK level runs from baseband: what the CC1101 puts on GDO0, made on the P4
 * from the stream of the LR2021 (board_iq.h) or of V1's SX1262 (sx1262_band.h),
 * which have no pin with the bit on it. Plain C, tested on the host (test/host/test_fsk_slicer.c).
 *
 *   250 kS/s int8 I/Q
 *   -> narrow deviations only (<= FSK_NARROW_DEV_HZ): second-order CIC, 4:1
 *   -> z[n] * conj(z[n-1]), summed over a few samples: its angle is the
 *      frequency, its length against the power says how steady it is
 *   -> a carrier while that ratio stays high: noise turns at random, so this is
 *      an FM squelch, and it needs no level, which the stream does not carry
 *   -> the level against the middle of the two tones, which follows both, so a
 *      transmitter off frequency is sliced about its own centre
 *
 * Without a carrier the level is low, and a low run of 20 ms goes out as it
 * stands: the end of a frame, as from the OOK slicers.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FSK_SLICER_RATE_HZ 250000u
#define FSK_NARROW_DEV_HZ  12000u /* where the CC1101 goes from FM238 to FM476 */
#define FSK_SLICER_HOLD    96u    /* samples the level waits for the carrier's verdict */
#define FSK_SLICER_SUM_MAX 8u

/* Signed microseconds, positive = the upper tone. */
typedef void (*fsk_slicer_run_cb)(int32_t run_us, void *ctx);

typedef struct {
    fsk_slicer_run_cb emit;
    void *ctx;
    bool narrow;
    uint32_t sample_us; /* after the decimation */
    uint32_t sum_n;
    float dev;          /* the nominal deviation, in turns per sample */
    float on, off;      /* the steadiness that opens and closes the carrier */
    /* The decimator. */
    int32_t ci[2][2], cc[2][2];
    uint32_t cdec;
    /* The sums. */
    int32_t pi, pq;
    int32_t re[FSK_SLICER_SUM_MAX], im[FSK_SLICER_SUM_MAX], pw[FSK_SLICER_SUM_MAX];
    int32_t sre, sim, spw; /* whole numbers: they never drift */
    uint32_t at;
    /* The carrier. */
    float steady;
    bool carrier;
    uint32_t turning; /* samples since the steadiness asked for the other state */
    /* The frequency, held back until the carrier has been judged. */
    float hold[FSK_SLICER_HOLD];
    uint32_t held;
    uint32_t skip; /* of what is held, the noise from before the carrier */
    /* The two tones, turns per sample. */
    float hi, lo;
    bool level;
    uint32_t run; /* samples */
} fsk_slicer_t;

void fsk_slicer_init(fsk_slicer_t *s, uint32_t deviation_hz, fsk_slicer_run_cb emit, void *ctx);
/* The stream broke: what was being received ends here. */
void fsk_slicer_restart(fsk_slicer_t *s);
/* `pairs` interleaved I, Q. */
void fsk_slicer_feed(fsk_slicer_t *s, const int8_t *iq, uint32_t pairs);

#ifdef __cplusplus
}
#endif
