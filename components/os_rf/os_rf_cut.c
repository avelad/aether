/* os_rf_cut.h: see there. */
#include "os_rf_cut.h"

#include <string.h>

void os_rf_cut_init(
    os_rf_cut_t *c, const os_rf_cut_out_t *out, uint32_t samples, uint32_t tick, uint32_t period)
{
    memset(c, 0, sizeof *c);
    c->out = *out;
    c->samples = samples;
    c->tick = tick;
    c->period = period;
}

void os_rf_cut_start(os_rf_cut_t *c, uint32_t t)
{
    if (c->iq) {
        c->iq = NULL;
        c->out.lose(c->out.ctx, 1);
    }
    c->t = t;
    c->timed = false;
}

void os_rf_cut_at(os_rf_cut_t *c, uint32_t at)
{
    c->at = at;
    c->timed = true;
}

/* A timed burst that cannot be: the grid moves on past the clock, and without
 * one the timing ends. */
static void miss(os_rf_cut_t *c)
{
    uint32_t bursts = 1;
    if (!c->period) {
        c->timed = false;
    } else {
        c->at += c->period;
        const int32_t late = (int32_t)(c->t - c->at);
        if (late > 0) {
            const uint32_t more = ((uint32_t)late + c->period - 1) / c->period;
            c->at += more * c->period;
            bursts += more;
        }
    }
    c->out.lose(c->out.ctx, bursts);
}

/* Between bursts, with n samples at hand: how many to pass over before the next
 * one, which then has its slot; n when it is not among them. */
static uint32_t wait_for(os_rf_cut_t *c, uint32_t n)
{
    for (;;) {
        uint32_t skip = 0;
        if (c->timed) {
            const int32_t ahead = (int32_t)(c->at - c->t);
            /* Less than a sample late is on time. */
            if (ahead <= -(int32_t)c->tick) {
                miss(c);
                continue;
            }
            skip = ahead > 0 ? ((uint32_t)ahead + c->tick - 1) / c->tick : 0;
            if (skip >= n) {
                return n;
            }
        }
        c->iq = c->out.slot(c->out.ctx);
        if (c->iq) {
            c->fill = 0;
            c->clipped = 0;
            c->t_first = c->t + skip * c->tick;
            /* Now, so that a time asked for during this burst is the next one's. */
            c->at = (c->timed ? c->at : c->t_first) + c->period;
            c->timed = c->period != 0;
            return skip;
        }
        if (!c->timed) {
            return n;
        }
        miss(c);
    }
}

void os_rf_cut_feed(os_rf_cut_t *c, const int8_t *iq, uint32_t n)
{
    while (n) {
        if (!c->iq) {
            const uint32_t skip = wait_for(c, n);
            iq += 2 * (size_t)skip;
            n -= skip;
            c->t += skip * c->tick;
            if (!c->iq) {
                return;
            }
        }
        const uint32_t left = c->samples - c->fill;
        const uint32_t k = n < left ? n : left;
        int16_t *to = c->iq + 2 * (size_t)c->fill;
        for (uint32_t i = 0; i < k; i++) {
            const int re = iq[2 * i];
            const int im = iq[2 * i + 1];
            c->clipped += (uint16_t)(re >= 127 || re <= -127 || im >= 127 || im <= -127);
            to[2 * i] = (int16_t)(re * 4);
            to[2 * i + 1] = (int16_t)(im * 4);
        }
        iq += 2 * (size_t)k;
        n -= k;
        c->t += k * c->tick;
        c->fill += k;
        if (c->fill < c->samples) {
            continue;
        }
        c->iq = NULL;
        c->out.put(c->out.ctx, c->t_first, c->clipped);
    }
}
