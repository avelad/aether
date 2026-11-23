#include "rid_table.h"

#include <stdio.h>
#include <string.h>

static uint32_t since(uint32_t now, uint32_t then)
{
    return now - then;
}

void rid_table_reset(rid_table_t *t)
{
    if (t) {
        memset(t, 0, sizeof *t);
    }
}

void rid_key(const rid_aircraft_t *a, char *out, size_t cap)
{
    if (!out || cap == 0) {
        return;
    }
    if (!a) {
        out[0] = '\0';
        return;
    }
    if (a->uas_id[0]) {
        snprintf(out, cap, "%s", a->uas_id);
    /* Colon-separated, because this string is SHOWN, not only compared. The
     * list drew "DE:AD:BE:EF:00:99" and the map card drew "DEADBEEF0099" — the
     * same aircraft spelled two ways on two screens the user walks between,
     * which is the drift this function exists to stop. One spelling, and it is
     * the readable one. */
    } else {
        snprintf(out, cap, "%02X:%02X:%02X:%02X:%02X:%02X", a->addr[0], a->addr[1], a->addr[2], a->addr[3],
            a->addr[4], a->addr[5]);
    }
}

rid_aircraft_t *rid_table_find(rid_table_t *t, const char *uas_id)
{
    if (!t || !uas_id || !uas_id[0]) {
        return NULL;
    }
    for (size_t i = 0; i < t->n; i++) {
        if (strcmp(t->e[i].uas_id, uas_id) == 0) {
            return &t->e[i];
        }
    }
    return NULL;
}

static rid_aircraft_t *find_by_addr(rid_table_t *t, const uint8_t *addr)
{
    if (!addr) {
        return NULL;
    }
    for (size_t i = 0; i < t->n; i++) {
        if (t->e[i].has_addr && memcmp(t->e[i].addr, addr, 6) == 0) {
            return &t->e[i];
        }
    }
    return NULL;
}

bool rid_has_position(const rid_aircraft_t *a)
{
    return a && a->odid.LocationValid;
}

static void track_push(rid_aircraft_t *a, double lat, double lon, float alt, uint32_t now)
{
    /* Skip a point identical to the last one: a hovering aircraft would
     * otherwise fill the whole ring with the same coordinate and throw away the
     * history that shows how it got there. */
    if (a->track_len) {
        uint16_t last = (uint16_t)((a->track_head + RID_TRACK_POINTS - 1) % RID_TRACK_POINTS);
        const rid_point_t *p = &a->track[last];
        if (p->lat == lat && p->lon == lon) {
            return;
        }
    }
    a->track[a->track_head] = (rid_point_t){lat, lon, alt, now};
    a->track_head = (uint16_t)((a->track_head + 1) % RID_TRACK_POINTS);
    if (a->track_len < RID_TRACK_POINTS) {
        a->track_len++;
    }
}

size_t rid_track_read(const rid_aircraft_t *a, rid_point_t *out, size_t out_len)
{
    if (!a || !out || out_len == 0) {
        return 0;
    }
    size_t n = a->track_len < out_len ? a->track_len : out_len;
    size_t start = (size_t)(a->track_head + RID_TRACK_POINTS - n) % RID_TRACK_POINTS;
    for (size_t i = 0; i < n; i++) {
        out[i] = a->track[(start + i) % RID_TRACK_POINTS];
    }
    return n;
}

/* Fold `src` into `dst`, keeping whatever `dst` already knew. Used when a
 * rotating address produces a second row that turns out to be the same
 * aircraft. */
static void merge_into(rid_aircraft_t *dst, const rid_aircraft_t *src)
{
    dst->announced = dst->announced || src->announced;
    if (src->first_seen_ms < dst->first_seen_ms) {
        dst->first_seen_ms = src->first_seen_ms;
    }
    if (src->last_seen_ms > dst->last_seen_ms) {
        dst->last_seen_ms = src->last_seen_ms;
        dst->rssi = src->rssi;
        dst->tech = src->tech;
        dst->channel = src->channel;
        if (src->has_addr) {
            memcpy(dst->addr, src->addr, 6);
            dst->has_addr = true;
        }
    }
    dst->msg_count += src->msg_count;
    dst->tech_seen |= src->tech_seen;
    if (src->odid.LocationValid && !dst->odid.LocationValid) {
        dst->odid.LocationValid = 1;
        dst->odid.Location = src->odid.Location;
    }
    /* The older row's track points are the earlier part of the same flight. */
    rid_point_t pts[RID_TRACK_POINTS];
    size_t n = rid_track_read(src, pts, RID_TRACK_POINTS);
    for (size_t i = 0; i < n; i++) {
        track_push(dst, pts[i].lat, pts[i].lon, pts[i].alt, pts[i].t_ms);
    }
}

