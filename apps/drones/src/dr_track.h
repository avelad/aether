/*
 * The drones heard, and when to listen for each again. A drone sends a frame
 * every 0.64 s and only the channel changes, so the moment tells drones
 * apart even when their frames say nothing, and one frame heard is enough to
 * be waiting for the next. No radio and no clock of its own here: times are
 * the co-processor's ticks (16 MHz), counted on without wrapping.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "dr_msg.h"

#define DR_DRONES    16
#define DR_TICKS     16000000LL
#define DR_GRID      (DR_TICKS * 64 / 100) /* between two frames of a drone */
#define DR_LOST_S    60                    /* unheard this long, it is no longer here */
#define DR_FORGET_S  (30 * 60)
#define DR_HISTORY   60 /* signal over the last five minutes, a value every 5 s */
#define DR_HISTORY_S 5
#define DR_NO_SIGNAL (-100)

typedef enum {
    DR_RADIO_UNKNOWN,
    DR_RADIO_OPEN,      /* the older generations: O2 and O3 */
    DR_RADIO_ENCRYPTED, /* O4 and O4+, which nothing tells apart */
} dr_radio_t;

typedef struct {
    uint32_t id;       /* never reused while the app is open; 0: a free place */
    bool shown;        /* a frame was read, or two came on time */
    dr_radio_t radio;
    dr_msg_t msg;      /* the last telling one: an unread frame changes nothing */
    bool empty;        /* the last frame read had nothing in it */
    uint32_t frames;
    float snr_db;      /* of the last */
    uint32_t khz;
    int64_t first, last;
    int8_t history[DR_HISTORY]; /* by DR_HISTORY_S since `first`, wrapping */
    int64_t slot;      /* the last one written */
    /* its clock against ours */
    int64_t anchor;    /* a frame, from which the grid is measured */
    double grid;
    bool measured;
    bool timed;        /* `last` is on the clock that runs now */
    int64_t aimed;     /* the last time listened for on purpose */
} dr_drone_t;

typedef struct {
    dr_drone_t drone[DR_DRONES];
    uint32_t last_id;
} dr_track_t;

/* A frame that started at `at`. Returns the drone it is of. */
dr_drone_t *dr_heard(dr_track_t *t, int64_t at, uint32_t khz, float snr_db, const dr_msg_t *m);
/* The video link of some drone that nothing identifies, kept as a drone is:
 * heard at `at`, `id` for when it is a new one. */
void dr_link_heard(dr_drone_t *l, uint32_t id, int64_t at, uint32_t khz, float snr_db);
/* Forgets those unheard for too long. */
void dr_forget(dr_track_t *t, int64_t now);
/* The ticks start over: no drone's next frame can be reckoned until it is
 * heard again. */
void dr_restart(dr_track_t *t);
/* When the next frame worth waiting for starts, no sooner than `after`, and
 * whose; 0: none. Who listens for it sets the drone's `aimed`. */
int64_t dr_next(dr_track_t *t, int64_t after, dr_drone_t **whose);
/* The signal `back` values ago (0: now), in dB or DR_NO_SIGNAL. */
int dr_signal(const dr_drone_t *d, int64_t now, int back);
/* 2 or 3 for O2 and O3; 0 where the radio is known but not which. */
int dr_drone_generation(const dr_drone_t *d);
