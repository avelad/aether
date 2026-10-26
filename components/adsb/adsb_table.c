/* The aircraft table: adsb_table.h has the contract. */
#include "adsb_table.h"

#include <math.h>
#include <string.h>

/* An even/odd pair further apart than this may straddle a latitude zone the
 * aircraft has crossed: DO-260B's limit for the global decode. */
#define CPR_PAIR_MS      10000u
/* A new position must be reachable from the last at this speed, plus a margin
 * for the CPR resolution and the time stamps. Faster than any airliner. */
#define MAX_SPEED_MPS    400.0
#define POS_SLACK_M      2000.0
/* The local decode is unambiguous within half a zone: 180 NM airborne. */
#define LOCAL_RANGE_M    333000.0
#define SURFACE_RANGE_M  83000.0
/* A track point at most this often, so the ring covers minutes, not seconds. */
#define TRACK_EVERY_MS   4000u

void adsb_table_reset(adsb_table_t *t) { memset(t, 0, sizeof *t); }

adsb_aircraft_t *adsb_table_find(adsb_table_t *t, uint32_t icao)
{
    for (size_t i = 0; i < t->n; i++)
        if (t->e[i].icao == icao) return &t->e[i];
    return NULL;
}

const adsb_aircraft_t *adsb_table_find_c(const adsb_table_t *t, uint32_t icao)
{
    if (!t) return NULL;
    return adsb_table_find((adsb_table_t *)t, icao);
}

static void track_push(adsb_aircraft_t *a, uint32_t now_ms)
{
    if (a->track_len) {
        const adsb_point_t *last =
            &a->track[(a->track_head + ADSB_TRACK_POINTS - 1) % ADSB_TRACK_POINTS];
        if (now_ms - last->t_ms < TRACK_EVERY_MS) return;
    }
    adsb_point_t *p = &a->track[a->track_head];
    p->lat = a->lat;
    p->lon = a->lon;
    p->alt_ft = a->has_alt ? a->alt_ft : 0;
    p->t_ms = now_ms;
    a->track_head = (uint16_t)((a->track_head + 1) % ADSB_TRACK_POINTS);
    if (a->track_len < ADSB_TRACK_POINTS) a->track_len++;
}

size_t adsb_track_read(const adsb_aircraft_t *a, adsb_point_t *out, size_t cap)
{
    const size_t n = a->track_len < cap ? a->track_len : cap;
    const size_t start = (a->track_head + ADSB_TRACK_POINTS - a->track_len) % ADSB_TRACK_POINTS;
    for (size_t i = 0; i < n; i++)
        out[i] = a->track[(start + (a->track_len - n) + i) % ADSB_TRACK_POINTS];
    return n;
}

/* Accept a decoded position if it is one this aircraft could be at. */
static bool position_plausible(adsb_table_t *t, const adsb_aircraft_t *a, double lat,
                               double lon, uint32_t now_ms)
{
    if (!isfinite(lat) || !isfinite(lon) || fabs(lat) > 90.0 || fabs(lon) > 180.0) return false;
    if (!a->has_pos) return true;
    const double dt = (now_ms - a->pos_ms) / 1000.0;
    const double reach = MAX_SPEED_MPS * dt + POS_SLACK_M;
    if (adsb_distance_m(a->lat, a->lon, lat, lon) <= reach) return true;
    t->bad_positions++;
    return false;
}

