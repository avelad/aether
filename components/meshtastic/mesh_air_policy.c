#include "mesh_air_policy.h"
#include <string.h>

void mesh_air_policy_init(mesh_air_policy_t *s, uint64_t now, uint16_t seed)
{
    memset(s, 0, sizeof *s);
    s->hour_ms = s->smooth_ms = now;
    s->sample_ms = now + 30000u;
    s->seed = seed;
    s->admission = s->filtering = 1;
    s->recommendation = 7;
    s->revision = 1;
}
static bool passes(uint16_t hash, unsigned denominator)
{
    return !(hash & (denominator - 1));
}
void mesh_air_policy_heard(mesh_air_policy_t *s, uint32_t node, uint8_t hops)
{
    const uint16_t hash = (uint16_t)((node * 2654435761u) >> 16) ^ s->seed;
    if (!passes(hash, s->admission)) {
        return;
    }
    if (hops > 7) {
        hops = 7;
    }
    for (unsigned i = 0; i < s->count; i++) {
        if ((uint16_t)s->records[i] == hash) {
            const uint32_t next = (s->records[i] & 0xfff80000u) | ((uint32_t)hops << 16) | hash | (1u << 19);
            if (next != s->records[i]) {
                s->revision++;
            }
            s->records[i] = next;
            return;
        }
    }
    if (s->count * 100u / 128 >= 80) {
        unsigned n = 0;
        for (unsigned i = 0; i < s->count; i++) {
            if (s->records[i] >> 19) {
                s->records[n++] = s->records[i];
            }
        }
        s->count = (uint8_t)n;
        s->revision++;
        if (n * 100u / 128 >= 80 && s->admission < 128) {
            s->admission *= 2;
            if (s->filtering < s->admission) {
                s->filtering = s->admission;
            }
            s->hold = 13;
            n = 0;
            for (unsigned i = 0; i < s->count; i++) {
                if (passes((uint16_t)s->records[i], s->admission)) {
                    s->records[n++] = s->records[i];
                }
            }
            s->count = (uint8_t)n;
        }
    }
    /* A trim can change the admission gate. Apply it to this new record too. */
    if (s->count < 128 && passes(hash, s->admission)) {
        s->records[s->count++] = hash | ((uint32_t)hops << 16) | (1u << 19);
        s->revision++;
    }
}

