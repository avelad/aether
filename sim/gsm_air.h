/*
 * Made-up GSM beacons as the LR2021 would hand them over: for the simulator
 * (fm_sim.c) and test/host/test_cells_2g.c.
 *
 * A transmitter written from the specifications (TS 45.002 to 45.005, 44.018),
 * not from the reader it is heard by: tone, synchronisation and broadcast
 * bursts, Gaussian minimum shift keying, noise, and a clock that can be off.
 * Everything else on the carrier is random bits.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define GSM_AIR_RATE 250000

typedef struct {
    uint32_t khz;
    int bsic;
    float amplitude; /* of 127; the noise is separate */
    float dbm;       /* what the chip says of it */
    double ahead;    /* its frames' start before the others', seconds */
    int fn;          /* its frame number at time zero */
    float ppm;       /* how much faster its clock is than the receiver's */
    float echo;      /* a copy one symbol and a half later, a share */
    uint8_t si[8][23]; /* what its eight multiframes say */
} gsm_air_cell_t;

/* The messages of TS 44.018: 9.1.31, 32, 34, 35 and 36. A list is its 16 octets. */
void gsm_air_si1(uint8_t *m, const uint8_t *own);
void gsm_air_si2(uint8_t *m, const uint8_t *near);
void gsm_air_si2ter(uint8_t *m, const uint8_t *near);
void gsm_air_si3(uint8_t *m, int mcc, int mnc, int lac, int ci, bool barred);
void gsm_air_si4(uint8_t *m, int mcc, int mnc, int lac);
/* Frequency lists: a bit for each of 1 to 124, or for the 111 after the first. */
void gsm_air_bitmap(uint8_t *list, const int *n, int count);
void gsm_air_variable(uint8_t *list, const int *n, int count);

/* The bits a burst carries, for checking against other encoders. */
void gsm_air_sch_bits(int bsic, int fn, uint8_t *out78);
void gsm_air_block_bits(const uint8_t *msg, uint8_t (*out)[114]);

/* `pairs` samples received at khz from sample number `at` on. */
void gsm_air_read(const gsm_air_cell_t *cells, int n, uint32_t khz, int64_t at, float noise, uint32_t *seed,
    int8_t *iq, size_t pairs);
/* The strongest there, or `floor_dbm`. */
float gsm_air_dbm(const gsm_air_cell_t *cells, int n, uint32_t khz, float floor_dbm);
