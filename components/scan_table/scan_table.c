#include "scan_table.h"

#include <stdio.h>

#include <string.h>

#define DEFAULT_ALPHA 0.25f

/* Unsigned difference, correct across the uint32 millisecond rollover for any
 * gap shorter than 24.8 days. Every age comparison goes through this — writing
 * `now > last + ttl` inline is how a scanner expires its whole table once every
 * 49.7 days and nobody ever reproduces it. */
static uint32_t since(uint32_t now, uint32_t then)
{
    return now - then;
}

static bool addr_eq(const uint8_t *a, const uint8_t *b)
{
    return memcmp(a, b, 6) == 0;
}

/* ------------------------------------------------------------------ reset */

void scan_dev_reset(scan_dev_table_t *t)
{
    if (t) {
        memset(t, 0, sizeof *t);
    }
}
void scan_net_reset(scan_net_table_t *t)
{
    if (t) {
        memset(t, 0, sizeof *t);
    }
}

/* ------------------------------------------------------------------ find */

scan_dev_t *scan_dev_find(scan_dev_table_t *t, const uint8_t addr[6])
{
    if (!t || !addr) {
        return NULL;
    }
    for (size_t i = 0; i < t->n; i++) {
        if (addr_eq(t->e[i].addr, addr)) {
            return &t->e[i];
        }
    }
    return NULL;
}

scan_net_t *scan_net_find(scan_net_table_t *t, const uint8_t bssid[6])
{
    if (!t || !bssid) {
        return NULL;
    }
    for (size_t i = 0; i < t->n; i++) {
        if (addr_eq(t->e[i].bssid, bssid)) {
            return &t->e[i];
        }
    }
    return NULL;
}

/* --------------------------------------------------------------- eviction */

/* The oldest-seen row, which is the one to sacrifice when the table is full.
 * Evicting the WEAKEST would be the obvious choice and the wrong one: a faint
 * device is here now, while a strong entry last heard four minutes ago has
 * already left. */
static size_t oldest_dev(const scan_dev_table_t *t, uint32_t now)
{
    size_t worst = 0;
    uint32_t worst_age = 0;
    for (size_t i = 0; i < t->n; i++) {
        uint32_t age = since(now, t->e[i].last_seen_ms);
        if (age > worst_age) {
            worst_age = age;
            worst = i;
        }
    }
    return worst;
}

static size_t oldest_net(const scan_net_table_t *t, uint32_t now)
{
    size_t worst = 0;
    uint32_t worst_age = 0;
    for (size_t i = 0; i < t->n; i++) {
        uint32_t age = since(now, t->e[i].last_seen_ms);
        if (age > worst_age) {
            worst_age = age;
            worst = i;
        }
    }
    return worst;
}

/* ---------------------------------------------------------- BLE  observe */

/* Is this one of the Eddystone frame types? They share an address and rotate,
 * which is why the classification below treats them as one device. */
static bool is_eddystone(ble_kind_t k)
{
    return k == BLE_KIND_EDDYSTONE_UID || k == BLE_KIND_EDDYSTONE_URL || k == BLE_KIND_EDDYSTONE_TLM ||
           k == BLE_KIND_EDDYSTONE_EID;
}

/* The row for a new address: a free one, or the stalest. NULL when every
 * row is as fresh as this sighting. */
