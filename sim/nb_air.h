/*
 * Made-up NB-IoT cells as the LR2021 would hand them over: for the simulator
 * (fm_sim.c) and test/host/test_cells_iot.c.
 *
 * A base station written from the specifications (TS 36.211 10.2, 36.212 6.4,
 * 36.213 16.4), not from the reader it is heard by. What the cell does not
 * broadcast is random symbols, as if it served somebody.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define NB_AIR_RATE 250000
#define NB_AIR_MSGS 3

typedef struct {
    int bits;         /* the block's size */
    uint8_t b[85];    /* the message, padded with zeros */
} nb_air_msg_t;

typedef struct {
    uint32_t khz;
    int raster;      /* Hz from the 100 kHz raster: -7500, -2500, 2500 or 7500; 0 when alone */
    int place;       /* 0 in a 4G carrier with its code, 1 with another, 2 in a guard band, 3 alone */
    int control;     /* in a 4G carrier: symbols of each subframe that are its */
    int pci, ports;
    float amplitude; /* of 127, the carrier's; the noise is separate */
    float dbm;       /* what the chip says of it */
    double ahead;    /* its frames' start before the others', seconds */
    int frame;       /* its frame number at time zero */
    float ppm;       /* how much faster its clock is than the receiver's */
    bool r13;        /* no turns by the frame, and the first release's scrambling */
    int sib1;        /* schedulingInfoSIB1, 0..11 */
    nb_air_msg_t name; /* SIB1; the others' timing is its own to say */
    int window, offset, count;
    unsigned blocked; /* bit n: subframe n of each frame carries nothing of the system's */
    struct {
        int period, every;
        nb_air_msg_t m;
    } si[NB_AIR_MSGS];
} nb_air_cell_t;

/* The octets of `hex` into a block of `bits`. */
void nb_air_hex(nb_air_msg_t *m, int bits, const char *hex);
/* A plain SIB1 (TS 36.331 6.7.1) for a cell of band 20 whose count messages of
 * 440 bits come every 64 << period frames, a repeat each fourth, in windows of
 * 160 ms; the second announces SIB5 and is of 120 bits. Fills in the cell's
 * timing too. */
void nb_air_sib1(nb_air_cell_t *c, int mcc, int mnc, int tac, uint32_t cell, bool barred, int count, int period);

/* `pairs` samples received at khz from sample number `at` on, added to iq. */
void nb_air_read(const nb_air_cell_t *cells, int n, uint32_t khz, int64_t at, float noise, uint32_t *seed,
    int8_t *iq, size_t pairs);
/* The strongest there, or `floor_dbm`. */
float nb_air_dbm(const nb_air_cell_t *cells, int n, uint32_t khz, float floor_dbm);
