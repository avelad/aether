/* os_location.h, over svc_gnss: one hold for the running app, which
 * os_appload.c drops when it closes. */
#include <string.h>

#include "board.h"
#include "svc_gnss.h"

#include "appload_private.h"
#include "os_location.h"

/* No sentence for this long and the position is not where the board is now;
 * the receiver sends one a second. */
#define FIX_AGE_MS 10000
/* A receiver of this class is off by about 5 m for each unit of HDOP. */
#define METRES_PER_HDOP 5.0f

static bool s_held;

bool os_location_start(void)
{
    if (s_held) {
        return true;
    }
    if (!appload_running_uses("gps") || !board_gps_available()) {
        return false;
    }
    svc_gnss_acquire();
    s_held = true;
    return true;
}

void os_location_stop(void)
{
    if (s_held) {
        s_held = false;
        svc_gnss_release();
    }
}

bool os_location_get(os_location_t *out)
{
    if (!out || out->size < sizeof out->size) {
        return false;
    }
    os_location_t now = {.size = out->size};
    gnss_state_t st = {0};
    if (s_held && !svc_gnss_enabled()) {
        now.state = OS_LOCATION_OFF;
    } else if (s_held) {
        svc_gnss_state(&st);
        const bool fix = st.valid && st.fix != GNSS_FIX_NONE && svc_gnss_recent_fix(FIX_AGE_MS);
        now.state = fix ? OS_LOCATION_FIX : OS_LOCATION_SEARCHING;
    }
    if (now.state == OS_LOCATION_FIX) {
        now.lat = st.lat;
        now.lon = st.lon;
        now.accuracy_m = st.hdop > 0.0f ? st.hdop * METRES_PER_HDOP : 0.0f;
        now.has_altitude = st.fix == GNSS_FIX_3D;
        now.altitude_m = now.has_altitude ? st.altitude_m : 0.0f;
    }
    memcpy(out, &now, out->size < sizeof now ? out->size : sizeof now);
    return now.state == OS_LOCATION_FIX;
}