static scan_dev_t *dev_slot(scan_dev_table_t *t, const uint8_t addr[6], uint32_t now_ms)
{
    scan_dev_t *e;
    if (t->n < SCAN_DEV_MAX) {
        e = &t->e[t->n++];
    } else {
        size_t victim = oldest_dev(t, now_ms);
        /* Only evict something staler than this sighting. If every row is
         * as fresh as this one the table is genuinely saturated, and
         * dropping a live neighbour to make room would just churn. */
        if (since(now_ms, t->e[victim].last_seen_ms) == 0) {
            t->dropped++;
            return NULL;
        }
        e = &t->e[victim];
    }
    memset(e, 0, sizeof *e);
    memcpy(e->addr, addr, 6);
    e->first_seen_ms = now_ms;
    return e;
}
static void adv_identity(scan_dev_t *e, const ble_adv_t *adv)
{
    if (adv->raw_ad && adv->raw_ad_len) {
        e->raw_ad_len = adv->raw_ad_len < sizeof e->raw_ad ? adv->raw_ad_len : sizeof e->raw_ad;
        memcpy(e->raw_ad, adv->raw_ad, e->raw_ad_len);
    }
    /* A name only ever improves. A device that sent a shortened name in one
     * advertisement and the full one in the next must end up with the full
     * one — and must never lose a name it already gave us because a later
     * advertisement happened to carry only service data. */
    if (adv->has_name && (!e->has_name || adv->name_complete)) {
        memcpy(e->name, adv->name, sizeof e->name);
        e->has_name = true;
    }
    /* Likewise the classification: an identified device that sends one
     * anonymous frame should not flicker back to Unknown on screen.
     *
     * TLM is the exception, and it is not a corner case — it is how every
     * Eddystone beacon behaves. Telemetry frames are interleaved with the
     * identifying ones from the SAME address, so last-wins would relabel a
     * URL beacon "Eddystone TLM" every second or two and the row would
     * flicker between two names for one thing. A beacon that has told us
     * what it IS keeps that; TLM says how it is doing, not who it is. */
    if (adv->kind != BLE_KIND_UNKNOWN && !(adv->kind == BLE_KIND_EDDYSTONE_TLM && is_eddystone(e->kind))) {
        e->kind = adv->kind;
    }

    /* And the company, for the same reason and with the same rule: a
     * device that names its maker once has named it. Only the id is kept —
     * adv->mfg_data points into the caller's buffer and is gone the moment
     * this returns. */
    if (adv->has_mfg) {
        e->company = adv->company;
        e->has_company = true;
    }
}
static void adv_payload(scan_dev_t *e, const ble_adv_t *adv)
{
    /* The payload, kept per kind and never cleared by a later frame that
     * happens not to carry it — see the comment on scan_dev_t. */
    if (adv->kind == BLE_KIND_IBEACON) {
        memcpy(e->ibeacon_uuid, adv->ibeacon_uuid, sizeof e->ibeacon_uuid);
        e->ibeacon_major = adv->ibeacon_major;
        e->ibeacon_minor = adv->ibeacon_minor;
        e->has_ibeacon = true;
    }
    if (adv->kind == BLE_KIND_EDDYSTONE_URL && adv->eddy_url[0] != '\0') {
        memcpy(e->url, adv->eddy_url, sizeof e->url);
        e->has_url = true;
    }
    if (adv->kind == BLE_KIND_EDDYSTONE_TLM) {
        e->tlm_batt_mv = adv->eddy_batt_mv;
        e->tlm_has_temp = adv->has_eddy_temp;
        e->tlm_temp_c = adv->eddy_temp_c;
        e->tlm_uptime_s = adv->eddy_uptime_s;
        e->has_tlm = true;
    }
    if (adv->kind == BLE_KIND_APPLE_CONTINUITY || adv->kind == BLE_KIND_APPLE_FINDMY) {
        e->apple_type = adv->apple_type;
        e->has_apple_type = true;
    }

    if (adv->kind == BLE_KIND_IBEACON) {
        e->has_tx_ref = true;
        e->tx_ref = adv->ibeacon_tx_1m;
    } else if (ble_kind_has_tx_reference(adv->kind)) {
        /* Eddystone advertises power at 0 m; the log-distance model wants
         * it at 1 m. The spec's own correction is -41 dB. */
        e->has_tx_ref = true;
        e->tx_ref = (int8_t)(adv->eddy_tx_0m - 41);
    }
}
    /* Services, merged rather than replaced. A device alternates between
     * advertisements — one carrying the name, another the service list —
     * so last-wins would blank the list on every other frame. A COMPLETE
     * list is authoritative and replaces; an incomplete one only ever
     * adds. */
