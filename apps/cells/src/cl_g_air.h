/*
 * The 2G side of the receiver: a session on the LR2021's I/Q (os_rf.h) and what
 * is done with it, a channel at a time. For the receiver's task alone
 * (cl_air.c), which keeps the cells.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "cl_gsm.h"

typedef enum {
    CL_G_OK,
    CL_G_BUSY,    /* something else has the radio */
    CL_G_FAILED,
    CL_G_NO_MEMORY
} cl_g_err_t;

/* The radio's stream itself, which NB-IoT is read from too (cl_n_air.h): n
 * samples from place `from` on at *iq; false when they went by, or the stream
 * did. */
bool cl_g_samples(int64_t from, int n, const int16_t **iq);
#define CL_G_LOOK (7 * 4096) /* samples a channel is looked at for: 115 ms */
/* The first place still here. */
int64_t cl_g_first(void);
/* The next samples asked for are to be new ones; false when there are none. */
bool cl_g_fresh(int64_t *from);
/* Sends the radio on to another channel while what came of this one is worked
 * on: the samples given stay, and nothing more is to be asked for before
 * cl_g_tune() to that channel. */
void cl_g_ahead(uint32_t khz);
float cl_g_dbm(void);

/* A beacon on the tuned channel, and where its frames are in the stream. */
typedef struct {
    int bsic;
    float off;   /* Hz */
    int64_t at;  /* a synchronisation burst: 1/64 of a sample from the stream's start */
    int fn;      /* and its frame */
} cl_beacon_t;
#define CL_G_BEACONS 4 /* one channel's: two cells far apart share one */

/* Whether this board has the radio. */
bool cl_g_here(void);
/* `gone` says when to give up whatever is being done. */
void cl_g_init(bool (*gone)(void));
void cl_g_close(void);
/* Tunes there, opening the radio if it is not. */
cl_g_err_t cl_g_tune(uint32_t khz);
/* The beacons on the tuned channel, strongest first; *dbm its strength.
 * -1: the radio stopped, or it is time to give up. */
int cl_g_look(cl_beacon_t *out, float *dbm);
/* The channel's strength alone. */
bool cl_g_level(float *dbm);

/* Reads the beacon's messages into o until `whole` says there is nothing more
 * to wait for: true for all of them, false for whose it is. on_message runs
 * after each. False when they did not all come. *heard is what has come, from
 * 0: a second reading of the same beacon goes on with it. */
bool cl_g_read(cl_beacon_t *b, bool whole, cl_gsm_info_t *o, unsigned *heard, void (*on_message)(void));
/* Changes when the radio's stream starts over: beacons found before it are to
 * be looked for again. */
int cl_g_stream(void);
/* Whether the beacon is still there, from its next tone; its strength in *dbm. */
bool cl_g_follow(cl_beacon_t *b, float *dbm);
