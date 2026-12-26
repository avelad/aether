/*
 * The bases heard: what each said, how strong it comes in, and where its
 * frames fall, so that the next one can be waited for. Times are ticks of the
 * co-processor's 16 MHz clock, made not to wrap.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "dc_msg.h"
#include "dc_rx.h"

#define DC_TICKS   16000000LL /* a second */
#define DC_FRAME   160000LL   /* 10 ms: a base sends on the same place every frame */
#define DC_INFO    (16 * DC_FRAME)
#define DC_BASES   48
#define DC_BEARERS 4
#define DC_HISTORY 60 /* seconds */

typedef struct {
    int carrier;
    int64_t at; /* the start of its last frame; 0: none */
} dc_bearer_t;

typedef struct {
    uint64_t rfpi; /* 0: a free place */
    uint32_t frames;
    int64_t first, last;
    int carrier;          /* the last one it was heard on */
    float level;          /* dB, smoothed */
    uint16_t abilities;
    uint16_t carriers;
    int slot;
    bool has_abilities, has_system;
    int64_t info;         /* one of the frames that carry its information; 0: not known */
    dc_bearer_t bearer[DC_BEARERS];
    /* The mean level of each of the last seconds, by the second's number. */
    float second[DC_HISTORY];
    uint8_t in_second[DC_HISTORY];
    int64_t newest;
} dc_base_t;

typedef struct {
    dc_base_t base[DC_BASES];
    /* The strongest each carrier was in each second of the last minute. */
    float strongest[DC_CARRIERS][DC_HISTORY];
    int64_t newest;
} dc_track_t;

/* Two frames with a right CRC: one alone may be chance. */
static inline bool dc_shown(const dc_base_t *b)
{
    return b->rfpi && b->frames > 1;
}

void dc_track_init(dc_track_t *t);
/* The co-processor's clock starts again: what was heard stays, where the
 * frames fall is not known any more. */
void dc_restart(dc_track_t *t);
/* A frame that started at `at`, `level` dB strong. */
void dc_heard(dc_track_t *t, int64_t at, int carrier, float level, const dc_msg_t *m);
/* How strong the carriers were in a burst; those under DC_QUIET + 1 were not in it. */
void dc_levels(dc_track_t *t, int64_t at, const float level[DC_CARRIERS]);

dc_base_t *dc_find(dc_track_t *t, uint64_t rfpi);
/* The first frame of a base from `from` on, and its carrier; 0 when it has not
 * been heard for a while. With `info`, one that carries its information. */
int64_t dc_next(const dc_base_t *b, int64_t from, bool info, int *carrier);

/* A second of a base's history, `back` seconds before `now`; DC_QUIET: not heard. */
float dc_past(const dc_base_t *b, int64_t now, int back);
/* The strongest of a carrier in the last minute. */
float dc_minute(const dc_track_t *t, int64_t now, int carrier);