static void adv_services(scan_dev_t *e, const ble_adv_t *adv)
{
    if (adv->uuid16_count == 0) {
        return;
    }
    if (adv->uuid16_complete && !e->uuid16_complete) {
        e->uuid16_count = 0;      /* the real list supersedes guesses */
        e->uuid16_complete = true;
    }
    for (uint8_t i = 0; i < adv->uuid16_count; i++) {
        bool seen = false;
        for (uint8_t j = 0; j < e->uuid16_count; j++) {
            if (e->uuid16[j] == adv->uuid16[i]) {
                seen = true;
                break;
            }
        }
        if (!seen && e->uuid16_count < BLE_ADV_UUID16_MAX) {
            e->uuid16[e->uuid16_count++] = adv->uuid16[i];
        }
    }
}
scan_dev_t *scan_dev_observe(scan_dev_table_t *t, const uint8_t addr[6], scan_addr_type_t type, int8_t rssi,
    bool connectable, const ble_adv_t *adv, float alpha, uint32_t now_ms)
{
    if (!t || !addr) {
        return NULL;
    }
    if (!(alpha > 0.0f)) {
        alpha = DEFAULT_ALPHA;
    }

    scan_dev_t *e = scan_dev_find(t, addr);
    if (!e) {
        e = dev_slot(t, addr, now_ms);
        if (!e) {
            return NULL;
        }
    }

    e->addr_type = (uint8_t)type;
    e->connectable = connectable;
    e->rssi_last = rssi;
    e->last_seen_ms = now_ms;
    e->sightings++;
    scan_ema_push(&e->rssi, (float)rssi, alpha);

    if (adv) {
        adv_identity(e, adv);
        adv_payload(e, adv);
        adv_services(e, adv);
    }
    return e;
}

/* ------------------------------------------------------------------ filters */

bool scan_dev_passes(const scan_dev_t *d, const scan_filter_t *f)
{
    if (d == NULL) {
        return false;
    }
    if (f == NULL) {
        return true;
    }
    if (f->named && !d->has_name) {
        return false;
    }
    if (f->connectable && !d->connectable) {
        return false;
    }
    /* The SMOOTHED value, not the last sample. Filtering on the raw reading
     * makes rows at the boundary blink in and out as RSSI wanders a dB, which
     * is exactly what the EMA exists to stop. */
    if (f->near && d->rssi.value < (float)SCAN_NEAR_DBM) {
        return false;
    }
    if (f->identified && d->kind == BLE_KIND_UNKNOWN) {
        return false;
    }
    return true;
}

size_t scan_dev_count_passing(const scan_dev_table_t *t, const scan_filter_t *f)
{
    if (t == NULL) {
        return 0;
    }
    size_t n = 0;
    for (size_t i = 0; i < t->n; i++) {
        if (scan_dev_passes(&t->e[i], f)) {
            n++;
        }
    }
    return n;
}

bool scan_filter_any(const scan_filter_t *f)
{
    return f != NULL && (f->named || f->connectable || f->near || f->identified);
}

/* -------------------------------------------------------- Wi-Fi  observe */

scan_band_t scan_band_from_channel(uint8_t channel)
{
    /* 1-14 is 2.4 GHz — and would also be 6 GHz on a radio that heard it,
     * which is exactly why the band is carried and this is only the fallback.
     * 32-177 is 5 GHz and unambiguous. Anything else we will not name. */
    if (channel >= 1 && channel <= 14) {
        return SCAN_BAND_2G4;
    }
    if (channel >= 32 && channel <= 177) {
        return SCAN_BAND_5G;
    }
    return SCAN_BAND_UNKNOWN;
}

int scan_chan_freq_mhz(uint8_t channel, scan_band_t band)
{
    if (band == SCAN_BAND_UNKNOWN) {
        band = scan_band_from_channel(channel);
    }
    switch (band) {
    case SCAN_BAND_2G4:
        if (channel == 14) {
            return 2484;         /* the one that breaks the rule */
        }
        if (channel >= 1 && channel <= 13) {
            return 2407 + 5 * channel;
        }
        return 0;
    case SCAN_BAND_5G:
        if (channel >= 32 && channel <= 177) {
            return 5000 + 5 * channel;
        }
        return 0;
    case SCAN_BAND_6G:
        /* 5950 + 5n, and channel 2 is the odd one at 5935. Here for the day a
         * radio that hears it turns up; nothing produces these today. */
        if (channel == 2) {
            return 5935;
        }
        if (channel >= 1 && channel <= 233) {
            return 5950 + 5 * channel;
        }
        return 0;
    default:
        return 0;
    }
}