static void ingest_cpr(adsb_table_t *t, adsb_aircraft_t *a, const adsb_msg_t *m,
                       uint32_t now_ms, bool has_ref, double ref_lat, double ref_lon)
{
    const int k = m->cpr_odd ? 1 : 0;
    a->cpr_valid[k] = true;
    a->cpr_surface[k] = m->cpr_surface;
    a->cpr_lat[k] = m->cpr_lat;
    a->cpr_lon[k] = m->cpr_lon;
    a->cpr_ms[k] = now_ms;

    double lat = 0, lon = 0;
    bool got = false;
    /* Recently placed: its own last position is the best reference there is. */
    if (a->has_pos && now_ms - a->pos_ms < 60000u) {
        if (m->cpr_surface)
            adsb_cpr_surface_ref(m->cpr_odd, m->cpr_lat, m->cpr_lon, a->lat, a->lon, &lat, &lon);
        else
            adsb_cpr_airborne_ref(m->cpr_odd, m->cpr_lat, m->cpr_lon, a->lat, a->lon, &lat, &lon);
        got = true;
    } else if (!m->cpr_surface && a->cpr_valid[0] && a->cpr_valid[1] && !a->cpr_surface[0] &&
               !a->cpr_surface[1] && a->cpr_ms[k] - a->cpr_ms[1 - k] <= CPR_PAIR_MS) {
        got = adsb_cpr_airborne_pair(a->cpr_lat[0], a->cpr_lon[0], a->cpr_lat[1], a->cpr_lon[1],
                                     m->cpr_odd, &lat, &lon);
        /* A global decode is unambiguous, but far from here it is a decode
         * error more often than an aircraft: nothing is heard from 400 km. */
        if (got && has_ref && adsb_distance_m(ref_lat, ref_lon, lat, lon) > LOCAL_RANGE_M) got = false;
    } else if (has_ref) {
        if (m->cpr_surface)
            adsb_cpr_surface_ref(m->cpr_odd, m->cpr_lat, m->cpr_lon, ref_lat, ref_lon, &lat, &lon);
        else
            adsb_cpr_airborne_ref(m->cpr_odd, m->cpr_lat, m->cpr_lon, ref_lat, ref_lon, &lat, &lon);
        got = adsb_distance_m(ref_lat, ref_lon, lat, lon) <=
              (m->cpr_surface ? SURFACE_RANGE_M : LOCAL_RANGE_M);
    }
    if (!got || !position_plausible(t, a, lat, lon, now_ms)) return;
    a->has_pos = true;
    a->lat = lat;
    a->lon = lon;
    a->pos_ms = now_ms;
    track_push(a, now_ms);
}

adsb_aircraft_t *adsb_table_ingest(adsb_table_t *t, const adsb_msg_t *m, int16_t rssi_x2,
                                   uint32_t now_ms, bool has_ref, double ref_lat, double ref_lon)
{
    adsb_aircraft_t *a = adsb_table_find(t, m->icao);
    if (!a) {
        if (!m->self_checked) return NULL;
        if (t->n >= ADSB_MAX) { t->dropped++; return NULL; }
        a = &t->e[t->n++];
        memset(a, 0, sizeof *a);
        a->icao = m->icao;
        a->first_ms = now_ms;
    }
    t->frames++;
    a->last_ms = now_ms;
    a->msgs++;
    if (rssi_x2) a->rssi_x2 = rssi_x2;
    if (m->df == 17 || m->df == 11 || m->df == 4 || m->df == 5 || m->df == 20 || m->df == 21 ||
        m->df == 0 || m->df == 16)
        a->on_ground = m->on_ground;

    if (m->has_callsign) {
        memcpy(a->callsign, m->callsign, sizeof a->callsign);
        if (m->category) a->category = m->category;
    }
    if (m->has_alt) { a->has_alt = true; a->alt_ft = m->alt_ft; }
    if (m->has_gnss_alt) { a->has_gnss_alt = true; a->gnss_alt_ft = m->gnss_alt_ft; }
    if (m->has_velocity) {
        a->has_speed = true;
        a->speed_is_air = m->velocity_is_air;
        a->speed_kt = m->speed_kt;
    }
    if (m->has_track) { a->has_track = true; a->track_deg = m->track_deg; }
    if (m->has_vrate) { a->has_vrate = true; a->vrate_fpm = m->vrate_fpm; }
    if (m->has_squawk) memcpy(a->squawk, m->squawk, sizeof a->squawk);
    if (m->has_emergency) a->emergency = m->emergency;
    if (m->has_sel_alt) { a->has_sel_alt = true; a->sel_alt_ft = m->sel_alt_ft; }
    if (m->has_cpr) ingest_cpr(t, a, m, now_ms, has_ref, ref_lat, ref_lon);
    return a;
}

size_t adsb_table_expire(adsb_table_t *t, uint32_t now_ms, uint32_t ttl_ms)
{
    size_t gone = 0, w = 0;
    for (size_t r = 0; r < t->n; r++) {
        if (now_ms - t->e[r].last_ms > ttl_ms) { gone++; continue; }
        if (w != r) t->e[w] = t->e[r];
        w++;
    }
    t->n = w;
    return gone;
}
