#pragma once
#ifdef __cplusplus
extern "C" {
#endif
/* Register the Maps app (offline slippy map from microSD tiles). */
void app_maps_register(void);

/* Centre the map on a coordinate. app_remoteid uses it to hand an aircraft
 * over: the map already has the tiles, the pan and the zoom, so aircraft are
 * drawn there rather than in a second map of its own. */
void app_maps_focus(double lat, double lon, const char *uas_id);

/* The way back: the card over the map carries a button to the aircraft's full
 * Remote ID detail, and this is how app_remoteid lends it that.
 *
 * Registered rather than called directly because the edge already runs the
 * other way — app_remoteid includes this header to hand an aircraft over — and
 * a second edge back would be a dependency cycle between the two apps. */
void app_maps_set_detail_handler(void (*fn)(const char *key));
#ifdef __cplusplus
}
#endif
