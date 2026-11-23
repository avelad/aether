#include "ring_queue.h"

#include <string.h>

static bool valid(int src)
{
    return src >= 0 && src < RING_Q_SOURCES;
}

void ring_q_init(ring_q_t *q)
{
    memset(q, 0, sizeof(*q));
    q->shown = -1;
}

void ring_q_raise(ring_q_t *q, int src)
{
    if (!valid(src)) {
        return;
    }
    q->active[src] = true;
    q->gen[src]++;
}

void ring_q_clear(ring_q_t *q, int src)
{
    if (!valid(src)) {
        return;
    }
    q->active[src] = false;
}

bool ring_q_active(const ring_q_t *q, int src)
{
    return valid(src) && q->active[src];
}

ring_step_t ring_q_step(ring_q_t *q)
{
    ring_step_t s = {.top = -1, .waiting = -1};

    for (int i = RING_Q_SOURCES - 1; i >= 0; i--) {
        if (!q->active[i]) {
            continue;
        }
        if (s.top < 0) {
            s.top = i;
        } else if (s.waiting < 0) {
            s.waiting = i;
        }
    }

    for (int i = 0; i < RING_Q_SOURCES; i++) {
        if (q->active[i] && q->noted[i] != q->gen[i]) {
            s.fresh |= 1u << i;
            q->noted[i] = q->gen[i];
        }
    }

    if (s.top < 0) {
        s.silence = q->shown >= 0;
        s.rebuild = q->shown >= 0;
        q->shown = -1;
        return s;
    }

    /* A new face, or the same one raised again since we last looked. */
    s.ring = s.top != q->shown || q->gen[s.top] != q->shown_gen;
    s.rebuild = s.top != q->shown;
    q->shown = s.top;
    q->shown_gen = q->gen[s.top];
    return s;
}
