#include "mesh_geofence.h"
#include "mesh_position.h"
#include <math.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "esp_attr.h"
#else
#define EXT_RAM_BSS_ATTR
#endif

typedef struct {
    uint32_t zone, node, definition, source_s;
    int32_t lat, lon;
    uint64_t heard_ms;
    uint8_t state;
    uint8_t precision;
    uint16_t hash_slot;
    bool self, uncertain;
} pair_t;
EXT_RAM_BSS_ATTR static pair_t s_pairs[MESH_GF_PAIRS];
#define GF_HASH_SIZE (MESH_GF_PAIRS * 2)
#define GF_HASH_TOMB UINT16_MAX
EXT_RAM_BSS_ATTR static uint16_t s_pair_hash[GF_HASH_SIZE], s_free_pairs[MESH_GF_PAIRS];
static unsigned s_free_count, s_hash_tombs;
static bool s_pairs_initialized;
static uint64_t s_reclaim_second;
EXT_RAM_BSS_ATTR static mesh_gf_event_t s_pending[MESH_WPS_MAX];
EXT_RAM_BSS_ATTR static mesh_gf_event_t s_history[MESH_GF_HISTORY];
static unsigned s_head, s_count, s_history_n;
static uint32_t s_history_rev;
static bool s_capacity;

static void pairs_init(void)
{
    if (s_pairs_initialized) {
        return;
    }
    memset(s_pairs, 0, sizeof s_pairs);
    memset(s_pair_hash, 0, sizeof s_pair_hash);
    for (unsigned i = 0; i < MESH_GF_PAIRS; i++) {
        s_free_pairs[i] = (uint16_t)i;
    }
    s_free_count = MESH_GF_PAIRS;
    s_hash_tombs = 0;
    s_pairs_initialized = true;
}

static pair_t *pair_find(uint32_t zone, uint32_t node, bool self, unsigned *vacant)
{
    unsigned slot = ((zone * 2654435761u) ^ (node * 2246822519u) ^ (self ? 0x9e3779b9u : 0)) % GF_HASH_SIZE;
    unsigned first = GF_HASH_SIZE;
    for (unsigned probe = 0; probe < GF_HASH_SIZE; probe++, slot = (slot + 1) % GF_HASH_SIZE) {
        const uint16_t entry = s_pair_hash[slot];
        if (entry == GF_HASH_TOMB) {
            if (first == GF_HASH_SIZE) {
                first = slot;
            }
            continue;
        }
        if (!entry) {
            if (vacant) {
                *vacant = first == GF_HASH_SIZE ? slot : first;
            }
            return NULL;
        }
        pair_t *p = &s_pairs[entry - 1];
        if (p->zone == zone && p->node == node && p->self == self) {
            return p;
        }
    }
    if (vacant) {
        *vacant = first;
    }
    return NULL;
}

static void pair_release(pair_t *p)
{
    s_pair_hash[p->hash_slot] = GF_HASH_TOMB;
    s_hash_tombs++;
    s_free_pairs[s_free_count++] = (uint16_t)(p - s_pairs);
    memset(p, 0, sizeof *p);
}

static void pairs_rehash(void)
{
    if (s_hash_tombs <= GF_HASH_SIZE / 4) {
        return;
    }
    memset(s_pair_hash, 0, sizeof s_pair_hash);
    s_hash_tombs = 0;
    for (unsigned i = 0; i < MESH_GF_PAIRS; i++) {
        if (s_pairs[i].zone) {
            pair_t *p = &s_pairs[i];
            unsigned slot = 0;
            pair_find(p->zone, p->node, p->self, &slot);
            p->hash_slot = (uint16_t)slot;
            s_pair_hash[slot] = (uint16_t)(i + 1);
        }
    }
}

static uint32_t definition(const mesh_wp_t *w)
{
    /* Explicit fields: no padding, strings or transmit state in the baseline. */
    const uint32_t values[] = {w->id, (uint32_t)w->lat, (uint32_t)w->lon, w->radius_m, w->has_box,
        (uint32_t)w->box.west, (uint32_t)w->box.south, (uint32_t)w->box.east, (uint32_t)w->box.north,
        w->alerts, w->target, w->profile};
    uint32_t h = 2166136261u;
    for (unsigned i = 0; i < sizeof values / sizeof values[0]; i++) {
        h = (h ^ values[i]) * 16777619u;
    }
    return h;
}

