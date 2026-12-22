/*
 * 4G (LTE FDD, normal prefix) broadcast channels from single bursts.
 *
 * At 16 MS/s a burst of 16384 holds a whole subframe, up to 10 MHz wide. At
 * 40 MS/s, for wider cells, it holds 410 us: `part` says which of
 * cl_lte_part_at[] the burst starts at, and a message is joined from the
 * parts of its repeats. Cells of 1.4 MHz are found but their messages are not
 * read: their control region is laid out apart.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "cl_code.h"

#define CL_OUT_MAX 4000 /* bits of the longest message, 4G or 5G */

typedef struct {
    int pci, nrb, ports, msps;
    int ng;      /* the PHICH's size, 1..4; 0 tries each */
    double fc;   /* the cell's centre, Hz */
    double off;  /* that centre against the tuned one, Hz */
    float ppm;   /* the clocks' difference, followed burst by burst */
    float ppm0;  /* and what it stays near */
    int turn;    /* which repeat this is: SIB1's SFN / 2, or the subframe of a window */
    bool locked; /* a DCI was read: follow the clock more slowly */
} cl_lte_t;

typedef struct {
    int kind, dist, tbs, rv, rb, n, itbs, al, cfi;
    uint8_t prb[2][110];
} cl_dci_t;

/* A message being joined from its repeats. */
typedef struct {
    int tbs, used, na;
    cl_dci_t al[6]; /* the allocations met */
    float acc[3][CL_TURBO_MAX];
} cl_msg_t;

/* Seconds into the subframe at which each part's burst starts. */
extern const double cl_lte_part_at[4];

/* One burst of subframe sf, which starts t0 seconds after its first sample.
 * Returns how coherent the pilots are (0..1), the start found and the SNR. */
float cl_lte_front(
    cl_lte_t *c, const int16_t *iq, int n, int part, int sf, double t0, double *tf, float *snr);
/* After cl_lte_front of subframe 0: the frame number (0..1023), or -1. */
int cl_lte_mib(const cl_lte_t *c, int *nrb, int *ng, int *ports);
/* After cl_lte_front of a burst with the control symbols: SI-RNTI's DCI. */
bool cl_lte_dci(cl_lte_t *c, int sf, cl_dci_t *d);
/* Joins the burst to m; d is its DCI, or NULL when the burst does not hold
 * it. The message's bits once its CRC passes, 0 until then. */
int cl_lte_msg(cl_lte_t *c, int sf, const cl_dci_t *d, cl_msg_t *m, uint8_t *out);
