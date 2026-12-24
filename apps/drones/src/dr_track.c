#include "dr_track.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* Two crystals differ by up to 40 millionths; once a drone's clock has been
 * measured, by the wander of the measure. */
#define PPM_UNKNOWN  40e-6
#define PPM_MEASURED 1.5e-6
#define GRID         10240000.0 /* DR_GRID, to reckon with */
#define SLACK        1600 /* ticks, 0.1 ms: what finding a frame's start is out by */
/* How long a grid stays good enough for a frame to fall inside a burst that
 * aims at it, which leaves 0.22 ms to either side. */
#define AIM_UNKNOWN  (14 * DR_TICKS) /* three times on a newer drone's channel */
#define AIM_MEASURED (130 * DR_TICKS)
#define MEASURE_OVER (2 * DR_TICKS)
#define HOP          7 /* the newer drones' channels: back on one every 7 frames */
#define HOP_WRAPPED  4 /* and 4 frames after it once in 256, when their count wraps */

static int64_t nearest(double x)
{
    return (int64_t)floor(x + .5);
}
static int64_t steps(const dr_drone_t *d, int64_t at)
{
    return nearest((double)(at - d->last) / d->grid);
}
/* How far from the drone's grid a frame is, and how far it may be. */
static bool on_grid(const dr_drone_t *d, int64_t at)
{
    if (!d->timed) {
        return false;
    }
    const double away = (double)(at - d->last);
    const double off = fabs(away - (double)steps(d, at) * d->grid);
    const double limit = SLACK + away * (d->measured ? PPM_MEASURED : PPM_UNKNOWN);
    return off < (limit < 8000 ? limit : 8000);
}
/* 1: the same one for sure; -1: another for sure; 0: they do not say. */
static int same(const dr_drone_t *d, const dr_msg_t *m)
{
    if (m->kind == DR_MSG_OPEN && d->msg.kind == DR_MSG_OPEN && m->serial[0] && d->msg.serial[0]) {
        return strcmp(m->serial, d->msg.serial) ? -1 : 1;
    }
    if (m->kind == DR_MSG_ENCRYPTED && d->msg.kind == DR_MSG_ENCRYPTED &&
        !memcmp(m->session, d->msg.session, sizeof m->session)) {
        return 1;
    }
    /* Another session is another flight, maybe of the same drone. */
    return (m->kind == DR_MSG_OPEN && d->msg.kind == DR_MSG_ENCRYPTED) ||
                   (m->kind == DR_MSG_ENCRYPTED && d->msg.kind == DR_MSG_OPEN)
               ? -1
               : 0;
}

static dr_drone_t *whose(dr_track_t *t, int64_t at, const dr_msg_t *m)
{
    dr_drone_t *by_time = NULL;
    for (int i = 0; i < DR_DRONES; i++) {
        dr_drone_t *d = &t->drone[i];
        if (!d->id) {
            continue;
        }
        const int s = same(d, m);
        if (s > 0) {
            return d;
        }
        if (s == 0 && !by_time && on_grid(d, at)) {
            by_time = d;
        }
    }
    return by_time;
}
static dr_drone_t *place_for(dr_track_t *t)
{
    dr_drone_t *old = &t->drone[0];
    for (int i = 0; i < DR_DRONES; i++) {
        dr_drone_t *d = &t->drone[i];
        if (!d->id) {
            return d;
        }
        if (d->last < old->last) {
            old = d;
        }
    }
    return old;
}

static void clock_in(dr_drone_t *d, int64_t at)
{
    if (!on_grid(d, at)) { /* it was switched off and on */
        d->anchor = at;
        d->grid = GRID;
        d->measured = false;
        return;
    }
    if (at - d->anchor < MEASURE_OVER) {
        return;
    }
    const int64_t n = nearest((double)(at - d->anchor) / d->grid);
    const double grid = (double)(at - d->anchor) / (double)n;
    if (fabs(grid / GRID - 1) < 2 * PPM_UNKNOWN) {
        d->grid = grid;
        d->measured = true;
    }
}
static void remember(dr_drone_t *d, int64_t at, float snr_db)
{
    const int64_t slot = (at - d->first) / (DR_HISTORY_S * DR_TICKS);
    int8_t v = (int8_t)(snr_db < 0 ? 0 : 60);
    if (snr_db > 0 && snr_db < 60) {
        v = (int8_t)lrintf(snr_db);
    }
    if (slot - d->slot >= DR_HISTORY) {
        memset(d->history, DR_NO_SIGNAL, sizeof d->history);
    } else {
        for (int64_t s = d->slot + 1; s < slot; s++) {
            d->history[s % DR_HISTORY] = DR_NO_SIGNAL;
        }
    }
    int8_t *h = &d->history[slot % DR_HISTORY];
    *h = slot == d->slot && *h > v ? *h : v;
    d->slot = slot;
}