static bool armed(const mesh_wp_t *w, uint32_t now_s)
{
    return w && (w->alerts & MESH_GF_ENABLED) && (w->alerts & (MESH_GF_ENTER | MESH_GF_EXIT)) &&
           mesh_wp_has_area(w) && mesh_wp_geometry_valid(w) && mesh_wp_active(w, now_s);
}

void mesh_gf_clear(void)
{
    s_pairs_initialized = false;
    pairs_init();
    s_reclaim_second = 0;
    s_head = s_count = s_history_n = 0;
    s_history_rev++;
    s_capacity = false;
}

static double distance(int32_t lat1, int32_t lon1, int32_t lat2, int32_t lon2)
{
    const double radians = 0.017453292519943295 / 1e7;
    const double a = lat1 * radians;
    const double b = lat2 * radians;
    const double dy = sin((b - a) / 2);
    const double dx = sin(((double)lon2 - lon1) * radians / 2);
    const double h = fmin(1.0, fmax(0.0, dy * dy + cos(a) * cos(b) * dx * dx));
    return 12742000.0 * atan2(sqrt(h), sqrt(1 - h));
}

mesh_gf_state_t mesh_gf_classify(const mesh_wp_t *w, int32_t lat, int32_t lon, uint8_t precision)
{
    if (!mesh_wp_geometry_valid(w) || !mesh_wp_has_area(w) || precision > 32 || lat < -900000000 ||
        lat > 900000000 || lon < -1800000000 || lon > 1800000000) {
        return MESH_GF_UNKNOWN;
    }
    const double cell = mesh_position_bucket_cm(precision) / 100.0;
    /* A circumscribed circle contains the entire latitude/longitude cell. */
    const double uncertainty = cell * 0.7071067811865476;
    const double margin = w->radius_m ? fmin(10.0, w->radius_m * 0.1) : 10.0;
    bool inside = false, outside = true;
    if (w->radius_m) {
        const double d = distance(w->lat, w->lon, lat, lon);
        inside = d + uncertainty + margin < w->radius_m;
        outside = d - uncertainty - margin > w->radius_m;
    }
    if (w->has_box) {
        const double dy = (uncertainty + margin) / 111195.0 * 1e7;
        const double c = fabs(cos(lat / 1e7 * 0.017453292519943295));
        const double dx = c < 1e-10 ? 3600000000.0 : dy / c;
        const bool bin = (double)lat - dy > w->box.south && (double)lat + dy < w->box.north &&
                         (double)lon - dx > w->box.west && (double)lon + dx < w->box.east;
        const bool bout = (double)lat + dy < w->box.south || (double)lat - dy > w->box.north ||
                          (double)lon + dx < w->box.west || (double)lon - dx > w->box.east;
        inside |= bin;
        outside &= bout;
    }
    if (inside) {
        return MESH_GF_INSIDE;
    }
    if (outside) {
        return MESH_GF_OUTSIDE;
    }
    return MESH_GF_UNKNOWN;
}

void mesh_gf_tick(uint64_t now_ms, uint32_t now_s)
{
    pairs_init();
    bool room = false;
    for (unsigned i = 0; i < MESH_GF_PAIRS; i++) {
        pair_t *p = &s_pairs[i];
        if (!p->zone) {
            room = true;
            continue;
        }
        const mesh_wp_t *w = mesh_wps_find(p->zone);
        if (!armed(w, now_s) || p->definition != definition(w)) {
            pair_release(p);
            room = true;
        } else if (now_ms - p->heard_ms > (p->self ? MESH_GF_SELF_AGE_MS : MESH_GF_REMOTE_AGE_MS)) {
            p->state = MESH_GF_UNKNOWN;
            room = true;
        }
    }
    if (room && s_count < MESH_WPS_MAX) {
        s_capacity = false;
    }
}

bool mesh_gf_wants_self(uint32_t now_s)
{
    for (int i = 0; i < mesh_wps_count(); i++) {
        const mesh_wp_t *w = mesh_wps_at(i);
        if (armed(w, now_s) && w->target != MESH_GF_OTHERS) {
            return true;
        }
    }
    return false;
}

void mesh_gf_suspend(bool self)
{
    pairs_init();
    for (unsigned i = 0; i < MESH_GF_PAIRS; i++) {
        if (s_pairs[i].zone && s_pairs[i].self == self) {
            pair_release(&s_pairs[i]);
        }
    }
}

