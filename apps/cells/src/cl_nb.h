/*
 * NB-IoT: the 180 kHz carrier for connected things, from the LR2021's I/Q at
 * 250 kS/s (os_rf.h). Its two synchronisation signals and what the cell
 * broadcasts of itself (TS 36.211 10.2, 36.212 6.4, 36.213 16.4).
 *
 * Only the system's own messages are read, by the number they are all sent to.
 * Paging, which carries subscribers' temporary identities, is not.
 *
 * For one task at a time: the work is done in tables of its own.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "cl_dsp.h"
#include "cl_rrc.h"

#define CL_N_RATE  250000 /* complex samples a second */
#define CL_N_SUB   250    /* samples in a subframe, 1 ms */
#define CL_N_FRAME 2500   /* and in a frame */
#define CL_N_PAD   16     /* samples wanted before and after a subframe */
#define CL_N_CYCLE 4096   /* frames: as far as a cell's own count is followed here */
#define CL_NB_SOFT 704  /* bits of the longest message with its check */

typedef struct {
    int pci;
    float off;   /* Hz from the tuned frequency */
    double at;   /* where a frame starts, samples from the first given */
    int frame;   /* which: modulo 8 from the search, CL_N_CYCLE once the MIB is read */
    float score; /* of its primary signal: noise is 1 */
} cl_nb_hit_t;

/* The cells in n samples, strongest first: their primary signal within `span`
 * Hz of one of the `mids`; 0 for right there. */
int cl_nb_find(const int16_t *iq, int n, const float *mid, int mids, float span, cl_nb_hit_t *out, int max);

/* What the MIB says. */
typedef enum {
    CL_NB_SAME,     /* within a 4G carrier, with its physical code */
    CL_NB_INBAND,   /* within one, with another */
    CL_NB_GUARD,    /* in the guard band of one */
    CL_NB_ALONE     /* in a channel of its own */
} cl_nb_place_t;
typedef struct {
    int frame; /* the one it was read in, 0..CL_N_CYCLE-1 */
    int ports;
    bool r14;  /* later than release 13: scrambled another way */
    cl_nb_place_t place;
    int crs;   /* the 4G carrier's antenna ports, when within one */
    int sib1;  /* how SIB1 is sent, 0..11 */
    int raster; /* Hz from the 100 kHz raster; 0 when not said */
} cl_nb_mib_t;

/* A cell being read. */
typedef struct {
    int pci;
    float off;       /* Hz, followed */
    float late;      /* samples the last subframe came after its place */
    float snr;       /* of its pilots, dB */
    float share;     /* its pilots' power, over both antennas, to all that is received */
    cf grid[14][12]; /* the last subframe */
    cf chan[2][12];  /* and its channel from each antenna port */
    float noise;
    int cached;      /* whose pilots, by pci */
    uint16_t have;
    cf pilot[10][16];
} cl_nb_rx_t;
void cl_nb_start(cl_nb_rx_t *c, int pci, float off);
/* Takes in subframe `sub`, which starts at `start` in iq; CL_N_PAD more samples
 * are read either side. */
void cl_nb_sub(cl_nb_rx_t *c, const int16_t *iq, double start, int sub);

/* The MIB: subframe 0 of each frame, in order. `frame` counts from any that is
 * a multiple of 8. True once it is read. */
void cl_nb_mib_begin(void);
bool cl_nb_mib_add(cl_nb_rx_t *c, int frame, cl_nb_mib_t *out);

/* One message, joined from its repeats. */
typedef struct {
    int bits;      /* the block's, without its check */
    int subs;      /* subframes a repeat takes */
    int first;     /* symbol of each its data starts at */
    int crs;       /* 4G antenna ports whose pilots are to be left out, or 0 */
    int ports;
    bool r14;
    int got;       /* subframes of this repeat so far */
    int repeats;
    uint32_t seed; /* its scrambling's */
    gold_t g;      /* as far as this repeat has come */
    int at;        /* bits of it */
    float acc[3 * CL_NB_SOFT];
} cl_nb_msg_t;
/* What is needed of the block: SIB1's from the MIB, the others' from SIB1. */
bool cl_nb_msg_sib1(cl_nb_msg_t *m, const cl_nb_mib_t *mib);
void cl_nb_msg_si(cl_nb_msg_t *m, const cl_nb_mib_t *mib, const cl_nb_sched_t *s, int which);
/* Drops an unfinished repeat: a subframe of it was lost. */
void cl_nb_msg_cut(cl_nb_msg_t *m);
/* Adds the subframe just taken in; the message in out, bits bytes, when it is whole. */
bool cl_nb_msg_add(cl_nb_msg_t *m, cl_nb_rx_t *c, int frame, int sub, uint8_t *out);

/* Whether that subframe carries SIB1; *first: and starts a repeat of it. */
bool cl_nb_is_sib1(const cl_nb_mib_t *mib, int pci, int frame, int sub, bool *first);
/* Whether a repeat of the message may be under way in that frame, and starts. */
bool cl_nb_is_si(const cl_nb_sched_t *s, int which, int frame);
/* Whether the subframe can carry a message other than SIB1. */
bool cl_nb_is_data(const cl_nb_mib_t *mib, const cl_nb_sched_t *s, int pci, int frame, int sub);
