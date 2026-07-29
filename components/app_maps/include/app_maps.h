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
#ifdef __cplusplus
}
#endif
