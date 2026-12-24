/*
 * The app's receiver: one task that takes bursts from the co-processor
 * (os_rf.h IQ). On one channel it looks for DroneID frames in them, and lines
 * the next bursts up on the drones it knows; now and then it goes round the
 * band for a drone's video link, which is on the air all the time and says
 * only that there is one. It never transmits.
 *
 * Requests return at once; the screens copy the state out when dr_air_gen()
 * moves.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "dr_track.h"

/* The channel both families of drones use. */
#define DR_CHANNEL_KHZ 2429500
/* The place of the video link that nothing identifies among the drones' ids. */
#define DR_LINK_ID     0xfffffff0u
#define DR_LINK_LOST_S 30 /* unheard this long, it is gone */

typedef struct {
    bool links;        /* looks for video links too */
    uint16_t first_s;  /* on opening, for this long */
    uint16_t again_s;  /* and then once every so often; 0: never */
    uint32_t khz;      /* DroneID's channel */
} dr_cfg_t;

typedef enum {
    DR_OK,
    DR_NO_RADIO,
    DR_WIFI_ON,
    DR_RADIO_FAILED,
    DR_NO_MEMORY
} dr_err_t;

typedef struct {
    bool listening;
    dr_err_t err;
    dr_cfg_t cfg;
    int64_t since_us;  /* when this listening began */
    bool first;        /* in the first search for links, */
    int64_t until_us;  /* which ends then; 0: the radio has yet to start */
    bool round;        /* the radio is going round the band */
    uint32_t bursts;   /* taken since then */
    uint32_t find_us;  /* what looking into the last one took, */
    uint32_t read_us;  /* and reading the last frame */
    int64_t ticks;     /* the drones' clock, */
    int64_t ticks_us;  /* and the P4's then */
    dr_drone_t link;   /* id 0: none, or a drone that was identified is here */
    dr_track_t track;
} dr_state_t;

/* Starts the task and listens. */
bool dr_air_start(const dr_cfg_t *cfg);
/* From the next burst on. */
void dr_air_set(const dr_cfg_t *cfg);
void dr_air_stop(void);
void dr_air_listen(bool on);

uint32_t dr_air_gen(void);
void dr_air_copy(dr_state_t *out);
/* The drones' clock at a moment of the P4's. */
int64_t dr_ticks(const dr_state_t *s, int64_t us);
