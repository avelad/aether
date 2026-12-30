/*
 * Walkie talkie signal chain: PMR446 channels, CTCSS and DCS, FM demodulation and the
 * 1-bit FSK modulator the board transmits. Pure C, no radio and no RTOS, so
 * the host tests can drive it with synthesised signals.
 *
 * RX: 125 kS/s int16 I,Q (board_lora_iq) -> 16 kHz mono int16 voice, or
 *     the board's own discriminator output at 15.625 kS/s (the LR2021's CPU,
 *     components/board/pram/fm_rx.h, or V1's SX1262, board_sx1262_fm.cpp) ->
 *     the same voice.
 * TX: 16 kHz mono int16 voice -> packed bits at 100 kbps, 2.5 kHz deviation.
 *
 * See docs/apps/WALKIE.md §3 and §4.
 */
#ifndef WALKIE_ENGINE_H
#define WALKIE_ENGINE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "walkie_dcs.h"

#ifdef __cplusplus
extern "C" {
#endif

#define WALKIE_CHANNELS    16
#define WALKIE_CTCSS_TONES 38
/* A code is a number, as the radios have it: 0 none, 1..38 a CTCSS tone,
 * 39..121 a DCS code. */
#define WALKIE_CODES       (WALKIE_CTCSS_TONES + WALKIE_DCS_CODES)

#define WALKIE_IQ_RATE    125000
#define WALKIE_AUDIO_RATE 16000
#define WALKIE_BIT_RATE   100000
#define WALKIE_FDEV_HZ    2500

/* Channel n (1..16) in Hz, 0 outside the range. */
uint32_t walkie_channel_hz(int n);

/* CTCSS tone n (1..38) in tenths of a hertz, 0 outside the range. */
int walkie_ctcss_dhz(int n);

/* DCS code n (39..121) as it is written, in octal; 0 outside the range. */
int walkie_code_dcs(int n);

/* ---- filters ---------------------------------------------------------- */

typedef struct {
    float b0, b1, b2, a1, a2, z1, z2;
} walkie_bq_t;

/* ---- squelch ---------------------------------------------------------- */

typedef struct {
    float floor_db;
    bool open;
    bool primed;
    uint32_t hang_until_ms;
} walkie_squelch_t;

void walkie_squelch_init(walkie_squelch_t *sq);

/* Feed one in-channel power reading (dBFS). level 0 keeps it open (monitor),
 * 1..9 asks for a margin over the learned noise floor. Returns open. */
bool walkie_squelch_update(walkie_squelch_t *sq, float power_db, int level, uint32_t now_ms);

/* ---- receiver --------------------------------------------------------- */

#define WALKIE_FIR_TAPS 63
#define WALKIE_SUB_N    512

typedef struct {
    float h[WALKIE_FIR_TAPS];
    float buf_i[2 * WALKIE_FIR_TAPS], buf_q[2 * WALKIE_FIR_TAPS];
    int wr, dec;
    float prev_i, prev_q;
    float dc_x1, dc_y1;
    walkie_bq_t lp5[2];
    int half;
    float sub_in;

    float de_a, de_g, de_y1;
    walkie_bq_t hp[2], lp34;
    float r_y0, r_y1, r_t;

    double pw;
    uint32_t pn;

    uint32_t ci[3], cc[3];
    int cdec;
    float sub[WALKIE_SUB_N];
    float win[WALKIE_SUB_N];
    int sub_wr, sub_count, sub_since;
    int cand, cand_hits, miss, heard;
    float heard_amp, best_amp;
    walkie_dcs_rx_t dcs;
} walkie_rx_t;

void walkie_rx_init(walkie_rx_t *rx);

/* Demodulate `pairs` I,Q pairs (interleaved int16). Writes up to
 * pairs * 16 / 125 + 2 voice samples to `out`; returns how many. */
size_t walkie_rx_process(walkie_rx_t *rx, const int16_t *iq, size_t pairs, int16_t *out, size_t out_max);

/* The board's discriminator output at 15.625 kS/s, 65536 per turn per
 * 31.25 kS/s sample (BOARD_WALKIE_RX_FM16): the same voice chain from there on. Writes up
 * to n * 16 / 15.625 + 2 voice samples to `out`; returns how many. */
size_t walkie_rx_process_fm(walkie_rx_t *rx, const int16_t *disc, size_t n, int16_t *out, size_t out_max);

/* With walkie_rx_process_fm: the chip's in-channel power, a sum of |z|^2 over
 * `n` samples with z in int16 units. */
void walkie_rx_add_power(walkie_rx_t *rx, double sum, uint32_t n);

/* Mean in-channel power since the last call, in dBFS; resets the sum. Returns
 * -120 when nothing was processed. */
float walkie_rx_power_db(walkie_rx_t *rx);

/* The code heard right now: 1..121, 0 for none. */
int walkie_rx_code_heard(const walkie_rx_t *rx);

/* Amplitude of the strongest sub-audible tone, as a fraction of 2.5 kHz. */
float walkie_rx_ctcss_level(const walkie_rx_t *rx);

/* ---- transmitter ------------------------------------------------------ */

#define WALKIE_TX_RING 2048

typedef struct {
    walkie_bq_t hp[2];
    float pre_x1, pre_a, pre_g;
    float gain;
    float vmax;

    float ring[WALKIE_TX_RING];
    int head, count;

    float cur, prev, phase;
    float s1, s2, y;

    float tone_phase, tone_step;        /* radians, a voice sample */
    float tone_amp;

    uint32_t dcs_word;                  /* 0: not a DCS code */
    float dcs_bit;                      /* place in the word, 0..23 */
    walkie_bq_t dcs_lp;
    int tail;                           /* turn-off samples left, -1 before */

    uint32_t underruns;
} walkie_tx_t;

/* code: 0 for none, otherwise 1..121. */
void walkie_tx_init(walkie_tx_t *tx, int code);

/* Microphone gain applied before the limiter (default 4). */
void walkie_tx_set_gain(walkie_tx_t *tx, float gain);

/* Queue 16 kHz mono voice. Oldest samples are dropped if the ring is full. */
void walkie_tx_push(walkie_tx_t *tx, const int16_t *pcm, size_t n);

/* Samples queued and not yet turned into bits. */
int walkie_tx_queued(const walkie_tx_t *tx);

/* Produce `nbytes` of modulation, MSB first, 1 = upper deviation. A starved
 * ring sends the code alone and counts an underrun. */
void walkie_tx_pull(walkie_tx_t *tx, uint8_t *out, size_t nbytes);

/* The voice is over. A DCS code ends with 180 ms of its turn-off tone, which
 * closes the other radio before the carrier goes; call it until it returns
 * true, pulling meanwhile. Without DCS it is true at once. */
bool walkie_tx_finish(walkie_tx_t *tx);

#ifdef __cplusplus
}
#endif

#endif
