#include "aprs_store.h"

#include <string.h>

#define FILE_MAGIC   0x53525041u /* "APRS" */
#define FILE_VERSION 1u
#define SAME_US      (30 * 1000000LL) /* the same packet by two paths */
#define DAY_S        86400

_Static_assert(sizeof(aprs_saved_t) == 336, "the file's record: a change needs another FILE_VERSION");

typedef struct {
    uint32_t magic;
    uint16_t version;
    uint16_t record;
    uint32_t count;
    uint32_t crc; /* of the records */
} head_t;

static uint32_t crc32(const uint8_t *b, size_t n)
{
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) {
        c ^= b[i];
        for (int k = 0; k < 8; k++) {
            c = c >> 1 ^ (0xEDB88320u & (0u - (c & 1)));
        }
    }
    return ~c;
}

/* An unterminated or unreadable name must not come back from the card. */
static bool ends(const char *s, size_t cap)
{
    for (size_t i = 0; i < cap; i++) {
        if (!s[i]) {
            return true;
        }
    }
    return false;
}

int aprs_store_find(const aprs_store_t *st, const char *name, bool object)
{
    for (int i = 0; i < st->slots; i++) {
        const aprs_entry_t *e = &st->e[i];
        if (e->used && e->s.object == object && strcmp(e->s.name, name) == 0) {
            return i;
        }
    }
    return -1;
}

int aprs_store_count(const aprs_store_t *st, bool repeaters)
{
    int n = 0;
    for (int i = 0; i < st->slots; i++) {
        n += st->e[i].used && (bool)st->e[i].s.repeater == repeaters;
    }
    return n;
}

/* Heard before: this session after the ones before it, then by date. */
static bool older(const aprs_entry_t *a, const aprs_entry_t *b)
{
    if (a->heard_us != b->heard_us) {
        return a->heard_us < b->heard_us;
    }
    return a->s.heard < b->s.heard;
}

static int place(aprs_store_t *st, int keep)
{
    int old = -1;
    for (int i = 0; i < APRS_ENTRIES_MAX; i++) {
        if (i >= st->slots) {
            st->slots = i + 1;
            return i;
        }
        if (!st->e[i].used) {
            return i;
        }
        if (i != keep && (old < 0 || older(&st->e[i], &st->e[old]))) {
            old = i;
        }
    }
    return old;
}

static void take(aprs_saved_t *s, const aprs_packet_t *p)
{
    /* What each kind of packet says replaces what the last such one said. */
    uint32_t replaced = 0;
    if (p->has & APRS_HAS_POS) {
        replaced = APRS_HAS_POS | APRS_HAS_MOVE | APRS_HAS_ALT;
        s->lat_e6 = (int32_t)(p->lat * 1e6 + (p->lat < 0 ? -0.5 : 0.5));
        s->lon_e6 = (int32_t)(p->lon * 1e6 + (p->lon < 0 ? -0.5 : 0.5));
        s->course = p->course;
        s->speed_kmh = p->speed_kmh;
        s->alt_m = p->alt_m;
    }
    if (p->has & APRS_WEATHER_BITS) {
        replaced |= APRS_WEATHER_BITS;
        s->temp_c = p->temp_c;
        s->humidity = p->humidity;
        s->press_hpa = p->press_hpa;
        s->wind_dir = p->wind_dir;
        s->wind_kmh = p->wind_kmh;
        s->gust_kmh = p->gust_kmh;
        s->rain1_mm = p->rain1_mm;
        s->rain24_mm = p->rain24_mm;
    }
    if (p->has & APRS_HAS_FREQ) {
        replaced |= APRS_HAS_FREQ | APRS_HAS_SHIFT;
        s->freq_hz = p->freq_hz;
        s->shift_hz = p->shift_hz;
        s->mode = (uint8_t)p->mode;
        s->tone = (uint8_t)p->tone;
        s->tone_x10 = p->tone_x10;
    }
    if (p->has & APRS_HAS_RANGE) {
        s->range_km = p->range_km;
    }
    if (p->has & APRS_HAS_BATT) {
        s->batt_mv = p->batt_mv;
    }
    s->has = (s->has & ~replaced) | p->has;
    if (p->code) {
        s->table = p->table;
        s->code = p->code;
    }
    if (p->kind == APRS_STATUS) {
        memcpy(s->status, p->comment, sizeof s->status);
    } else if (p->has & APRS_HAS_POS) {
        memcpy(s->comment, p->comment, sizeof s->comment);
        s->repeater = aprs_is_repeater(p);
    }
}

int aprs_store_add(aprs_store_t *st, const aprs_packet_t *p, const aprs_heard_t *h, int keep)
{
    const bool object = p->kind == APRS_OBJECT;
    int i = aprs_store_find(st, p->name, object);
    if (p->killed) {
        if (i >= 0) {
            st->e[i].used = false;
        }
        return -1;
    }
    const bool fresh = i < 0;
    if (fresh) {
        i = place(st, keep);
        if (i < 0) {
            return -1;
        }
        memset(&st->e[i], 0, sizeof st->e[i]);
    }
    aprs_entry_t *e = &st->e[i];
    aprs_saved_t *s = &e->s;
    if (fresh) {
        e->used = true;
        e->first_us = h->us;
        s->first = h->unix;
        s->object = object;
        memcpy(s->name, p->name, sizeof s->name);
    }
    /* A digipeater sends again what was already heard: one beacon, and the
     * author's own signal says more than the digipeater's. */
    if (e->hash_us && e->hash == p->hash && h->us - e->hash_us < SAME_US) {
        if (p->relay[0] || !s->via[0]) {
            return i;
        }
    } else {
        s->count++;
        e->hash = p->hash;
        e->hash_us = h->us;
        if (p->has & APRS_HAS_POS) {
            const int64_t gap = (h->us - e->pos_us) / 1000000;
            if (e->pos_us && gap > 0) {
                memmove(s->gap_s + 1, s->gap_s, sizeof s->gap_s - sizeof s->gap_s[0]);
                s->gap_s[0] = (uint16_t)(gap < UINT16_MAX ? gap : UINT16_MAX);
            }
            e->pos_us = h->us;
        }
    }
    memcpy(s->via, p->relay, sizeof s->via);
    memcpy(s->by, p->from, sizeof s->by);
    e->heard_us = h->us;
    s->heard = h->unix;
    s->unsure = 0;
    s->rssi_x2 = h->rssi_x2;
    s->snr_x4 = h->snr_x4;
    take(s, p);
    return i;
}

