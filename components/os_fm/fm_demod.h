/*
 * Broadcast FM from complex baseband -- private to os_fm, portable, and run by
 * test/host/test_fm.c.
 *
 * In: 250,000 I/Q pairs a second, one signed byte each. Out: 48 kHz mono audio
 * with 50 us de-emphasis, the 57 kHz RDS subcarrier brought to zero at
 * 5208.33 pairs a second (fm_rds.h), and how far the 19 kHz pilot stands above
 * the empty gaps beside it. docs/apps/FM.md §3 has the chain and what it costs.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FM_BLOCK  512 /* pairs worked on at once */
#define FM_CH_N   24  /* taps: channel filter */
#define FM_HALF_N 24  /* halving to 125 kS/s */
#define FM_AU_N   104 /* audio, one of FM_AU_PHASES sets for each output */
#define FM_RDS_N  120 /* RDS */
/* 48 kHz out of 125 kHz. */
#define FM_AU_PHASES 48
#define FM_AU_DEN    125
/* The vector unit loads one vector past the last it uses. */
#define FM_PAD 8

#define FM_AUDIO_HZ 48000
/* What one fm_demod_run() of `bytes` can append, at most. */
#define FM_AUDIO_MAX(bytes) (((bytes) / 2 + FM_BLOCK) * 24 / 125 + 1)
#define FM_RDS_MAX(bytes)   ((((bytes) / 2 + FM_BLOCK) / 48 + 1) * 2)

typedef struct {
    /* Filter taps, Q15, 16-byte aligned: the struct must be too. */
    _Alignas(16) int16_t h_ch[FM_CH_N];
    _Alignas(16) int16_t h_half[FM_HALF_N];
    _Alignas(16) int16_t h_rds[FM_RDS_N];
    _Alignas(16) int16_t h_au[FM_AU_PHASES][FM_AU_N];
    float cosine[FM_AU_DEN], sine[FM_AU_DEN]; /* one turn in 125 steps: 1 kHz at 125 kS/s */
    int16_t cosine_q15[FM_AU_DEN], sine_q15[FM_AU_DEN];
    float deemph_k;

    /* Delay lines, history first. */
    int16_t ch_i[FM_CH_N + FM_BLOCK + FM_PAD], ch_q[FM_CH_N + FM_BLOCK + FM_PAD];
    int16_t disc[FM_HALF_N + FM_BLOCK + FM_PAD];
    int16_t mpx[FM_RDS_N + FM_BLOCK / 2 + FM_PAD];
    int16_t rds_i[2 * FM_RDS_N + FM_PAD], rds_q[2 * FM_RDS_N + FM_PAD];
    size_t fill;

    float prev_i, prev_q;
    float deemph, dc;
    uint32_t au_phase, rds_mix, rds_pos, rds_count;

    /* Pilot: 10 ms correlations at 17, 19 and 21 kHz, and their energies. */
    float corr[6];
    uint32_t corr_n;
    float pilot, gaps;
    uint32_t windows;
    float level, level_sum; /* the discriminator's mean, over the same windows */

    /* Where the next run appends; the caller empties them. */
    int16_t *audio;
    size_t audio_n, audio_cap;
    int16_t *rds;
    size_t rds_n, rds_cap;
} fm_demod_t;

/* Computes the taps: once per use of the radio, a few tens of ms. False when
 * there is no memory for its scratch. */
bool fm_demod_init(fm_demod_t *s);
/* Forgets the signal, not the taps: another station, or a gap. */
void fm_demod_reset(fm_demod_t *s);
void fm_demod_run(fm_demod_t *s, const int8_t *iq, size_t bytes);
/* The pilot over the gaps in dB since the last fm_demod_pilot_clear(). */
float fm_demod_pilot_db(const fm_demod_t *s);
/* Over the same time, how far the carrier is from the middle of the channel. */
float fm_demod_offset_hz(const fm_demod_t *s);
void fm_demod_pilot_clear(fm_demod_t *s);

#ifdef __cplusplus
}
#endif
