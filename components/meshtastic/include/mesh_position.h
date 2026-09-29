/*
 * Position precision: how coarse a location we put on the air.
 *
 * Not a distance setting — a number of BITS kept in the latitude and longitude,
 * which is what Meshtastic actually transmits. Transcribed from
 * truncateCoordinate() in src/mesh/PositionPrecision.cpp at v2.7.26.54e0d8d:
 *
 *     truncated = coord & (UINT32_MAX << (32 - precision));
 *     truncated += (1UL << (31 - precision));
 *
 * The second line matters and is easy to leave out. Masking alone snaps every
 * position to the LOW corner of its bucket, which is a systematic bias: a
 * listener who knows the precision knows you are north-east of the reported
 * point, never south-west of it. Adding half a bucket reports the middle, so
 * the error is symmetric and says nothing extra.
 *
 * A WARNING FROM UPSTREAM, worth keeping. The firmware's
 * getPositionPrecisionForChannel() carries the comment "No module settings:
 * fail closed. A PRIMARY channel used to default to 32 here, leaking an exact
 * position on a sharing-disabled channel." Anything here that cannot determine
 * a precision must return 0 — no position — never 32.
 *
 * WHERE WE DIVERGE, deliberately: Meshtastic stores precision PER CHANNEL, in
 * the channel's module settings. Ours is one device-wide choice, because it is
 * a statement about the person carrying the device rather than about a channel,
 * and v1 has one primary channel anyway. If per-channel precision is ever
 * wanted, this is the seam it moves behind.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Apply the firmware's rule. `precision` is bits: 0 means no position should be
 * sent at all (the caller must not transmit, not send a truncated one), and 32
 * means the coordinate is passed through untouched.
 *
 * Coordinates are Meshtastic's fixed-point degrees — 1e-7 of a degree per unit,
 * signed. */
int32_t mesh_position_truncate(int32_t coord, uint8_t precision);

/* The side of the square a position could be anywhere within, in CENTIMETRES.
 * This is what a screen should show — converted — because "13 bits" tells
 * nobody anything and "about 6 km" tells them exactly what they are agreeing to.
 *
 * Computed from the bucket size rather than from a remembered table: one unit
 * of latitude is 1e-7 degrees, and a degree of latitude is ~111 320 m, so a
 * bucket of 2^(32-precision) units is that many times 1.1132 cm. Longitude
 * buckets shrink towards the poles; this is the latitude figure, which is the
 * generous one and therefore the honest one to show.
 *
 * CENTIMETRES, AND IN 64 BITS, for two reasons found by testing rather than
 * foreseen. Above about 26 bits the square is under a metre, so a metre-valued
 * function floored to 0 — which already meant both "nothing is sent" and
 * "exact", so one value carried three different meanings and the ladder stopped
 * being monotonic. And at the coarse end, 2^31 units in centimetres overflows
 * 32 bits.
 *
 * Returns 0 only where there is genuinely no square: precision 0 (nothing is
 * sent) and 32 (exact). */
uint64_t mesh_position_bucket_cm(uint8_t precision);

/* --- when to send one at all -------------------------------------------- */

/* "Smart position": send when you have MOVED, not when a timer says so.
 *
 * A handheld spends hours stationary. A fixed timer spends airtime saying
 * nothing new; a distance trigger spends it exactly when the information has
 * changed. A real T-Deck ships with 100 m and a 300 s floor, against a 7200 s
 * plain timer — those numbers are the observed defaults, not invented ones.
 *
 * The floor matters as much as the distance: without it, walking briskly past
 * the threshold would transmit continuously, which on a 10 % duty cycle is a
 * way to spend the whole budget on your own position. */
typedef struct {
    bool     smart;            /* trigger on movement as well as on the clock */
    uint32_t min_distance_m;   /* how far before movement counts */
    uint32_t min_interval_s;   /* never more often than this, however fast you move */
    uint32_t max_interval_s;   /* send anyway after this, however still you are */
} mesh_pos_when_t;

/* Should a position go out now?
 *
 * `ever_sent` false means nothing of ours is on the mesh yet, which is the one
 * case that always sends — a node with no position is invisible on everyone's
 * map, and waiting two hours to appear is worse than one packet.
 *
 * Coordinates are Meshtastic's 1e-7 degrees. Times are seconds from any fixed
 * epoch; only the differences are used. */
bool mesh_position_should_send(const mesh_pos_when_t *cfg, bool ever_sent,
                               int32_t last_lat, int32_t last_lon, uint32_t last_sent_s,
                               int32_t lat, int32_t lon, uint32_t now_s);

/* Distance between two points in metres, for the node list as well as for the
 * decision above. Equirectangular rather than haversine: over the tens of
 * kilometres a LoRa link spans the error is well under a metre, and the
 * cosine of the latitude — which is what stops longitude being overstated —
 * is the part that actually matters. At 40 degrees, omitting it would
 * overstate east-west movement by 23 %. */
uint32_t mesh_position_distance_m(int32_t lat1, int32_t lon1,
                                  int32_t lat2, int32_t lon2);

/* Initial compass bearing from point 1 to point 2, whole degrees 0-359 (0 =
 * north, 90 = east). Forward azimuth on a sphere rather than the equirectangular
 * shortcut used for distance: a bearing is an angle, and a point one degree
 * north and one degree east of 40 N is at about 37 degrees, not the 45 that
 * atan2 of the raw differences gives (longitude degrees are shorter). Identical points give 0 -- callers show no bearing when the distance is
 * below what the fix can resolve. */
uint16_t mesh_position_bearing_deg(int32_t lat1, int32_t lon1,
                                   int32_t lat2, int32_t lon2);

/* "N", "NE", "E" ... for a bearing; eight points, never NULL. */
const char *mesh_position_compass8(uint16_t bearing_deg);

#ifdef __cplusplus
}
#endif