int64_t aprs_store_age(const aprs_entry_t *e, int64_t now_us, int64_t now_unix)
{
    if (e->heard_us) {
        return now_us > e->heard_us ? (now_us - e->heard_us) / 1000000 : 0;
    }
    if (!now_unix || !e->s.heard || e->s.unsure) {
        return -1;
    }
    return now_unix > e->s.heard ? now_unix - e->s.heard : 0;
}

uint32_t aprs_store_interval(const aprs_entry_t *e)
{
    /* The middle of the last ones: a beacon missed doubles a gap and does not
     * move it. Two are the least that say anything. */
    uint16_t g[APRS_GAPS_MAX];
    int n = 0;
    for (int i = 0; i < APRS_GAPS_MAX && e->s.gap_s[i]; i++) {
        int k = n++;
        for (; k > 0 && g[k - 1] > e->s.gap_s[i]; k--) {
            g[k] = g[k - 1];
        }
        g[k] = e->s.gap_s[i];
    }
    return n < 2 ? 0 : g[(n - 1) / 2];
}

void aprs_store_date(aprs_store_t *st, int64_t now_us, int64_t now_unix)
{
    if (!now_unix) {
        return;
    }
    for (int i = 0; i < st->slots; i++) {
        aprs_entry_t *e = &st->e[i];
        if (e->used && e->heard_us && !e->s.heard) {
            e->s.heard = now_unix - (now_us - e->heard_us) / 1000000;
        }
        if (e->used && e->first_us && !e->s.first) {
            e->s.first = now_unix - (now_us - e->first_us) / 1000000;
        }
    }
}

bool aprs_store_expire(aprs_store_t *st, int64_t now_us, int64_t now_unix, int keep)
{
    bool any = false;
    for (int i = 0; now_unix && i < st->slots; i++) {
        aprs_entry_t *e = &st->e[i];
        const int64_t age = e->heard_us ? (now_us - e->heard_us) / 1000000 : now_unix - e->s.heard;
        if (e->used && i != keep && age > (int64_t)APRS_KEEP_DAYS * DAY_S) {
            e->used = false;
            any = true;
        }
    }
    return any;
}

size_t aprs_store_size(const aprs_store_t *st)
{
    return sizeof(head_t) +
           (size_t)(aprs_store_count(st, false) + aprs_store_count(st, true)) * sizeof(aprs_saved_t);
}

size_t aprs_store_encode(const aprs_store_t *st, uint8_t *out)
{
    uint8_t *at = out + sizeof(head_t);
    head_t h = {.magic = FILE_MAGIC, .version = FILE_VERSION, .record = sizeof(aprs_saved_t)};
    for (int i = 0; i < st->slots; i++) {
        if (st->e[i].used) {
            memcpy(at, &st->e[i].s, sizeof(aprs_saved_t));
            at += sizeof(aprs_saved_t);
            h.count++;
        }
    }
    h.crc = crc32(out + sizeof h, (size_t)(at - out) - sizeof h);
    memcpy(out, &h, sizeof h);
    return (size_t)(at - out);
}

bool aprs_store_decode(aprs_store_t *st, const uint8_t *in, size_t len, int64_t now_unix)
{
    memset(st, 0, sizeof *st);
    head_t h;
    if (len < sizeof h) {
        return false;
    }
    memcpy(&h, in, sizeof h);
    if (h.magic != FILE_MAGIC || h.version != FILE_VERSION || h.record != sizeof(aprs_saved_t) ||
        h.count > APRS_ENTRIES_MAX || len != sizeof h + h.count * sizeof(aprs_saved_t) ||
        h.crc != crc32(in + sizeof h, len - sizeof h)) {
        return false;
    }
    for (uint32_t i = 0; i < h.count; i++) {
        aprs_entry_t *e = &st->e[st->slots];
        aprs_saved_t *s = &e->s;
        memcpy(s, in + sizeof h + i * sizeof *s, sizeof *s);
        if (!s->name[0] || !ends(s->name, sizeof s->name) || !ends(s->by, sizeof s->by) ||
            !ends(s->via, sizeof s->via) || !ends(s->comment, sizeof s->comment) ||
            !ends(s->status, sizeof s->status) || s->mode > APRS_MODE_TETRA || s->tone > APRS_TONE_1750) {
            continue;
        }
        /* Heard with the clock not set, or with one that ran ahead: from today
         * its thirty days count, and its date is not told. */
        if (now_unix && (!s->heard || s->heard > now_unix + DAY_S)) {
            s->heard = now_unix;
            s->unsure = 1;
        }
        e->used = true;
        st->slots++;
    }
    if (st->slots < APRS_ENTRIES_MAX) {
        memset(&st->e[st->slots], 0, sizeof st->e[0]);
    }
    return true;
}