dr_drone_t *dr_heard(dr_track_t *t, int64_t at, uint32_t khz, float snr_db, const dr_msg_t *m)
{
    dr_drone_t *d = whose(t, at, m);
    if (!d) {
        d = place_for(t);
        *d = (dr_drone_t){.id = ++t->last_id, .first = at, .last = at, .anchor = at, .grid = GRID};
        d->slot = -1;
        memset(d->history, DR_NO_SIGNAL, sizeof d->history);
    } else {
        /* A frame every step is an older drone, whose channel lasts 13; one
         * every seventh, most likely a newer one: until a message says. */
        const int64_t n = steps(d, at);
        if (d->radio == DR_RADIO_UNKNOWN && on_grid(d, at) && n > 0 && n <= HOP) {
            if (n == 1) {
                d->radio = DR_RADIO_OPEN;
            } else if (n == HOP || n == HOP_WRAPPED) {
                d->radio = DR_RADIO_ENCRYPTED;
            }
        }
        d->shown = true;
        clock_in(d, at);
    }
    d->last = at;
    d->timed = true;
    d->khz = khz;
    d->snr_db = snr_db;
    d->frames++;
    remember(d, at, snr_db);
    if (m->kind == DR_MSG_NONE) {
        return d;
    }
    d->shown = true;
    d->empty = m->kind == DR_MSG_EMPTY;
    if (m->kind == DR_MSG_OPEN || m->kind == DR_MSG_ENCRYPTED) {
        d->msg = *m;
        d->radio = m->kind == DR_MSG_OPEN ? DR_RADIO_OPEN : DR_RADIO_ENCRYPTED;
    }
    return d;
}

void dr_link_heard(dr_drone_t *l, uint32_t id, int64_t at, uint32_t khz, float snr_db)
{
    if (!l->id) {
        *l = (dr_drone_t){.id = id, .shown = true, .first = at, .slot = -1};
        memset(l->history, DR_NO_SIGNAL, sizeof l->history);
    }
    l->last = at;
    l->khz = khz;
    l->snr_db = snr_db;
    l->frames++;
    remember(l, at, snr_db);
}

void dr_forget(dr_track_t *t, int64_t now)
{
    for (int i = 0; i < DR_DRONES; i++) {
        dr_drone_t *d = &t->drone[i];
        /* One frame that never came again and nobody read was no drone. */
        const int64_t keep = d->shown ? DR_FORGET_S : DR_LOST_S;
        if (d->id && now - d->last > keep * DR_TICKS) {
            *d = (dr_drone_t){0};
        }
    }
}

static bool may_come(const dr_drone_t *d, int64_t n)
{
    return d->radio != DR_RADIO_ENCRYPTED || n % HOP == 0 || n % HOP == HOP_WRAPPED;
}
void dr_restart(dr_track_t *t)
{
    for (int i = 0; i < DR_DRONES; i++) {
        t->drone[i].timed = t->drone[i].measured = false;
    }
}
int64_t dr_next(dr_track_t *t, int64_t after, dr_drone_t **whose)
{
    dr_drone_t *who = NULL;
    int64_t when = 0;
    for (int i = 0; i < DR_DRONES; i++) {
        dr_drone_t *d = &t->drone[i];
        if (!d->id || !d->timed || after - d->last > (d->measured ? AIM_MEASURED : AIM_UNKNOWN)) {
            continue;
        }
        int64_t n = (int64_t)ceil((double)(after - d->last) / d->grid);
        n = n < 1 ? 1 : n;
        while (!may_come(d, n)) {
            n++;
        }
        const int64_t at = d->last + nearest((double)n * d->grid);
        /* Two at once: the one that has waited longer. */
        const bool clash = who && llabs(at - when) < DR_TICKS / 15;
        if (!who || (clash ? d->aimed < who->aimed : at < when)) {
            who = d;
            when = at;
        }
    }
    *whose = who;
    return when;
}

int dr_signal(const dr_drone_t *d, int64_t now, int back)
{
    const int64_t slot = (now - d->first) / (DR_HISTORY_S * DR_TICKS) - back;
    if (slot < 0 || slot > d->slot || d->slot - slot >= DR_HISTORY) {
        return DR_NO_SIGNAL;
    }
    return d->history[slot % DR_HISTORY];
}
int dr_drone_generation(const dr_drone_t *d)
{
    return d->msg.kind == DR_MSG_OPEN ? dr_generation(d->msg.product) : 0;
}