void mesh_air_policy_validate_heard(mesh_air_policy_t *s, uint32_t node, uint8_t hops)
{
    if (!s || !s->restored || !node || node == UINT32_MAX || hops > 7) {
        return;
    }
    if (hops > s->validation_max_hop) {
        s->validation_max_hop = hops;
    }
    for (unsigned i = 0; i < s->validation_count; i++) {
        if (s->validation_peers[i] == node) {
            return;
        }
    }
    if (s->validation_count < 40) {
        s->validation_peers[s->validation_count++] = node;
    }
}
static void roll_hour(mesh_air_policy_t *s)
{
    unsigned counts[8] = {0};
    unsigned total = 0;
    for (unsigned i = 0; i < s->count; i++) {
        const uint32_t r = s->records[i];
        if ((r >> 19) && passes((uint16_t)r, s->filtering)) {
            counts[(r >> 16) & 7]++;
            total++;
        }
    }
    s->estimated_nodes = (uint16_t)(total * s->filtering);
    unsigned cumulative = 0;
    unsigned suggested = 7;
    for (unsigned hop = 0; hop <= 7; hop++) {
        cumulative += counts[hop] * s->filtering;
        if (cumulative >= 40) {
            suggested = hop;
            break;
        }
    }
    unsigned polite;
    if (s->smoothed_util >= 25) {
        polite = 1;
    } else if (s->smoothed_util >= 20) {
        polite = 2;
    } else {
        polite = 4;
    }
    if (suggested < 7 && (cumulative + counts[suggested + 1] * s->filtering) * 4 <= 160 + 40 * polite) {
        suggested++;
    }
    if (s->congested) {
        s->recommendation = total ? (uint8_t)suggested : 7;
    } else if (s->recommendation < 7) {
        s->recommendation++;
    }
    if (total * 100u < 128u * 20u && s->admission > 1) {
        s->admission /= 2;
    }
    if (s->filtering > s->admission) {
        if (s->hold) {
            s->hold--;
        }
        if (!s->hold) {
            s->filtering /= 2;
        }
    }
    for (unsigned i = 0; i < s->count; i++) {
        const uint32_t r = s->records[i];
        s->records[i] = (r & 0x7ffffu) | (((r >> 19) << 1 & 0x1fffu) << 19);
    }
    s->warm = total != 0;
    s->revision++;
    if (s->restored && ++s->restored_hours >= 13) {
        s->restored = false;
        s->recommendation = 7;
        s->warm = false;
    }
}
void mesh_air_policy_tick(mesh_air_policy_t *s, uint64_t now, float util)
{
    if (!(util >= 0)) {
        util = 0;
    }
    if (util > 100) {
        util = 100;
    }
    /* Missing observations decay toward silence; only the latest interval
     * uses the current measured utilization. Work is bounded after long sleeps. */
    unsigned steps = (unsigned)((now - s->smooth_ms) / 10000u);
    if (steps) {
        s->smooth_ms += (uint64_t)steps * 10000u;
        if (steps > 3600) {
            steps = 3600;
        }
        while (steps-- > 1) {
            s->smoothed_util *= 127.0f / 128.0f;
        }
        s->smoothed_util += (util - s->smoothed_util) / 128.0f;
    }
    if (now >= s->sample_ms) {
        /* Missing ticks are not evidence of consecutive measured samples. */
        if (now - s->sample_ms >= 300000u) {
            s->confirmations = 0;
        }
        s->sample_ms = now + 300000u;
        const unsigned rounded = (unsigned)(s->smoothed_util + 0.5f);
        if (s->congested ? rounded <= 12 : rounded >= 20) {
            s->confirmations++;
        } else {
            s->confirmations = 0;
        }
        if (s->confirmations >= 3) {
            s->congested = !s->congested;
            s->confirmations = 0;
        }
    }
    /* Each elapsed hour ages the histogram, including periods off-profile.
     * Thirteen empty hours invalidate all samples and restore the user limit. */
    unsigned hours = (unsigned)((now - s->hour_ms) / 3600000u);
    if (hours) {
        s->hour_ms += (uint64_t)hours * 3600000u;
        if (hours > 14) {
            hours = 14;
        }
        while (hours--) {
            roll_hour(s);
        }
    }
    if (s->restored) {
        s->warm = s->validation_count >= 40 && s->congested;
    }
}
uint8_t mesh_air_policy_hops(const mesh_air_policy_t *s, uint8_t max, bool enabled)
{
    if (max > 7) {
        max = 7;
    }
    uint8_t recommendation = s->recommendation;
    if (s->restored && recommendation <= s->validation_max_hop) {
        recommendation = s->validation_max_hop < 7 ? s->validation_max_hop + 1 : 7;
    }
    return enabled && s->warm && recommendation < max ? recommendation : max;
}
uint32_t mesh_air_policy_interval(uint32_t base, unsigned online, uint8_t sf, uint32_t bw, bool enabled)
{
    if (!enabled || online <= 40 || sf > 12 || !bw) {
        return base;
    }
    const double scaled = base * (1.0 + (online - 40) * (double)(1u << sf) * 10.0 / bw);
    return scaled >= UINT32_MAX ? UINT32_MAX : (uint32_t)scaled;
}
bool mesh_air_policy_polite(float channel, uint32_t tx, uint32_t limit, bool enabled)
{
    return !enabled || (channel < 25.0f && limit && tx < limit / 2u);
}
