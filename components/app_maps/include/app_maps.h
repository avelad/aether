#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "mesh_waypoints.h"

#ifdef __cplusplus
extern "C" {
#endif
/* Register the Maps app (offline slippy map from microSD tiles). */
void app_maps_register(void);

/* Centre the map on a coordinate. app_traffic uses it to hand an aircraft
 * over: the map already has the tiles, the pan and the zoom, so aircraft are
 * drawn there rather than in a second map of its own. */
void app_maps_focus(double lat, double lon, const char *uas_id);
/* Centre and select a Meshtastic node, showing its marker and map card. */
void app_maps_focus_mesh_node(uint32_t node, double lat, double lon);

/* Centre and select a waypoint, showing its pin and map card. */
void app_maps_focus_waypoint(uint32_t id, double lat, double lon);

/* The waypoint seam, both ways. `open` is the card's Detail button (the waypoint
 * id, and app_meshtastic opens its detail); `create` follows confirmation of
 * the map's location picker, and app_meshtastic opens its editor there.
 * Registered rather than called for the reason above. */
void app_maps_set_waypoint_handler(void (*open)(uint32_t id), void (*create)(double lat, double lon));

/* Adjust an unsent draft's location. Opens Maps and returns to the caller's
 * callback on confirmation or Cancel/Back; leaving with Home discards the
 * picker. The callback must restore its draft without sending it. */
bool app_maps_pick_location(double lat, double lon, void (*done)(bool accepted, double lat, double lon));
/* Preview a draft while moving its centre or one of its two box corners. */
bool app_maps_pick_area(const mesh_wp_t *draft, int corner, double lat, double lon,
    void (*done)(bool accepted, double lat, double lon));
/* A successful waypoint creation completes the map's introductory help. */
void app_maps_waypoint_created(void);

/* The way back: the card over the map carries a button to the aircraft's full
 * Remote ID detail, and this is how app_traffic lends it that.
 *
 * Registered rather than called directly because the edge already runs the
 * other way — app_traffic includes this header to hand an aircraft over — and
 * a second edge back would be a dependency cycle between the two apps. */
void app_maps_set_detail_handler(void (*fn)(const char *key));

/* Same seam for the mesh layer: tapping a node puts it on that card, and the
 * button hands the node NUMBER to app_meshtastic, which opens its detail. The
 * number and not a name, because a name is a label somebody chose and two nodes
 * can share one — the number is the identity the whole mesh keys on. */
void app_maps_set_mesh_handler(void (*fn)(uint32_t num));
/* ADS-B aircraft (svc_adsb): centre and select one, and the card's button back
 * to its detail in app_traffic -- the same seam as Remote ID's, keyed on the ICAO
 * address. */
void app_maps_focus_adsb(uint32_t icao, double lat, double lon);
void app_maps_set_adsb_handler(void (*fn)(uint32_t icao));
/* The LR2021's 868 MHz aircraft (svc_air): the same seam, keyed on the
 * protocol and its address. */
void app_maps_focus_air(uint8_t proto, uint32_t addr, double lat, double lon);
void app_maps_set_air_handler(void (*fn)(uint8_t proto, uint32_t addr));
/* One-shot return from a detail opened by the map. Restores camera and selection. */
bool app_maps_return(void);
bool app_maps_has_return(void);
#ifdef AETHER_SIM
#include <stddef.h>
/* Simulator tests only: the pins the last frame drew, at the head of each, and
 * which waypoint the card is about. */
size_t app_maps_sim_wp_hits(int32_t *x, int32_t *y, uint32_t *id, size_t cap);
uint32_t app_maps_sim_focus_wp(void);
/* The same for the points of apps from the card; valid while Maps is open. */
size_t app_maps_sim_app_hits(int32_t *x, int32_t *y, const char **id, size_t cap);
/* Camera state for tests; the zoom level has no on-screen label. */
int app_maps_sim_zoom(void);
bool app_maps_sim_area_preview(void);
double app_maps_sim_world(void);
/* True while a stalled compositor has the map drawn with tile widgets. */
bool app_maps_sim_raster_off(void);
/* Tiles of level z in the cache, decoded or being read. */
int app_maps_sim_cached(int z);
#endif
#ifdef __cplusplus
}
#endif