int scan_block_center_mhz(uint8_t channel, scan_band_t band, uint16_t width_mhz)
{
    int primary = scan_chan_freq_mhz(channel, band);
    if (!primary) {
        return 0;
    }
    if (band == SCAN_BAND_UNKNOWN) {
        band = scan_band_from_channel(channel);
    }
    if (band != SCAN_BAND_5G || width_mhz <= 40) {
        return primary;
    }

    /* The fixed, aligned blocks 802.11 defines. A network says which 20 MHz
     * channel is its primary; the block it belongs to is the one containing
     * that primary, and its centre is what has to be drawn. Table rather than
     * arithmetic because the 5 GHz allocation has a hole in it -- there is
     * nothing between 64 and 100 -- and arithmetic would invent a block there. */
    static const struct {
        uint8_t lo, hi, centre;
        uint16_t w;
    } BLOCK[] = {
        {36, 48, 42, 80},
        {52, 64, 58, 80},
        {100, 112, 106, 80},
        {116, 128, 122, 80},
        {132, 144, 138, 80},
        {149, 161, 155, 80},
        {36, 64, 50, 160},
        {100, 128, 114, 160},
    };
    for (unsigned i = 0; i < sizeof BLOCK / sizeof BLOCK[0]; i++) {
        if (BLOCK[i].w == width_mhz && channel >= BLOCK[i].lo && channel <= BLOCK[i].hi) {
            return 5000 + 5 * BLOCK[i].centre;
        }
    }

    /* A width we do not have a block for is drawn on its primary rather than
     * guessed at: wrong by less than half a block, and never somewhere no
     * emission is. */
    return primary;
}

bool scan_net_edges_mhz(
    uint8_t channel, scan_band_t band, uint8_t sec, uint16_t width_mhz, int *lo_mhz, int *hi_mhz)
{
    if (band == SCAN_BAND_UNKNOWN) {
        band = scan_band_from_channel(channel);
    }
    const int primary = scan_chan_freq_mhz(channel, band);
    if (!primary || !lo_mhz || !hi_mhz) {
        return false;
    }

    int lo = primary - 10;
    int hi = primary + 10;
    if (band == SCAN_BAND_2G4) {
        if (width_mhz >= 40 && sec == SCAN_SEC_ABOVE) {
            hi = primary + 30;
        } else if (width_mhz >= 40 && sec == SCAN_SEC_BELOW) {
            lo = primary - 30;
        }
    } else if (width_mhz > 20) {
        const int centre = scan_block_center_mhz(channel, band, width_mhz);
        /* 40 MHz on 5 GHz is a pair of 20s whose side `sec` gives, like 2.4;
         * the block table only knows 80 and 160. */
        if (width_mhz == 40 && sec == SCAN_SEC_ABOVE) {
            hi = primary + 30;
        } else if (width_mhz == 40 && sec == SCAN_SEC_BELOW) {
            lo = primary - 30;
        } else if (centre != primary) {
            lo = centre - width_mhz / 2;
            hi = centre + width_mhz / 2;
        }
    }
    *lo_mhz = lo;
    *hi_mhz = hi;
    return true;
}

const char *scan_band_label(scan_band_t b)
{
    switch (b) {
    case SCAN_BAND_2G4:
        return "2,4 GHz";
    case SCAN_BAND_5G:
        return "5 GHz";
    case SCAN_BAND_6G:
        return "6 GHz";
    default:
        return NULL;
    }
}

