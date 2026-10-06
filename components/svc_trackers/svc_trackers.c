#include "svc_trackers.h"

#include <math.h>
#include <string.h>

/* A tag rotates its address, so a suspect not heard for a while is gone rather
 * than merely quiet. Long enough to survive a missed beacon or a pocket, short
 * enough that walking out of a shop ends the association.
 *
 * Measured from when the TAG was last heard (scan_dev_t.last_seen_ms), not from
 * when this was last called. Using the poll time made the service silently
 * depend on its own cadence: called every ten minutes, every suspect aged out
 * between calls and nothing could ever accumulate. The tag going quiet is about
 * the tag. */
#define TRK_GAP_MS (3u * 60u * 1000u)

static trk_suspect_t s_s[TRK_MAX];
static size_t        s_n;
static uint8_t       s_pending[TRK_MAX][6];
static size_t        s_pending_n;

/* Which kinds are findable tags at all.
 *
 * Continuity is NOT one: AirPods and a Watch are Apple kit that follows you
 * because it is yours, and flagging them would bury the one alert that matters.
 * Fast Pair and Swift Pair are pairing beacons, not trackers. */
static bool is_tag(ble_kind_t k)
{
    return k == BLE_KIND_APPLE_FINDMY || k == BLE_KIND_TILE;
}

void svc_trackers_reset(void)
{
    s_n = 0;
    s_pending_n = 0;
}

size_t svc_trackers_count(void) { return s_n; }

static trk_suspect_t *find(const uint8_t addr[6])
{
    for (size_t i = 0; i < s_n; i++)
        if (memcmp(s_s[i].addr, addr, 6) == 0) return &s_s[i];
    return NULL;
}

bool svc_trackers_is_suspect(const uint8_t addr[6])
{
    const trk_suspect_t *s = find(addr);
    return s && s->alerted;
}

bool svc_trackers_take_alert(uint8_t out_addr[6])
{
    if (s_pending_n == 0 || !out_addr) return false;
    memcpy(out_addr, s_pending[0], 6);
    for (size_t i = 1; i < s_pending_n; i++)
        memcpy(s_pending[i - 1], s_pending[i], 6);
    s_pending_n--;
    return true;
}

/* Metres between two coordinates, equirectangular. Good to well under a percent
 * at these distances, and a tenth the cost of haversine on a chip with no FPU
 * to spare — the threshold is 300 m, not 300 mm. */
static double metres_between(double lat1, double lon1, double lat2, double lon2)
{
    const double R = 6371000.0, D = M_PI / 180.0;
    double x = (lon2 - lon1) * D * cos((lat1 + lat2) * 0.5 * D);
    double y = (lat2 - lat1) * D;
    return sqrt(x * x + y * y) * R;
}

static void drop(size_t i)
{
    if (i + 1 < s_n) memmove(&s_s[i], &s_s[i + 1], (s_n - i - 1) * sizeof s_s[0]);
    s_n--;
}

void svc_trackers_update(const scan_dev_table_t *t, bool have_fix,
                         double lat, double lon, uint32_t now_ms)
{
    if (!t) return;

    for (size_t i = 0; i < t->n; i++) {
        const scan_dev_t *d = &t->e[i];
        if (!is_tag((ble_kind_t)d->kind)) continue;

        trk_suspect_t *s = find(d->addr);
        if (!s) {
            if (s_n >= TRK_MAX) continue;
            s = &s_s[s_n++];
            memset(s, 0, sizeof *s);
            memcpy(s->addr, d->addr, 6);
            s->first_ms = now_ms;
        }
        s->last_ms = d->last_seen_ms ? d->last_seen_ms : now_ms;

        if (!have_fix) continue;
        if (!s->have_origin) {
            /* The clock starts HERE, with the distance, not when the tag was
             * first heard. Both halves of the test must cover one stretch: a
             * tag that sat beside the board for half an hour without a fix
             * had its ten minutes already, so the first fix and the next one
             * 300 m away -- a first fix settling, the board never moving --
             * alerted within seconds (2026-10-06, three of the user's own
             * AirTags, the board left still outdoors). */
            s->first_ms = now_ms;
            s->first_lat = lat;
            s->first_lon = lon;
            s->have_origin = true;
            continue;
        }
        /* Straight-line from where it first appeared, not a sum of steps: GNSS
         * jitter added up over ten minutes reaches hundreds of metres while
         * standing still, and would alert on a tag sitting on the next table. */
        s->moved_m = metres_between(s->first_lat, s->first_lon, lat, lon);

        if (!s->alerted &&
            now_ms - s->first_ms >= TRK_MIN_MS &&
            s->moved_m >= TRK_MIN_METRES) {
            s->alerted = true;
            if (s_pending_n < TRK_MAX) memcpy(s_pending[s_pending_n++], s->addr, 6);
        }
    }

    /* Forget suspects that have stopped appearing — AFTER refreshing from the
     * table, not before. Judging them first meant judging on last round's
     * timestamps, so anything polled at a coarser interval than the gap was
     * dropped on the very next call and could never accumulate. Unsigned
     * difference, so the 49.7-day tick rollover does not expire the whole list
     * at once. */
    for (size_t i = s_n; i-- > 0; )
        if (now_ms - s_s[i].last_ms > TRK_GAP_MS) drop(i);
}
