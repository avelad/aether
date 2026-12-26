#include "dc_track.h"

#include <string.h>

/* How far from its place a frame may fall: what the two clocks can drift
 * apart, 25 parts in a million, and some samples. After a few seconds two
 * bases could be taken for each other, so the place is forgotten. */
#define SLACK        96
#define DRIFT(ticks) ((ticks) / 40000)
#define KEEP         (6 * DC_TICKS)
#define SMOOTH       0.35f

void dc_track_init(dc_track_t *t)
{
    memset(t, 0, sizeof *t);
    for (int c = 0; c < DC_CARRIERS; c++) {
        for (int i = 0; i < DC_HISTORY; i++) {
            t->strongest[c][i] = DC_QUIET;
        }
    }
}
void dc_restart(dc_track_t *t)
{
    for (int i = 0; i < DC_BASES; i++) {
        t->base[i].info = 0;
        memset(t->base[i].bearer, 0, sizeof t->base[i].bearer);
    }
}

dc_base_t *dc_find(dc_track_t *t, uint64_t rfpi)
{
    for (int i = 0; i < DC_BASES && rfpi; i++) {
        if (t->base[i].rfpi == rfpi) {
            return &t->base[i];
        }
    }
    return NULL;
}
/* A place for a new base: a free one, or the one unheard for longest; one
 * heard only once goes before any that was confirmed. */
static dc_base_t *place(dc_track_t *t)
{
    dc_base_t *to = NULL;
    for (int i = 0; i < DC_BASES; i++) {
        dc_base_t *b = &t->base[i];
        if (!b->rfpi) {
            return b;
        }
        if (!to || dc_shown(b) < dc_shown(to) || (dc_shown(b) == dc_shown(to) && b->last < to->last)) {
            to = b;
        }
    }
    return to;
}

static bool falls_on(const dc_bearer_t *r, int64_t at, int carrier)
{
    const int64_t gone = at - r->at;
    if (!r->at || r->carrier != carrier || gone < 0 || gone > KEEP) {
        return false;
    }
    int64_t off = gone % DC_FRAME;
    off = off > DC_FRAME / 2 ? DC_FRAME - off : off;
    return off <= SLACK + DRIFT(gone);
}
static dc_bearer_t *bearer(dc_base_t *b, int64_t at, int carrier)
{
    for (int i = 0; i < DC_BEARERS; i++) {
        if (falls_on(&b->bearer[i], at, carrier)) {
            return &b->bearer[i];
        }
    }
    return NULL;
}
/* Whose a frame is that does not say so: the base that sends in that place,
 * if there is only one. */
static dc_base_t *owner(dc_track_t *t, int64_t at, int carrier)
{
    dc_base_t *one = NULL;
    for (int i = 0; i < DC_BASES; i++) {
        dc_base_t *b = &t->base[i];
        if (b->rfpi && bearer(b, at, carrier)) {
            if (one) {
                return NULL;
            }
            one = b;
        }
    }
    return one;
}

static void in_history(dc_base_t *b, int64_t at, float level)
{
    const int64_t s = at / DC_TICKS;
    for (; b->newest < s; b->newest++) {
        if (s - b->newest > DC_HISTORY) {
            b->newest = s - DC_HISTORY;
        }
        b->in_second[(b->newest + 1) % DC_HISTORY] = 0;
    }
    if (b->newest - s >= DC_HISTORY) {
        return;
    }
    const int i = (int)(s % DC_HISTORY);
    const int n = b->in_second[i];
    b->second[i] = n ? b->second[i] + (level - b->second[i]) / (float)(n + 1) : level;
    b->in_second[i] = (uint8_t)(n < 200 ? n + 1 : n);
}

