/*
 * Cutting bursts out of a stream that never stops: IQ on the LR2021, whose
 * samples arrive in small blocks (board_iq.h). Private to os_rf, plain C,
 * tested on the host (test/host/test_os_rf.c).
 *
 * THE CLOCK IS THE SAMPLES. A block says only roughly when it was received, but
 * sample n + 1 follows sample n exactly: from the stream's start on, time is
 * their count, so the bursts of a grid fall on the same sample of it for as
 * long as the stream lasts, and a grid of one burst's length has no gap.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    /* Where the next burst goes; NULL while the app holds every slot. */
    int16_t *(*slot)(void *ctx);
    /* That slot is full: its first sample's tick, and the samples at the converter's limit. */
    void (*put)(void *ctx, uint32_t t, uint16_t clipped);
    /* So many bursts whose time went by. */
    void (*lose)(void *ctx, uint32_t bursts);
    void *ctx;
} os_rf_cut_out_t;

typedef struct {
    os_rf_cut_out_t out;
    uint32_t samples; /* in a burst */
    uint32_t tick;    /* clock ticks a sample lasts */
    uint32_t period;  /* ticks from burst to burst; 0 = the next as soon as there is room */
    uint32_t t;       /* the next sample's */
    bool timed;       /* the next burst starts at `at` */
    uint32_t at;
    int16_t *iq;      /* the burst being filled, NULL between two */
    uint32_t fill, t_first;
    uint16_t clipped;
} os_rf_cut_t;

void os_rf_cut_init(
    os_rf_cut_t *c, const os_rf_cut_out_t *out, uint32_t samples, uint32_t tick, uint32_t period);
/* The stream starts, or starts over: its next sample is at t. A burst begun is
 * dropped, and a grid begins again. */
void os_rf_cut_start(os_rf_cut_t *c, uint32_t t);
/* The next burst starts at `at`. */
void os_rf_cut_at(os_rf_cut_t *c, uint32_t at);
/* n more pairs, one signed byte each for I and Q. They come out as the
 * co-processor's do, ten bits of range. */
void os_rf_cut_feed(os_rf_cut_t *c, const int8_t *iq, uint32_t n);
