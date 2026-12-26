/*
 * 2G: the beacon carrier of a GSM cell, from the LR2021's I/Q at 250 kS/s
 * (os_rf.h). Its frequency tone, its synchronisation burst and what its
 * broadcast channel says of the cell (TS 45.002, 45.003, 44.018).
 *
 * Paging, which carries subscribers' temporary identities, is in other frames
 * of the same carrier: nothing here reads them.
 *
 * For one task at a time: the work is done in tables of its own.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define CL_G_RATE  250000                  /* complex samples a second */
#define CL_G_FRAME (CL_G_RATE * 0.12 / 26) /* a TDMA frame: 1153.85 samples */
#define CL_G_TONE  (1625000.0 / 24)        /* the frequency tone over the carrier, Hz */
#define CL_G_HYPER 2715648                 /* the frame numbers' cycle */
#define CL_G_PULL  15000                   /* the tone is sought this far off, Hz */

/* The tone of a frequency correction burst. */
typedef struct {
    int at;      /* its first sample */
    float share; /* how much of the energy there is the tone, 0..1 */
    float off;   /* how far from where it should be, Hz */
    float level; /* its power, dB of a count */
} cl_tone_t;
#define CL_G_TONES 12
/* The tones in n samples, in order. */
int cl_gsm_tones(const int16_t *iq, int n, cl_tone_t *out, int max);

/* A synchronisation burst, one frame after a tone. `start` is where it is
 * looked for, samples into iq, and where it was found. */
typedef struct {
    int bsic; /* NCC and BCC, three bits each */
    int fn;   /* the frame it is in, 0..CL_G_HYPER-1 */
} cl_sch_t;
bool cl_gsm_sch(const int16_t *iq, int n, double *start, float off, cl_sch_t *out);

/* A block of the broadcast channel, from four normal bursts a frame apart, the
 * first starting at `start`: its 23 octets, or false. *moved is how far its
 * bursts were from there, samples. */
bool cl_gsm_block(const int16_t *iq, int n, double start, float off, int bsic, uint8_t *msg, float *moved);

#define CL_G_NEAR 96
#define CL_G_OWN  64
typedef struct {
    uint8_t seen; /* bit n: system information 1, 2, 3, 4; 5 and 6 are 2bis and 2ter */
    uint16_t mcc, mnc;
    uint8_t mnc_digits;
    uint16_t lac, ci;
    bool barred;
    uint8_t own_count, near_count;
    uint16_t own[CL_G_OWN];   /* the channels it uses, ascending (SI 1) */
    uint16_t near[CL_G_NEAR]; /* the beacons of its neighbours, ascending (SI 2) */
} cl_gsm_info_t;
/* Adds what a message says; false when it is none of those above. */
bool cl_gsm_parse(const uint8_t *msg, cl_gsm_info_t *o);
/* A frequency list's channels (TS 44.018 10.5.2.13), 16 octets, ascending. */
int cl_gsm_channels(const uint8_t *list, uint16_t *out, int max);

/* A channel's downlink frequency, 0 for none of 900, 1800 or 850 MHz. */
uint32_t cl_arfcn_khz(int arfcn);
/* The other way, for 900 MHz; -1 off the channels. */
int cl_arfcn_900(uint32_t khz);
