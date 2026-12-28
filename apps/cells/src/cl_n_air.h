/*
 * The NB-IoT side of the receiver: cells on the LR2021's stream (cl_g_air.h),
 * a carrier at a time. For the receiver's task alone (cl_air.c).
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "cl_nb.h"

typedef struct {
    int pci;
    float off;     /* Hz */
    int64_t place; /* a frame's start, whole samples from the stream's */
    float part;    /* and the rest */
    float ppm;     /* how much faster its clock is than the radio's, once its MIB is read */
    int frame;     /* which: modulo 8 until its MIB is read */
    cl_nb_mib_t mib;
    bool known;    /* the MIB has been read */
    cl_nb_sched_t sched;
    float dbm;     /* of its carrier alone */
} cl_iot_t;
#define CL_N_CELLS 4 /* one carrier's */

/* The clock's error, parts per million, from a 2G beacon heard on this radio:
 * a search then tries a third of the frequencies, and a ninth once a cell of
 * its own has given it better. */
void cl_n_clock(float ppm);
/* It may be another by now: every frequency again. */
void cl_n_clock_forget(void);
/* What it is taken to be; false while nothing has said it. */
bool cl_n_clock_known(float *ppm);
/* The cells on the tuned carrier, strongest first; -1: the radio stopped, or
 * it is time to give up. `then` is where to send the radio meanwhile, or 0. */
int cl_n_look(uint32_t khz, cl_iot_t *out, uint32_t then);

typedef enum {
    CL_N_LOST,  /* the stream broke, or it is time to give up */
    CL_N_NONE,  /* it did not say who it is */
    CL_N_NAMED, /* it did, and not all the rest came */
    CL_N_WHOLE
} cl_n_read_t;
/* Reads the cell into o, until it says whose it is or, with `whole`, all of
 * interest. on_message(done, of) runs after each message. */
cl_n_read_t cl_n_read(uint32_t khz, cl_iot_t *c, bool whole, cl_info_t *o, void (*on_message)(int done, int of));
/* Whether the cell is still there; its strength in c->dbm. */
bool cl_n_follow(cl_iot_t *c);
