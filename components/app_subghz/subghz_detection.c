#include "subghz_detection.h"
#include <string.h>

static sg_detection_channel_t *channel(sg_detection_t *d, uint32_t frequency)
{
    for (size_t i = 0; i < d->count; i++) {
        if (d->channels[i].frequency == frequency) {
            return &d->channels[i];
        }
    }
    if (d->count == SG_DETECTION_CHANNELS) {
        return NULL;
    }
    sg_detection_channel_t *c = &d->channels[d->count++];
    *c = (sg_detection_channel_t){.frequency = frequency};
    return c;
}
void sg_detection_begin(sg_detection_t *d, const sg_observation_t *obs, size_t n)
{
    memset(d, 0, sizeof(*d));
    for (size_t i = 0; i < n; i++) {
        sg_detection_channel_t *c = channel(d, obs[i].frequency);
        if (c) {
            c->samples = obs[i].samples;
            c->hits = obs[i].hits;
        }
    }
}
/* Counts the hits a channel gained since its last observation. */
static void channel_observe(sg_detection_channel_t *c, const sg_observation_t *o)
{
    if (o->hits < c->hits || o->samples < c->samples) {
        c->fresh_hits = 0;
    } else if (o->hits > c->hits) {
        c->fresh_hits += o->hits - c->hits;
    }
    if (o->age_ms > 800) {
        c->fresh_hits = 0;
    }
    c->hits = o->hits;
    c->samples = o->samples;
}

/* The button is released once the channel stays quiet for half a second. */
static void release_observe(sg_detection_t *d, const sg_observation_t *candidate, bool new_hit, uint32_t now)
{
    if (!new_hit && candidate->rssi_dbm < d->floor_dbm + 8) {
        if (!d->quiet_reads) {
            d->quiet_started = now;
        }
        d->quiet_reads++;
        if (d->quiet_reads >= 3 && now - d->quiet_started >= 500) {
            d->phase = SG_PRESS_AGAIN;
            d->started = now;
        }
    } else {
        d->quiet_reads = 0;
    }
}

void sg_detection_update(sg_detection_t *d, const sg_observation_t *obs, size_t n, uint32_t now)
{
    if (d->phase == SG_CHANNEL_READY) {
        return;
    }
    const sg_observation_t *best = NULL;
    const sg_observation_t *candidate = NULL;
    float score = 0;
    for (size_t i = 0; i < n; i++) {
        const sg_observation_t *o = &obs[i];
        sg_detection_channel_t *c = channel(d, o->frequency);
        if (!c) {
            continue;
        }
        if (o->frequency == d->frequency) {
            candidate = o;
        }
        channel_observe(c, o);
        /* A remembered peak is not a current candidate. Rank its latest hit
         * against its own floor, rather than against a different band's RSSI. */
        float above = o->hit_dbm - o->floor_dbm;
        bool rejected = c->rejected_until && (int32_t)(now - c->rejected_until) < 0;
        if (!rejected && c->fresh_hits >= 3 && o->age_ms <= 600 && o->sample_age_ms <= 600 &&
            o->floor_dbm > -127 && above >= 12 && (!best || above > score)) {
            best = o;
            score = above;
        }
    }
    if (d->phase == SG_SEARCH) {
        if (best) {
            d->frequency = best->frequency;
            d->floor_dbm = best->floor_dbm;
            d->hit_dbm = best->hit_dbm;
            d->verify_hits = best->hits;
            d->verify_samples = best->samples;
            d->quiet_reads = 0;
            d->started = now;
            d->phase = SG_RELEASE;
        }
        return;
    }
    if (candidate && candidate->sample_age_ms <= 600 && candidate->samples != d->verify_samples) {
        bool new_hit = candidate->hits != d->verify_hits;
        d->verify_samples = candidate->samples;
        if (d->phase == SG_RELEASE) {
            release_observe(d, candidate, new_hit, now);
            d->verify_hits = candidate->hits;
        } else if (candidate->hits >= d->verify_hits + 3 && candidate->age_ms <= 600 &&
                   candidate->hit_dbm >= d->floor_dbm + 12) {
            d->phase = SG_CHANNEL_READY;
            return;
        }
    }
    /* An unrelated carrier that never stops is rejected, rather than becoming
     * an unsupported-remote result after twelve seconds on the wrong channel. */
    uint32_t timeout = d->phase == SG_RELEASE ? 6000 : 10000;
    if (now - d->started >= timeout) {
        sg_detection_channel_t *c = channel(d, d->frequency);
        if (c) {
            c->rejected_until = now + 15000;
        }
        for (size_t i = 0; i < d->count; i++) {
            d->channels[i].fresh_hits = 0;
        }
        d->frequency = 0;
        d->phase = SG_SEARCH;
    }
}
