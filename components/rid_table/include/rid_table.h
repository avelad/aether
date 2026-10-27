/*
 * rid_table — the aircraft detected right now, keyed by what identifies them.
 *
 * Pure C: no LVGL, no ESP-IDF, no radio, no clock of its own. Host-tested, and
 * its fixtures are advertisements captured off the air.
 *
 * WHY THE KEY IS THE UAS ID
 *
 * The Remote ID reference implementation this follows keys aircraft by the
 * transmitter's MAC. That cannot work here for two separate reasons, and the
 * second is the interesting one:
 *
 *   - macOS never discloses a BD_ADDR, so on the simulator there is no MAC to
 *     key on at all;
 *   - a transmitter may rotate its address MID-FLIGHT, and an address-keyed
 *     table answers that by inventing a second aircraft. The UAS ID is the
 *     identity the regulation is about, and it does not rotate.
 *
 * The wrinkle this creates is that the UAS ID arrives in the Basic ID message,
 * which is not necessarily the first one heard. So an aircraft starts life
 * keyed by its address and is PROMOTED when its Basic ID turns up — and if a
 * row already holds that UAS ID, the two are merged. That merge is what makes a
 * rotating address a non-event, and it is the part worth testing hardest.
 *
 * ODID ACCUMULATES. One advertisement carries one message; a full picture of an
 * aircraft is Basic ID plus Location plus Self ID plus System plus Operator ID,
 * arriving over seconds. Each row keeps a single ODID_UAS_Data that every
 * message merges into, so a field once heard is not lost when the next
 * advertisement is about something else.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "odid_container.h"
#include "opendroneid.h"

#ifdef __cplusplus
extern "C" {
#endif

/* More aircraft than any sky this device will see. Fixed, because a scanner
 * must not let the air decide how much memory it allocates. */
#define RID_MAX          24
#define RID_TRACK_POINTS 128

typedef struct {
    double   lat, lon;
    float    alt;
    uint32_t t_ms;
} rid_point_t;

typedef struct {
    char     uas_id[ODID_ID_SIZE + 1];  /* the key once known; "" until then */
    uint8_t  addr[6];                   /* last transmitter address seen */
    bool     has_addr;

    uint8_t  tech;                      /* odid_tech_t of the last message */
    uint8_t  tech_seen;                 /* bitmask: which carriers this arrived on */
    int8_t   rssi;
    uint8_t  channel;

    uint32_t first_seen_ms, last_seen_ms;
    uint32_t msg_count;
    bool     announced;                 /* queued in newq once; see RID_ANNOUNCE_GRACE_MS */

    /* Everything heard so far, merged. Read it for every field on screen. */
    ODID_UAS_Data odid;

    rid_point_t track[RID_TRACK_POINTS];
    uint16_t track_head, track_len;
} rid_aircraft_t;

/* Aircraft that appeared since somebody last asked.
 *
 * A queue rather than the reference implementation's callback: rid_table is
 * pure logic with no business calling into the UI, and a callback fired from
 * inside ingest would run while the table is half-updated. Small on purpose —
 * eight arrivals inside one poll is already a swarm, and dropping the ninth
 * notification is better than growing a buffer nobody drains. */
#define RID_NEW_QUEUE 8
/* How long a row known only by its address waits for a Basic ID before it is
 * announced by address. ASTM F3411 repeats the static messages every few
 * seconds, so a real name nearly always arrives well inside this. */
#define RID_ANNOUNCE_GRACE_MS 10000

typedef struct {
    rid_aircraft_t e[RID_MAX];
    size_t         n;
    uint32_t       dropped;             /* refused because the table was full */
    uint32_t       merged;              /* address-keyed rows folded into a UAS ID */

    char           newq[RID_NEW_QUEUE][ODID_ID_SIZE + 1];
    uint8_t        newq_n;
    uint32_t       arrivals;            /* total ever, for tests and diagnostics */
} rid_table_t;

void rid_table_reset(rid_table_t *t);

/* Fold in one captured ODID payload — a single message or a message pack.
 *
 * `addr` may be NULL when the source has no address to offer, which is exactly
 * the macOS case. Returns the aircraft, or NULL if the payload did not decode
 * or the table was full.
 */
rid_aircraft_t *rid_table_ingest(rid_table_t *t,
                                 const uint8_t *addr, odid_tech_t tech,
                                 int8_t rssi, uint8_t channel,
                                 const uint8_t *payload, size_t len,
                                 uint32_t now_ms);

/* Drop aircraft not heard from within `ttl_ms`. Returns how many went. Time is
 * unsigned milliseconds and may wrap; the comparison is a difference. */
size_t rid_table_expire(rid_table_t *t, uint32_t now_ms, uint32_t ttl_ms);

rid_aircraft_t *rid_table_find(rid_table_t *t, const char *uas_id);

/* Take the next aircraft that appeared, or false when none is waiting.
 *
 * Only a NEW ROW counts. An address-keyed row being promoted when its Basic ID
 * finally arrives is the same aircraft learning its name, not a second one —
 * that path increments `merged`, never this. */
bool rid_table_take_new(rid_table_t *t, char *out, size_t cap);

/* The string that identifies an aircraft ACROSS SCREENS: its UAS ID when it has
 * said one, its address until then.
 *
 * This exists because deriving it inline drifted three times — the list showed
 * an aircraft the detail called unknown, and the map card silently matched
 * nothing at all because it compared against the UAS ID alone. One function, so
 * the list, the detail and the card cannot disagree again. */
void rid_key(const rid_aircraft_t *a, char *out, size_t cap);

/* Read the track oldest-first. The ring's own order is an implementation
 * detail; a map wants time order and must not index `track` directly. */
size_t rid_track_read(const rid_aircraft_t *a, rid_point_t *out, size_t out_len);

/* True when the aircraft has a position worth putting on a map. Absent is
 * different from zero: 0,0 is a real place in the Atlantic.
 *
 * This reads odid.LocationValid rather than a flag of its own. A second copy of
 * the same fact is a second thing to get wrong: an earlier version kept a
 * `has_location` bool beside it, and when a bug wiped the Location the bool
 * stayed true and the test that should have caught it passed. */
bool rid_has_position(const rid_aircraft_t *a);

#ifdef __cplusplus
}
#endif