scan_net_t *scan_net_observe(scan_net_table_t *t, const uint8_t bssid[6], const char *ssid, uint8_t channel,
    scan_band_t band, uint16_t width_mhz, scan_sec_t sec, scan_auth_t auth, uint8_t phy, int8_t rssi,
    float alpha, uint32_t now_ms)
{
    if (!t || !bssid) {
        return NULL;
    }
    if (!(alpha > 0.0f)) {
        alpha = DEFAULT_ALPHA;
    }

    scan_net_t *e = scan_net_find(t, bssid);
    if (!e) {
        if (t->n < SCAN_NET_MAX) {
            e = &t->e[t->n++];
        } else {
            size_t victim = oldest_net(t, now_ms);
            if (since(now_ms, t->e[victim].last_seen_ms) == 0) {
                t->dropped++;
                return NULL;
            }
            e = &t->e[victim];
        }
        memset(e, 0, sizeof *e);
        memcpy(e->bssid, bssid, 6);
        e->first_seen_ms = now_ms;
    }

    if (ssid && ssid[0]) {
        size_t n = strlen(ssid);
        if (n > SCAN_SSID_MAX - 1) {
            n = SCAN_SSID_MAX - 1;
        }
        /* An SSID is 32 arbitrary octets, not a C string, and it reaches a
         * screen and a log. Control bytes have no business in either. */
        for (size_t i = 0; i < n; i++) {
            uint8_t c = (uint8_t)ssid[i];
            e->ssid[i] = (c < 0x20 || c == 0x7F) ? '.' : (char)c;
        }
        e->ssid[n] = '\0';
        e->hidden = false;
    } else if (!e->ssid[0]) {
        e->hidden = true;
    }

    e->channel = channel;
    /* A source that knows wins; one that does not gets the inference. */
    e->band = (uint8_t)(band != SCAN_BAND_UNKNOWN ? band : scan_band_from_channel(channel));
    /* A source that measured it wins; otherwise `sec` knows 20 or 40 and no
     * more, which is the honest ceiling of what HT40-above/below can say. */
    uint16_t width;
    if (width_mhz) {
        width = width_mhz;
    } else {
        width = (uint16_t)(sec == SCAN_SEC_NONE ? 20 : 40);
    }
    e->width_mhz = width;
    e->sec = (uint8_t)sec;
    e->auth = (uint8_t)auth;
    e->phy |= phy;              /* capabilities accumulate across beacons */
    e->rssi_last = rssi;
    e->last_seen_ms = now_ms;
    e->sightings++;
    scan_ema_push(&e->rssi, (float)rssi, alpha);

    e->hist[e->hist_head] = rssi;
    e->hist_head = (uint8_t)((e->hist_head + 1) % SCAN_HIST_LEN);
    if (e->hist_count < SCAN_HIST_LEN) {
        e->hist_count++;
    }

    return e;
}

size_t scan_net_history(const scan_net_t *e, int8_t *out, size_t out_len)
{
    if (!e || !out || out_len == 0) {
        return 0;
    }
    size_t n = e->hist_count < out_len ? e->hist_count : out_len;
    /* Walk back n slots from the write head, then forward: oldest first. */
    size_t start = (size_t)(e->hist_head + SCAN_HIST_LEN - n) % SCAN_HIST_LEN;
    for (size_t i = 0; i < n; i++) {
        out[i] = e->hist[(start + i) % SCAN_HIST_LEN];
    }
    return n;
}

/* ------------------------------------------------------------------ age */

size_t scan_dev_age(scan_dev_table_t *t, uint32_t now_ms, uint32_t ttl_ms)
{
    if (!t) {
        return 0;
    }
    size_t removed = 0;
    size_t w = 0;
    for (size_t r = 0; r < t->n; r++) {
        if (since(now_ms, t->e[r].last_seen_ms) > ttl_ms) {
            removed++;
            continue;
        }
        if (w != r) {
            t->e[w] = t->e[r];
        }
        w++;
    }
    t->n = w;
    return removed;
}

