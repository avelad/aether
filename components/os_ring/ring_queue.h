/*
 * ring_queue — which of the things that are ringing gets the screen, and when
 * the tone has to start again. Pure C, no RTOS, no LVGL: host-tested in
 * test/host/test_ring_queue.c.
 *
 * A source is a small integer and its number IS its priority: the higher one
 * wins the screen, the lower one waits behind it. One entry per source — an
 * alarm clock that is ringing cannot ring "again" on top of itself.
 *
 * The tone rule is the one decision this file exists to hold: a source rings
 * EVERY TIME it comes to the front, not only the first time. A timer that was
 * pushed back by an alarm and returns when the alarm is dismissed has still not
 * been answered, so it starts again rather than appearing in silence.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define RING_Q_SOURCES 2

typedef struct {
    bool     active[RING_Q_SOURCES];
    uint32_t gen[RING_Q_SOURCES];     /* bumped on every raise */
    uint32_t noted[RING_Q_SOURCES];   /* the gen last reported as fresh */
    int      shown;                   /* the source on screen, or -1 */
    uint32_t shown_gen;
} ring_q_t;

typedef struct {
    int      top;       /* the source to show, or -1 when nothing rings */
    int      waiting;   /* the highest active source behind it, or -1 */
    bool     rebuild;   /* the screen shows a different source than before */
    bool     ring;      /* start the tone (and the buzz) for `top` */
    bool     silence;   /* nothing rings any more: stop, let the screen sleep */
    uint32_t fresh;     /* bit per source raised since the last step */
} ring_step_t;

void ring_q_init(ring_q_t *q);
void ring_q_raise(ring_q_t *q, int src);   /* again while active: rings again */
void ring_q_clear(ring_q_t *q, int src);
bool ring_q_active(const ring_q_t *q, int src);

/* Work out what changed since the last call and remember it. */
ring_step_t ring_q_step(ring_q_t *q);
