/*
 * adsb_table — the aircraft heard on 1090 MHz right now, keyed by ICAO address.
 *
 * Pure C, like rid_table: the caller passes the clock and the receiver's own
 * position in, and nothing here touches a radio.
 *
 * AN AIRCRAFT IS CREATED ONLY BY A SELF-CHECKING FRAME (DF11, DF17, DF18).
 * Address/parity replies (DF0/4/5/16/20/21) only add to a row that exists:
 * their parity is the address, so any 56 bits of noise "come from" some
 * aircraft, and letting them create rows would fill the list with ghosts.
 *
 * POSITIONS. A CPR frame on its own fixes a position only near a reference.
 * The first fix of an aircraft therefore needs an even and an odd frame
 * within ten seconds (the global decode), or the receiver's own position
 * (local decode, valid to 180 NM). After that each frame is decoded against
 * the aircraft's own last position. Every new position must be reachable from
 * the last one at airliner speed, or it is dropped as a bad decode: a single
 * wrong bit in the latitude moves an aircraft a hundred kilometres, and the
 * CRC does not catch an error it was not asked about.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "adsb.h"

#ifdef __cplusplus
extern "C" {
#endif

#define ADSB_MAX          48
#define ADSB_TRACK_POINTS 64

typedef struct {
    double   lat, lon;
    int32_t  alt_ft;
    uint32_t t_ms;
} adsb_point_t;

typedef struct {
    uint32_t icao;
    char     callsign[9];
    uint8_t  category;

    bool     has_alt;
    int32_t  alt_ft;
    bool     has_gnss_alt;
    int32_t  gnss_alt_ft;

    bool     has_speed;
    bool     speed_is_air;
    float    speed_kt;
    bool     has_track;
    float    track_deg;
    bool     has_vrate;
    int32_t  vrate_fpm;

    bool     has_pos;
    double   lat, lon;
    uint32_t pos_ms;

    char     squawk[5];         /* "" until heard */
    uint8_t  emergency;
    bool     has_sel_alt;
    int32_t  sel_alt_ft;
    bool     on_ground;

    int16_t  rssi_x2;           /* last frame, half-dB steps; 0 unknown */
    uint32_t first_ms, last_ms;
    uint32_t msgs;

    /* CPR frames waiting for their other half: [0] even, [1] odd. */
    bool     cpr_valid[2];
    bool     cpr_surface[2];
    uint32_t cpr_lat[2], cpr_lon[2], cpr_ms[2];

    adsb_point_t track[ADSB_TRACK_POINTS];
    uint16_t track_head, track_len;
} adsb_aircraft_t;

typedef struct {
    adsb_aircraft_t e[ADSB_MAX];
    size_t   n;
    uint32_t dropped;           /* refused: the table was full */
    uint32_t frames;            /* every frame ingested */
    uint32_t bad_positions;     /* decodes refused as unreachable */
} adsb_table_t;

void adsb_table_reset(adsb_table_t *t);

/* Fold one accepted frame in. `has_ref` says whether the receiver's own
 * position is known. Returns the aircraft, or NULL when the frame made no row
 * (an address/parity reply for an unknown address, a full table). */
adsb_aircraft_t *adsb_table_ingest(adsb_table_t *t, const adsb_msg_t *m, int16_t rssi_x2,
                                   uint32_t now_ms, bool has_ref, double ref_lat, double ref_lon);

adsb_aircraft_t *adsb_table_find(adsb_table_t *t, uint32_t icao);
/* The same, read-only; a NULL table finds nothing. */
const adsb_aircraft_t *adsb_table_find_c(const adsb_table_t *t, uint32_t icao);

/* Drop aircraft not heard from within `ttl_ms`. Returns how many went. */
size_t adsb_table_expire(adsb_table_t *t, uint32_t now_ms, uint32_t ttl_ms);

/* Oldest first. */
size_t adsb_track_read(const adsb_aircraft_t *a, adsb_point_t *out, size_t cap);

#ifdef __cplusplus
}
#endif