size_t scan_net_age(scan_net_table_t *t, uint32_t now_ms, uint32_t ttl_ms)
{
    if (!t) {
        return 0;
    }
    size_t removed = 0;
    size_t w = 0;
    for (size_t r = 0; r < t->n; r++) {
        if (since(now_ms, t->e[r].last_seen_ms) > ttl_ms) {
            removed++;
            continue;
        }
        if (w != r) {
            t->e[w] = t->e[r];
        }
        w++;
    }
    t->n = w;
    return removed;
}

/* ----------------------------------------------------------------- sort */

/* Case-insensitive, so "airpods" and "AirPods" land together rather than in two
 * distant clumps the way a plain strcmp would put them. */
static int ci_cmp(const char *a, const char *b)
{
    for (;; a++, b++) {
        int ca = (*a >= 'A' && *a <= 'Z') ? *a + 32 : (unsigned char)*a;
        int cb = (*b >= 'A' && *b <= 'Z') ? *b + 32 : (unsigned char)*b;
        if (ca != cb) {
            return ca - cb;
        }
        if (!ca) {
            return 0;
        }
    }
}

/* Negative when `a` should come first. Every path ends in a first-seen
 * tiebreak, which is what stops rows swapping on each refresh. */
static int dev_cmp(const scan_dev_t *a, const scan_dev_t *b, scan_sort_t how)
{
    switch (how) {
    case SCAN_SORT_NAME:
        /* Unnamed devices go after every named one. Sorting them by address
         * string would scatter them through the alphabet. */
        if (a->has_name != b->has_name) {
            return a->has_name ? -1 : 1;
        }
        if (a->has_name) {
            int c = ci_cmp(a->name, b->name);
            if (c) {
                return c;
            }
        }
        break;
    case SCAN_SORT_LAST_SEEN:
        if (a->last_seen_ms != b->last_seen_ms) {
            return a->last_seen_ms > b->last_seen_ms ? -1 : 1;
        }
        break;
    case SCAN_SORT_SIGNAL:
    default:
        if (a->rssi.value != b->rssi.value) {
            return a->rssi.value > b->rssi.value ? -1 : 1;
        }
        break;
    }
    if (a->first_seen_ms != b->first_seen_ms) {
        return a->first_seen_ms < b->first_seen_ms ? -1 : 1;
    }
    return memcmp(a->addr, b->addr, 6);
}

static int net_cmp(const scan_net_t *a, const scan_net_t *b, scan_sort_t how)
{
    switch (how) {
    case SCAN_SORT_NAME:
        if (a->hidden != b->hidden) {
            return a->hidden ? 1 : -1;
        }
        if (!a->hidden) {
            int c = ci_cmp(a->ssid, b->ssid);
            if (c) {
                return c;
            }
        }
        break;
    case SCAN_SORT_LAST_SEEN:
        if (a->last_seen_ms != b->last_seen_ms) {
            return a->last_seen_ms > b->last_seen_ms ? -1 : 1;
        }
        break;
    case SCAN_SORT_CHANNEL:
        if (a->channel != b->channel) {
            return a->channel < b->channel ? -1 : 1;
        }
        if (a->rssi.value != b->rssi.value) {
            return a->rssi.value > b->rssi.value ? -1 : 1;
        }
        break;
    case SCAN_SORT_SIGNAL:
    default:
        if (a->rssi.value != b->rssi.value) {
            return a->rssi.value > b->rssi.value ? -1 : 1;
        }
        break;
    }
    if (a->first_seen_ms != b->first_seen_ms) {
        return a->first_seen_ms < b->first_seen_ms ? -1 : 1;
    }
    return memcmp(a->bssid, b->bssid, 6);
}

/* Insertion sort, which is stable by construction. The tables are 64 and 32
 * entries and are already nearly sorted between refreshes, which is the case
 * insertion sort is fastest at — and qsort() is not stable, so it would
 * reintroduce exactly the jitter dev_cmp's tiebreak exists to prevent. */
void scan_dev_sort(scan_dev_table_t *t, scan_sort_t how)
{
    if (!t) {
        return;
    }
    for (size_t i = 1; i < t->n; i++) {
        scan_dev_t key = t->e[i];
        size_t j = i;
        while (j > 0 && dev_cmp(&t->e[j - 1], &key, how) > 0) {
            t->e[j] = t->e[j - 1];
            j--;
        }
        t->e[j] = key;
    }
}

