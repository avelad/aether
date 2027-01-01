/*
 * The arithmetic behind PMR446 voice on V1's SX1262 (board_sx1262_fm.cpp), in
 * pure C so the host tests build the same code (test/host/test_sx1262_fm.c).
 *
 * RECEIVE, when the signs of I and Q cannot be used (sx1262_sign.h): from the
 * RSSI alone. With
 * its 9.7 kHz filter tuned a few kHz above the carrier, the carrier sits on the
 * filter's edge and frequency deviation becomes level: the RSSI in dB follows
 * the voice. sx_fm_pick() finds that spot from the carrier itself, whatever the
 * two crystals' error, and sx_fm_rx() turns the readings into the FM16 samples
 * of board_walkie.h.
 *
 * TRANSMIT. The caller's bits are the LR2021's modulation: a 100 kbps
 * sigma-delta stream. sx_fm_tx() low-passes them into the deviation the P4
 * writes to the synthesizer, one value every SX_FM_TX_BITS bits.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- receive ---- */

#define SX_FM_RX_RATE 12500             /* RSSI readings a second */
#define SX_FM_PROBES  7                 /* where sx_fm_pick() wants levels: */
#define SX_FM_PROBE_HZ(i) (3000 + 1000 * (i))   /* +3 to +9 kHz */

typedef struct {
    float floor;
    bool primed;
} sx_fm_floor_t;

/* One level (dBm, averaged) read at the channel's centre while nothing is being
 * received. True when it stands out of the learned noise floor. */
bool sx_fm_busy(sx_fm_floor_t *f, float dbm);
/* A busy channel turned out to be no carrier of ours: let the floor rise to
 * it, or a noisy place would be probed for ever. */
void sx_fm_rejected(sx_fm_floor_t *f, float dbm);

/* How far above the channel to tune: where the filter's edge takes ~11 dB off
 * the carrier, less for a weak one. `centre` is the level on the channel,
 * `at[i]` at SX_FM_PROBE_HZ(i). 0 when the levels are not those of a carrier
 * on this channel: flat (noise, or a neighbour's splatter), rising (the
 * channel above) or gone at once (the channel below). */
int sx_fm_pick(float centre, const float at[SX_FM_PROBES], float floor);

typedef struct {
    float mean;             /* dB: the carrier's level on the edge */
    float prev;
    float phase;
    bool primed;
} sx_fm_rx_t;

void sx_fm_rx_init(sx_fm_rx_t *rx);
/* One RSSI reading in dBm. Writes 1 or 2 samples at 15,625 a second, 65536 per
 * turn per 31.25 kS/s sample as the LR2021's; returns how many. */
size_t sx_fm_rx(sx_fm_rx_t *rx, float dbm, int16_t out[2]);

/* Two powers together, in dB. */
float sx_fm_sum_db(float a, float b);

/* Mean level in dBm as the sum of |z|^2 board_walkie_rx_take_power() returns
 * for one sample. */
double sx_fm_power(float dbm);

/* ---- transmit ---- */

#define SX_FM_TX_BITS  6                /* 100 kbps / 6: a write every 60 us */
#define SX_FM_TX_RATE  (100000 / SX_FM_TX_BITS)
#define SX_FM_TX_BYTES 12               /* the filter's length: 96 bits */

typedef struct {
    float part[SX_FM_TX_BYTES][256];    /* the filter's sum for each byte's 256 values */
    uint64_t hi, lo;                    /* the last 128 bits, the newest in bit 0 */
    int due;
} sx_fm_tx_t;

void sx_fm_tx_init(sx_fm_tx_t *tx);
/* 8 bits, MSB first, 1 = upper deviation. Writes up to 2 values in steps of the
 * synthesizer (32 MHz / 2^25 = 0.954 Hz); returns how many. */
size_t sx_fm_tx(sx_fm_tx_t *tx, uint8_t bits, int16_t out[2]);

#ifdef __cplusplus
}
#endif
