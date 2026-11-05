/*
 * svc_trackers — has one of these followed you?
 *
 * An AirTag in a stranger's coat is a tracker you happen to be near. An AirTag
 * in your own bag is a tracker that has travelled with you. Nothing in a single
 * advertisement tells those apart, and neither does "I have seen it for a long
 * time": sit in a café for an hour and every tag in the room qualifies.
 *
 * SCANNERS §9.4 names the signal that does work — *the same tag has been
 * in range while I moved kilometres* — so this correlates sightings against the
 * device's OWN movement, from GNSS. That is the whole idea; the rest is
 * bookkeeping.
 *
 * LIMITATION, and it belongs on screen rather than in this comment alone:
 * modern trackers rotate their Bluetooth address. Apple's separated-mode
 * AirTags rotate slowly enough to be caught this way; something that rotates
 * every few minutes will not be, and a detector that implies otherwise is worse
 * than none.
 *
 * Passive throughout. It reads the scan everything else already needs and
 * transmits nothing.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "scan_table.h"

#define TRK_MAX 16

/* How long a tag must stay with you, and how far YOU must have gone in that
 * time. The distance is what makes it mean anything: ten minutes alone is a
 * waiting room, ten minutes across 300 m is a walk somebody came on. */
#define TRK_MIN_MS     (10u * 60u * 1000u)
#define TRK_MIN_METRES 300.0

/* A SETTLED FIX, or no position at all.
 *
 * A receiver's first fixes wander while its solution converges, and one
 * re-acquired after a tunnel can land hundreds of metres from the truth. Either
 * looks like the 300 m above to a board that never moved, so a position is used
 * — as an origin or as evidence of movement — only once the fix has been 3D,
 * with HDOP at or under TRK_FIX_HDOP_MAX and at least TRK_FIX_SATS_MIN
 * satellites in the solution, for TRK_FIX_SETTLE_MS without a break. One sample
 * that falls short restarts the wait. HDOP 2 is the top of the "excellent" band
 * of the usual DOP rating table; the satellite count and the settling time are
 * margins chosen, not measured on this receiver. */
#define TRK_FIX_HDOP_MAX  2.0f
#define TRK_FIX_SATS_MIN  6
#define TRK_FIX_SETTLE_MS (30u * 1000u)

typedef struct {
    bool   valid;        /* a position fix, and a fresh one */
    bool   three_d;      /* GSA says 3D */
    float  hdop;         /* 0 = not reported, which does not pass */
    int    sats_used;
    double lat, lon;
} trk_fix_t;

typedef struct {
    uint8_t  addr[6];
    uint32_t first_ms;               /* when it was first heard WITH a fix */
    uint32_t last_ms;
    double   first_lat, first_lon;   /* where WE were when it first appeared */
    double   moved_m;                /* how far we have gone since, cumulative */
    bool     have_origin;
    bool     alerted;
} trk_suspect_t;

void svc_trackers_reset(void);

/* Fold the current device table in.
 *
 * `fix` NULL, or a fix that has not settled (above), means no position: presence
 * still accumulates but distance cannot, so nothing will ever alert. That is
 * deliberate — without knowing whether you moved, "it was near me for a while"
 * is not evidence, and inventing an alert from it would train people to ignore
 * the real one. Call it with every sample, settled or not: the settling wait is
 * measured across calls. */
void svc_trackers_update(const scan_dev_table_t *t, const trk_fix_t *fix,
                         uint32_t now_ms);

/* Whether the last fix passed to svc_trackers_update() counted as settled. */
bool svc_trackers_fix_settled(void);

/* Take the next tag that has just crossed the threshold, or false. One alert
 * per tag per session: a thing that followed you does not become news again a
 * minute later. */
bool svc_trackers_take_alert(uint8_t out_addr[6]);

/* Flagged in the BLE list, so what you already have gains a marker rather than
 * a second screen growing beside it. */
bool svc_trackers_is_suspect(const uint8_t addr[6]);

size_t svc_trackers_count(void);
