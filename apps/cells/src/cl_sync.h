/*
 * Finding cells nobody told us about: every 4G and 5G carrier of a 10 MHz
 * window, from bursts at 16 MS/s.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define CL_BURST    16384 /* samples */
#define CL_HITS_MAX 12

/* A hit past it is a cell; a weaker one has to be seen again. */
#define CL_SSS_SURE 0.25f

typedef struct {
    bool nr;     /* 5G; otherwise 4G */
    double hz;   /* 4G: the cell's centre; 5G: its synchronisation block's */
    int pci;     /* -1 until the secondary signal is read */
    int half;    /* 4G: the half frame, 0 or 1 */
    float pss;   /* how much of the energy there is the primary signal, 0..1 */
    float sss;   /* the same of the secondary, 0..1 */
    double pos;  /* where the primary signal's useful part starts, samples */
    float level; /* mean power of its subcarriers, dB of a converter count */
    float cfo;   /* the frequency offset, Hz (cl_sync_find: from off_hz) */
} cl_hit_t;

/* What to look for. CL_WIDE also tries +-20 kHz around ppm, for a board
 * whose clocks' difference is not known yet: nine times the work. */
enum {
    CL_4G = 1,
    CL_5G = 2,
    CL_WIDE = 4
};

/* Looks for primary signals in a burst tuned to fc, then reads the secondary
 * of each. ppm is the clocks' difference. Strongest first. */
int cl_sync_search(const int16_t *iq, double fc, float ppm, unsigned what, cl_hit_t *hits);
/* Runs fn(0) and fn(1) at once and returns when both have: the search's two
 * halves. Without it one does all. */
extern void (*cl_sync_both)(void (*fn)(int lane));

/* One known signal in a burst at msps: its position and share of the energy,
 * 0 when the burst does not hold it. */
float cl_sync_find(const int16_t *iq, int msps, double off_hz, bool nr, int pci, cl_hit_t *hit);

/* A burst's spectrum, or with NULL the last one searched, in `bins` across the
 * rate, added to acc as power; the middle one is the tuned centre. bins divides CL_BURST. */
void cl_sync_spectrum(const int16_t *iq, float *acc, int bins);