static void drop_row(rid_table_t *t, size_t idx)
{
    t->e[idx] = t->e[--t->n];
}

/* Copy across only the fields a message actually carried. decodeOpenDroneID
 * writes into one of the union-ish members of ODID_UAS_Data, so merging means
 * taking the one it touched — assigning the whole struct would wipe everything
 * heard earlier. */
static void absorb(rid_aircraft_t *a, ODID_messagetype_t type, const ODID_UAS_Data *in)
{
    switch (type) {
    case ODID_MESSAGETYPE_BASIC_ID:
        a->odid.BasicID[0] = in->BasicID[0];
        a->odid.BasicIDValid[0] = 1;
        break;
    case ODID_MESSAGETYPE_LOCATION:
        a->odid.Location = in->Location;
        a->odid.LocationValid = 1;
        break;
    case ODID_MESSAGETYPE_SELF_ID:
        a->odid.SelfID = in->SelfID;
        a->odid.SelfIDValid = 1;
        break;
    case ODID_MESSAGETYPE_SYSTEM:
        a->odid.System = in->System;
        a->odid.SystemValid = 1;
        break;
    case ODID_MESSAGETYPE_OPERATOR_ID:
        a->odid.OperatorID = in->OperatorID;
        a->odid.OperatorIDValid = 1;
        break;
    case ODID_MESSAGETYPE_AUTH:
        a->odid.Auth[0] = in->Auth[0];
        a->odid.AuthValid[0] = 1;
        break;
    default:
        break;
    }
}

/* ANNOUNCED WHEN IT HAS A NAME, NOT WHEN IT IS FIRST HEARD.
 *
 * This queued every new row at once. A row made from a message with no Basic ID
 * is keyed by address, and a transmitter with one address per carrier comes
 * back on Bluetooth with a Location first -- so each return made a second row,
 * announced by MAC, that its Basic ID then folded into the aircraft already
 * known. Measured on V1: one transmitter, a "new aircraft"
 * notification per carrier cycle. An unnamed row now waits for its name
 * (announced by UAS ID, or not at all if it turns out to be someone known) and
 * is announced by address only after RID_ANNOUNCE_GRACE_MS without one. */
static void announce_due(rid_table_t *t, rid_aircraft_t *a, uint32_t now_ms)
{
    if (a->announced) {
        return;
    }
    if (!a->uas_id[0] && since(now_ms, a->first_seen_ms) < RID_ANNOUNCE_GRACE_MS) {
        return;
    }
    a->announced = true;
    if (t->newq_n < RID_NEW_QUEUE) {
        rid_key(a, t->newq[t->newq_n++], sizeof t->newq[0]);
    }
}

/* Every message in a pack, each into its own slot. */
static void absorb_pack(rid_aircraft_t *a, const ODID_UAS_Data *in)
{
    const struct {
        ODID_messagetype_t type;
        bool valid;
    } all[] = {
        {ODID_MESSAGETYPE_BASIC_ID, in->BasicIDValid[0]},
        {ODID_MESSAGETYPE_LOCATION, in->LocationValid},
        {ODID_MESSAGETYPE_SELF_ID, in->SelfIDValid},
        {ODID_MESSAGETYPE_SYSTEM, in->SystemValid},
        {ODID_MESSAGETYPE_OPERATOR_ID, in->OperatorIDValid},
        {ODID_MESSAGETYPE_AUTH, in->AuthValid[0]},
    };
    for (size_t i = 0; i < sizeof all / sizeof *all; i++) {
        if (all[i].valid) {
            absorb(a, all[i].type, in);
        }
    }
}
/* The row for this sighting: by identity, else by address, folding the two
 * when they differ; a new row when neither exists. NULL when the table is full. */