typedef struct {
    uint32_t node;
    bool self;
    uint32_t profile;
    int32_t lat;
    int32_t lon;
    uint8_t precision;
    uint32_t source_s;
    uint64_t now_ms;
    uint32_t now_s;
} gf_fix_t;
/* Preserve stale rows for inspection until space is needed. A full table
 * is swept at most once per second, not once per zone/RX. */
static void pairs_reclaim(uint64_t now_ms)
{
    if (s_free_count || now_ms / 1000 == s_reclaim_second) {
        return;
    }
    s_reclaim_second = now_ms / 1000;
    for (unsigned j = 0; j < MESH_GF_PAIRS; j++) {
        pair_t *q = &s_pairs[j];
        if (q->zone && now_ms - q->heard_ms > (q->self ? MESH_GF_SELF_AGE_MS : MESH_GF_REMOTE_AGE_MS)) {
            pair_release(q);
        }
    }
}
/* A fresh row in hash slot `slot`, or NULL when the table is full. */
static pair_t *pair_claim(unsigned slot, uint64_t now_ms)
{
    pairs_reclaim(now_ms);
    if (!s_free_count || slot == GF_HASH_SIZE) {
        s_capacity = true;
        return NULL;
    }
    const unsigned index = s_free_pairs[--s_free_count];
    pair_t *p = &s_pairs[index];
    memset(p, 0, sizeof *p);
    p->hash_slot = (uint16_t)slot;
    if (s_pair_hash[slot] == GF_HASH_TOMB) {
        s_hash_tombs--;
    }
    s_pair_hash[slot] = (uint16_t)(index + 1);
    return p;
}
static void event_record(const mesh_gf_event_t *event)
{
    if (s_count < MESH_WPS_MAX) {
        s_pending[(s_head + s_count++) % MESH_WPS_MAX] = *event;
    } else {
        s_capacity = true;
    }
    memmove(s_history + 1, s_history,
        sizeof *s_history * (s_history_n < MESH_GF_HISTORY ? s_history_n++ : MESH_GF_HISTORY - 1));
    s_history[0] = *event;
    s_history_rev++;
}
/* Classify one fix against one zone, raising an event on a watched crossing. */
static void pair_update(pair_t *p, const mesh_wp_t *w, const gf_fix_t *f)
{
    const uint32_t hash = definition(w);
    if (p->zone && p->definition == hash && f->source_s && p->source_s && f->source_s <= p->source_s) {
        return;
    }
    if (p->definition != hash ||
        f->now_ms - p->heard_ms > (f->self ? MESH_GF_SELF_AGE_MS : MESH_GF_REMOTE_AGE_MS)) {
        p->state = MESH_GF_UNKNOWN;
    }
    const mesh_gf_state_t state = mesh_gf_classify(w, f->lat, f->lon, f->precision);
    const bool crossing = state != MESH_GF_UNKNOWN && p->state != MESH_GF_UNKNOWN && state != p->state;
    if (crossing && (w->alerts & (state == MESH_GF_INSIDE ? MESH_GF_ENTER : MESH_GF_EXIT))) {
        const mesh_gf_event_t event = {.zone = w->id,
            .node = f->node,
            .self = f->self,
            .profile = f->profile,
            .time_s = f->now_s,
            .lat = f->lat,
            .lon = f->lon,
            .entered = state == MESH_GF_INSIDE};
        event_record(&event);
    }
    p->zone = w->id;
    p->node = f->node;
    p->self = f->self;
    p->definition = hash;
    p->source_s = f->source_s;
    p->heard_ms = f->now_ms;
    p->uncertain = state == MESH_GF_UNKNOWN;
    p->lat = f->lat;
    p->lon = f->lon;
    p->precision = f->precision;
    if (state != MESH_GF_UNKNOWN) {
        p->state = (uint8_t)state;
    }
}
static bool zone_watches(const mesh_wp_t *w, const gf_fix_t *f)
{
    return armed(w, f->now_s) && !(f->self && w->target == MESH_GF_OTHERS) &&
           !(!f->self && (w->target == MESH_GF_SELF || w->profile != f->profile));
}
/* A remote fix more than the age limit old, or from >2 min in the future. */
static bool remote_stale(uint32_t source_s, uint32_t now_s)
{
    return mesh_wp_clock_ok(now_s) && mesh_wp_clock_ok(source_s) &&
           ((now_s > source_s && now_s - source_s > MESH_GF_REMOTE_AGE_MS / 1000) ||
               (source_s > now_s && source_s - now_s > 120));
}
void mesh_gf_position(uint32_t node, bool self, bool favourite, uint32_t profile, int32_t lat, int32_t lon,
    uint8_t precision, uint32_t source_s, uint64_t now_ms, uint32_t now_s)
{
    if (!self && (!node || !profile)) {
        return;
    }
    pairs_init();
    pairs_rehash();
    if (!self && remote_stale(source_s, now_s)) {
        return;
    }
    const gf_fix_t f = {node, self, profile, lat, lon, precision, source_s, now_ms, now_s};
    for (int i = 0; i < mesh_wps_count(); i++) {
        const mesh_wp_t *w = mesh_wps_at(i);
        if (!zone_watches(w, &f)) {
            continue;
        }
        unsigned slot = GF_HASH_SIZE;
        pair_t *p = pair_find(w->id, node, self, &slot);
        if (!self && (w->alerts & MESH_GF_FAVOURITES) && !favourite) {
            if (p) {
                pair_release(p);
            }
            continue;
        }
        if (!p) {
            p = pair_claim(slot, now_ms);
        }
        if (p) {
            pair_update(p, w, &f);
        }
    }
}