void scan_net_sort(scan_net_table_t *t, scan_sort_t how)
{
    if (!t) {
        return;
    }
    for (size_t i = 1; i < t->n; i++) {
        scan_net_t key = t->e[i];
        size_t j = i;
        while (j > 0 && net_cmp(&t->e[j - 1], &key, how) > 0) {
            t->e[j] = t->e[j - 1];
            j--;
        }
        t->e[j] = key;
    }
}

/* ----------------------------------------------------------------- auth */

const char *scan_auth_name(scan_auth_t a)
{
    switch (a) {
    case SCAN_AUTH_OPEN:
        return "Open";
    case SCAN_AUTH_WEP:
        return "WEP";
    case SCAN_AUTH_WPA_PSK:
        return "WPA";
    case SCAN_AUTH_WPA2_PSK:
        return "WPA2";
    case SCAN_AUTH_WPA_WPA2_PSK:
        return "WPA/WPA2";
    case SCAN_AUTH_ENTERPRISE:
        return "WPA2 Enterprise";
    case SCAN_AUTH_WPA3_PSK:
        return "WPA3";
    case SCAN_AUTH_WPA2_WPA3_PSK:
        return "WPA2/WPA3";
    case SCAN_AUTH_WAPI_PSK:
        return "WAPI";
    case SCAN_AUTH_OWE:
        return "OWE";
    case SCAN_AUTH_WPA3_ENT_192:
        return "WPA3 Enterprise 192";
    case SCAN_AUTH_COUNT:
    default:
        return "Unknown";
    }
}

bool scan_auth_is_open(scan_auth_t a)
{
    /* OWE is deliberately NOT here. It needs no password, so it looks open, but
     * every client gets its own encrypted link — calling it open on screen
     * would be the same wrong advice as calling WEP secure. */
    return a == SCAN_AUTH_OPEN;
}

scan_cred_t scan_auth_credentials(scan_auth_t a)
{
    switch (a) {
    /* Nothing to type. OWE still encrypts — see scan_auth_is_open() — it just
     * does the key agreement without a shared secret. */
    case SCAN_AUTH_OPEN:
    case SCAN_AUTH_OWE:
        return SCAN_CRED_NONE;

    /* A username as well as a password, and a certificate question underneath
     * it. Its own shape, not a longer version of the one above. */
    case SCAN_AUTH_ENTERPRISE:
    case SCAN_AUTH_WPA3_ENT_192:
        return SCAN_CRED_ENTERPRISE;

    /* Everything else is one password, INCLUDING WPA3. The C5 and C6 both do
     * WPA3-Personal (SAE) with CONFIG_ESP_WIFI_ENABLE_WPA3_SAE on by default,
     * and both pick WPA3 automatically on a transition-mode network, so from
     * this screen's point of view a WPA3 network is a WPA2 network with a
     * better handshake. There is nothing extra to ask for. */
    default:
        return SCAN_CRED_PSK;
    }
}

void scan_phy_str(char *out, size_t cap, uint8_t phy, uint8_t sec)
{
    static const struct {
        uint8_t bit;
        const char *s;
    } M[] = {
        {SCAN_PHY_11B, "b"},
        {SCAN_PHY_11G, "g"},
        {SCAN_PHY_11N, "n"},
        {SCAN_PHY_11AX, "ax"},
    };
    size_t at = 0;
    if (cap == 0) {
        return;
    }
    out[0] = '\0';
    for (size_t i = 0; i < sizeof M / sizeof *M; i++) {
        if (!(phy & M[i].bit)) {
            continue;
        }
        int w = snprintf(out + at, cap - at, "%s%s", at ? "/" : "", M[i].s);
        if (w < 0 || (size_t)w >= cap - at) {
            return;
        }
        at += (size_t)w;
    }
    if (sec != SCAN_SEC_NONE) {
        snprintf(out + at, cap - at, "%s HT40", at ? " ·" : "");
    }
}