void dc_heard(dc_track_t *t, int64_t at, int carrier, float level, const dc_msg_t *m)
{
    dc_base_t *b;
    if (m->kind == DC_MSG_IDENTITY) {
        b = dc_find(t, m->rfpi);
        if (!b) {
            b = place(t);
            *b = (dc_base_t){.rfpi = m->rfpi, .first = at, .last = at, .level = level, .newest = at / DC_TICKS};
        }
        /* Another base's place no more. */
        for (int i = 0; i < DC_BASES; i++) {
            dc_bearer_t *r = &t->base[i] == b ? NULL : bearer(&t->base[i], at, carrier);
            if (r) {
                r->at = 0;
            }
        }
    } else {
        b = owner(t, at, carrier);
        if (!b) {
            return;
        }
    }
    dc_bearer_t *r = bearer(b, at, carrier);
    if (!r) {
        r = &b->bearer[0];
        for (int i = 1; i < DC_BEARERS; i++) {
            r = b->bearer[i].at < r->at ? &b->bearer[i] : r;
        }
    }
    *r = (dc_bearer_t){.carrier = carrier, .at = at};
    b->frames++;
    b->level = at - b->last > 3 * DC_TICKS ? level : b->level + SMOOTH * (level - b->level);
    b->last = at > b->last ? at : b->last;
    b->carrier = carrier;
    in_history(b, at, level);
    if (dc_is_information(m)) {
        b->info = at;
    }
    if (m->kind == DC_MSG_ABILITIES) {
        b->abilities = m->abilities;
        b->has_abilities = true;
    } else if (m->kind == DC_MSG_SYSTEM && m->carrier == carrier) {
        b->carriers = m->carriers;
        b->slot = m->slot;
        b->has_system = true;
    }
}

int64_t dc_next(const dc_base_t *b, int64_t from, bool info, int *carrier)
{
    const dc_bearer_t *r = &b->bearer[0];
    for (int i = 1; i < DC_BEARERS; i++) {
        r = b->bearer[i].at > r->at ? &b->bearer[i] : r;
    }
    if (!r->at || from - r->at > KEEP) {
        return 0;
    }
    *carrier = r->carrier;
    int64_t at = r->at;
    int64_t step = DC_FRAME;
    if (info && b->info) {
        /* It has to fall on this same place, a whole number of frames before. */
        const int64_t gone = r->at - b->info;
        const int64_t frames = (gone + DC_FRAME / 2) / DC_FRAME;
        const int64_t off = gone - frames * DC_FRAME;
        if (gone >= 0 && (off < 0 ? -off : off) <= SLACK + DRIFT(gone)) {
            at = r->at - frames % 16 * DC_FRAME;
            step = DC_INFO;
        }
    }
    return at >= from ? at : at + (from - at + step - 1) / step * step;
}

float dc_past(const dc_base_t *b, int64_t now, int back)
{
    const int64_t s = now / DC_TICKS - back;
    if (s < 0 || s > b->newest || b->newest - s >= DC_HISTORY || !b->in_second[s % DC_HISTORY] ||
        s < b->first / DC_TICKS) {
        return DC_QUIET;
    }
    return b->second[s % DC_HISTORY];
}

void dc_levels(dc_track_t *t, int64_t at, const float level[DC_CARRIERS])
{
    const int64_t s = at / DC_TICKS;
    if (s - t->newest > DC_HISTORY) {
        t->newest = s - DC_HISTORY;
    }
    for (; t->newest < s; t->newest++) {
        for (int c = 0; c < DC_CARRIERS; c++) {
            t->strongest[c][(t->newest + 1) % DC_HISTORY] = DC_QUIET;
        }
    }
    for (int c = 0; c < DC_CARRIERS; c++) {
        float *was = &t->strongest[c][s % DC_HISTORY];
        *was = level[c] > *was ? level[c] : *was;
    }
}
float dc_minute(const dc_track_t *t, int64_t now, int carrier)
{
    float most = DC_QUIET;
    for (int back = 0; back < DC_HISTORY; back++) {
        const int64_t s = now / DC_TICKS - back;
        if (s <= t->newest && s > t->newest - DC_HISTORY && s >= 0) {
            const float v = t->strongest[carrier][s % DC_HISTORY];
            most = v > most ? v : most;
        }
    }
    return most;
}