bool mesh_gf_pop(mesh_gf_event_t *out)
{
    if (!out || !s_count) {
        return false;
    }
    *out = s_pending[s_head];
    s_head = (s_head + 1) % MESH_WPS_MAX;
    s_count--;
    return true;
}
int mesh_gf_history_count(void)
{
    return (int)s_history_n;
}
uint32_t mesh_gf_history_revision(void)
{
    return s_history_rev;
}
bool mesh_gf_history_at(int index, mesh_gf_event_t *out)
{
    if (!out || index < 0 || (unsigned)index >= s_history_n) {
        return false;
    }
    *out = s_history[index];
    return true;
}
void mesh_gf_history_restore(const mesh_gf_event_t *event)
{
    if (!event || !event->zone) {
        return;
    }
    const unsigned count = s_history_n < MESH_GF_HISTORY ? s_history_n++ : MESH_GF_HISTORY - 1;
    memmove(s_history + 1, s_history, sizeof *s_history * count);
    s_history[0] = *event;
    s_history_rev++;
}
void mesh_gf_summary(uint32_t zone, uint64_t now_ms, mesh_gf_summary_t *out)
{
    if (!out) {
        return;
    }
    memset(out, 0, sizeof *out);
    out->capacity = s_capacity;
    for (unsigned i = 0; i < MESH_GF_PAIRS; i++) {
        const pair_t *p = &s_pairs[i];
        if (p->zone != zone) {
            continue;
        }
        if (now_ms - p->heard_ms > (p->self ? MESH_GF_SELF_AGE_MS : MESH_GF_REMOTE_AGE_MS)) {
            out->stale++;
        } else if (p->uncertain) {
            out->uncertain++;
        } else if (p->state == MESH_GF_INSIDE) {
            out->inside++;
        } else if (p->state == MESH_GF_OUTSIDE) {
            out->outside++;
        }
    }
}

int mesh_gf_watches(uint32_t zone, uint64_t now_ms, int start, mesh_gf_watch_t *out, int cap)
{
    int count = 0;
    if (start < 0 || cap < 0 || (!out && cap)) {
        return 0;
    }
    for (unsigned i = 0; i < MESH_GF_PAIRS; i++) {
        const pair_t *p = &s_pairs[i];
        if (p->zone != zone) {
            continue;
        }
        if (count >= start && count - start < cap) {
            const uint64_t age = now_ms - p->heard_ms;
            out[count - start] = (mesh_gf_watch_t){.node = p->node,
                .age_ms = age > UINT32_MAX ? UINT32_MAX : (uint32_t)age,
                .lat = p->lat,
                .lon = p->lon,
                .self = p->self,
                .precision_bits = p->precision,
                .state = p->uncertain || age > (p->self ? MESH_GF_SELF_AGE_MS : MESH_GF_REMOTE_AGE_MS)
                             ? MESH_GF_UNKNOWN
                             : (mesh_gf_state_t)p->state};
        }
        count++;
    }
    return count;
}
