/*
 * os_location — where the board is, for an app from the card (API 1.5).
 *
 * For an app whose manifest names "gps", in `requires` (it cannot work
 * without the position: Home refuses to open it while the location is off)
 * or in `uses` (it opens either way and does more with it). The receiver
 * runs from os_location_start() to os_location_stop(), or until the app
 * closes, which stops it if the app did not.
 *
 * Ask when the screen is refreshed, once a second at most: the receiver
 * reports once a second. Indoors, or in the first half minute after
 * starting, expect OS_LOCATION_SEARCHING. All of it on the LVGL task.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    OS_LOCATION_STOPPED = 0, /* not started, or refused */
    OS_LOCATION_OFF,         /* the user has the location switched off */
    OS_LOCATION_SEARCHING,
    OS_LOCATION_FIX,         /* lat and lon are where the board is now */
} os_location_state_t;

typedef struct {
    uint32_t size; /* set to sizeof(os_location_t) before the call */
    os_location_state_t state;
    double lat, lon;  /* degrees, north and east positive */
    float accuracy_m; /* an estimate from the satellites' geometry (HDOP x 5 m); 0 = unknown */
    float altitude_m; /* above sea level; only with has_altitude */
    uint8_t has_altitude;
} os_location_t;

/* Holds the receiver on. False when the manifest does not name "gps" or the
 * board has no receiver. Calling it again changes nothing. */
bool os_location_start(void);
void os_location_stop(void);

/* Fills `out`; true with OS_LOCATION_FIX, when lat and lon are valid. */
bool os_location_get(os_location_t *out);

#ifdef __cplusplus
}
#endif
