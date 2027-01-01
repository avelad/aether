/*
 * DCS, the digital sub-audible codes of a walkie talkie: a 23-bit Golay word
 * repeated without a gap at 134.4 bit/s under the voice.
 *
 * The receiver does not slice bits. The DC blocks on the way (20 Hz in
 * walkie_engine.c, 6 Hz more in the board's SX1262 driver) take away the slow
 * part of a word, so its level wanders and a slicer misreads it. It correlates
 * two words' worth of signal with every code as those filters leave it.
 *
 * See docs/apps/WALKIE.md §3 and §4.
 */
#ifndef WALKIE_DCS_H
#define WALKIE_DCS_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WALKIE_DCS_CODES 83
#define WALKIE_DCS_BITS  23
#define WALKIE_DCS_BAUD  134.4f

/* Code i (0..82) as it is written, three octal digits: 023 is 0x13. */
int walkie_dcs_octal(int i);

/* The word of an octal code, bit 22 sent first. A 1 is the upper deviation. */
uint32_t walkie_dcs_word(int octal);

/* The receiver works at four samples a bit. */
#define WALKIE_DCS_LOOP (4 * WALKIE_DCS_BITS)

typedef struct {
    float b0, b1, b2, a1, a2;       /* low-pass section, run twice */
    float z[2][2];
    float prev, pos, step;          /* resampler */
    float ring[2 * WALKIE_DCS_LOOP];
    int wr, count, since;
    float pulse[WALKIE_DCS_LOOP];   /* one bit as it arrives, round the loop */
    float norm[WALKIE_DCS_CODES];   /* 1 / the length of each code's signal */
    int cand, hits, heard;          /* 1 + the code, 0 for none */
} walkie_dcs_rx_t;

/* `fs`: the rate of the samples; `dc_hz`: the corner of the DC block they
 * came through. */
void walkie_dcs_rx_init(walkie_dcs_rx_t *rx, float fs, float dc_hz);

/* One sub-audible sample, any scale. */
void walkie_dcs_rx_push(walkie_dcs_rx_t *rx, float x);

/* The code heard right now: 0..82, -1 for none. */
int walkie_dcs_rx_heard(const walkie_dcs_rx_t *rx);

#ifdef __cplusplus
}
#endif

#endif
