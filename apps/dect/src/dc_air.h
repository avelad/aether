/*
 * The app's receiver: one task that takes bursts from the co-processor
 * (os_rf.h IQ) and looks for DECT bases in them. It goes over the ten
 * carriers in two halves, or waits for the frames of one base only. It never
 * transmits.
 *
 * Requests return at once; the screens copy the state out.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "dc_track.h"

typedef enum {
    DC_OK,
    DC_NO_RADIO,
    DC_WIFI_ON,
    DC_RADIO_FAILED,
    DC_NO_MEMORY
} dc_err_t;

typedef struct {
    bool listening;
    dc_err_t err;
    uint32_t bursts;    /* since this listening began */
    uint32_t look_us;   /* what looking into the last one took */
    int gain;           /* the receiver's, an index */
    int64_t ticks;      /* the bases' clock, */
    int64_t ticks_us;   /* and the P4's then */
    dc_track_t track;
} dc_state_t;

/* Starts the task and listens. */
bool dc_air_start(void);
void dc_air_stop(void);
void dc_air_listen(bool on);
/* Only this base from now on, while it is heard, and until it has said
 * everything, the frames in which it says it; 0: all of them. */
void dc_air_follow(uint64_t rfpi);

void dc_air_copy(dc_state_t *out);
/* The bases' clock at a moment of the P4's. */
int64_t dc_ticks(const dc_state_t *s, int64_t us);

/* A level as a part of what the receiver can tell, 0 to 100. */
int dc_percent(float level);