static rid_aircraft_t *row_for(rid_table_t *t, const char *uas, const uint8_t *addr, uint32_t now_ms)
{
    rid_aircraft_t *a = uas ? rid_table_find(t, uas) : NULL;
    rid_aircraft_t *by_addr = find_by_addr(t, addr);
    if (a && by_addr && a != by_addr) {
        /* The same aircraft under two rows: one found by identity, one by an
         * address it used earlier. Fold the address row in and drop it. This is
         * the rotating-address case the UAS ID key exists for. */
        merge_into(a, by_addr);
        t->merged++;
        drop_row(t, (size_t)(by_addr - t->e));
    } else if (!a) {
        a = by_addr;
    }
    if (a) {
        return a;
    }
    if (t->n >= RID_MAX) {
        t->dropped++;
        return NULL;
    }
    a = &t->e[t->n++];
    memset(a, 0, sizeof *a);
    a->first_seen_ms = now_ms;
    t->arrivals++;
    return a;
}
rid_aircraft_t *rid_table_ingest(rid_table_t *t, const uint8_t *addr, odid_tech_t tech, int8_t rssi,
    uint8_t channel, const uint8_t *payload, size_t len, uint32_t now_ms)
{
    if (!t || !payload || len == 0) {
        return NULL;
    }

    ODID_UAS_Data in;
    memset(&in, 0, sizeof in);

    /* A pack carries several messages; decodeMessagePack fills them all in one
     * go, so it is handled apart from the single-message path. */
    bool pack = odid_is_pack(payload, len);
    ODID_messagetype_t type = ODID_MESSAGETYPE_INVALID;
    if (pack) {
        if (decodeMessagePack(&in, (const ODID_MessagePack_encoded *)payload) != 0) {
            return NULL;
        }
    } else {
        type = decodeOpenDroneID(&in, payload);
        if (type == ODID_MESSAGETYPE_INVALID) {
            return NULL;
        }
    }

    /* The identity, if this payload happened to carry it. */
    const char *uas = NULL;
    if (pack) {
        if (in.BasicIDValid[0] && in.BasicID[0].UASID[0]) {
            uas = in.BasicID[0].UASID;
        }
    } else if (type == ODID_MESSAGETYPE_BASIC_ID && in.BasicID[0].UASID[0]) {
        uas = in.BasicID[0].UASID;
    }

    rid_aircraft_t *a = row_for(t, uas, addr, now_ms);
    if (!a) {
        return NULL;
    }

    /* Promote an address-keyed row the moment its identity arrives. */
    if (uas && !a->uas_id[0]) {
        snprintf(a->uas_id, sizeof a->uas_id, "%s", uas);
    }

    if (addr) {
        memcpy(a->addr, addr, 6);
        a->has_addr = true;
    }
    a->tech = (uint8_t)tech;
    if (tech < ODID_TECH_COUNT) {
        a->tech_seen |= (uint8_t)(1u << tech);
    }
    a->rssi = rssi;
    a->channel = channel;
    a->last_seen_ms = now_ms;
    a->msg_count++;

    announce_due(t, a, now_ms);

    if (pack) {
        absorb_pack(a, &in);
    } else {
        absorb(a, type, &in);
    }

    if (a->odid.LocationValid) {
        track_push(
            a, a->odid.Location.Latitude, a->odid.Location.Longitude, a->odid.Location.AltitudeGeo, now_ms);
    }

    return a;
}

size_t rid_table_expire(rid_table_t *t, uint32_t now_ms, uint32_t ttl_ms)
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
    /* The grace runs out here as well as on a message: an unnamed transmitter
     * that goes quiet must still be announced. */
    for (size_t i = 0; i < t->n; i++) {
        announce_due(t, &t->e[i], now_ms);
    }
    return removed;
}

bool rid_table_take_new(rid_table_t *t, char *out, size_t cap)
{
    if (!t || t->newq_n == 0 || !out || cap == 0) {
        return false;
    }
    snprintf(out, cap, "%s", t->newq[0]);
    for (uint8_t i = 1; i < t->newq_n; i++) {
        memcpy(t->newq[i - 1], t->newq[i], sizeof t->newq[0]);
    }
    t->newq_n--;
    return true;
}
