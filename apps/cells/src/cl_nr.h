/*
 * 5G (NR) broadcast channels of a cell with 15 kHz subcarriers, at 16 MS/s:
 * the PBCH, and system messages scheduled from a CORESET 0 of 48 resource
 * blocks and one symbol, the shape 8.64 MHz of band allows.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    int sfn, half, ssb; /* frame, half frame, block index */
    int kssb, coreset, search; /* the MIB's k_SSB, controlResourceSetZero, searchSpaceZero */
    int dmrs; /* the PDSCH's first pilot symbol, 2 or 3 */
    bool scs30, barred;
    float coh;
} cl_nr_mib_t;

/* The synchronisation block whose PSS useful part starts at sample p;
 * ssb_bin is its centre against the tuned one, in subcarriers. */
bool cl_nr_mib(const int16_t *iq, int n, double p, int pci, int ssb_bin, double cfo, cl_nr_mib_t *o);

typedef struct {
    int pci, sym;       /* the symbol CORESET 0 is searched in */
    double fc;          /* the tuned centre: CORESET 0's */
    float ppm;
    int dmrs;           /* the MIB's */
    int crb;            /* CORESET 0's first block from point A */
    uint8_t tda[16][2]; /* SIB1's PDSCH time list: first symbol, length (0: the default list) */
    uint8_t tda_b[16];  /* its mapping type B */
} cl_nr_t;

typedef struct {
    bool found, si; /* a DCI, and whether it is for a message other than SIB1 */
    int tbs;
} cl_nr_dci_t;

/* Slot ns, starting `start` samples into the burst: SIB1, or with si another
 * message. keep joins it to the last call's soft bits. Its bits when the CRC
 * passes; 0 when it does not or nothing is there; -1 for a schedule this does
 * not read. */
int cl_nr_slot(const cl_nr_t *q, const int16_t *iq, int n, double start, int ns, bool si, bool keep,
    cl_nr_dci_t *D, uint8_t *out);
