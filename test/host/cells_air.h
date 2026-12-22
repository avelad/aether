/*
 * Invented 4G and 5G cells for the Cell Scanner's tests: what a receiver
 * would sample of them, at any time, rate and centre, written from the
 * transmitter's side of TS 36.211/212 and TS 38.211/212. The long tables
 * (code graphs, interleavers, block sizes) are the app's own, from the same
 * specifications.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define AIR_BITS 2300

/* One system message: `bits` of `n`, padded to a transport block. */
typedef struct {
    int n;
    int first;  /* the subframe (4G) or slot (5G) it goes out in, from its period's start */
    int period; /* frames */
    bool compact; /* 4G: announced with DCI 1C; 25 blocks only */
    uint8_t bits[AIR_BITS];
} air_msg_t;

typedef struct {
    bool nr;
    int pci;
    double hz;      /* 4G: the centre; 5G: the synchronisation block's */
    double t0;      /* when frame 0 starts, seconds */
    float gain;
    int nrb, ports; /* 4G */
    int kssb, coreset, search, point_a; /* 5G */
    int msgs;
    air_msg_t msg[4]; /* the first is SIB1 */
} air_cell_t;

/* Adds a cell to n samples at msps, the first at t seconds; the receiver's
 * clock runs `fast` (1e-6: 1 ppm) and it is tuned to hz by it. */
void air_add(const air_cell_t *c, float *iq, int n, int msps, double hz, double t, double fast);

/* A bit writer for the messages. */
void air_put(air_msg_t *m, uint32_t v, int bits);
