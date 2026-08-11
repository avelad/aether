/*
 * The backend-neutral half of svc_net: the join state machine and the seam a
 * radio plugs into. No ESP-IDF, no LVGL, no host sockets.
 *
 * Its own file because the simulator replaces svc_net.c wholesale with
 * sim/net_stub.c — the wired half is genuinely different up there. Leaving this
 * logic in svc_net.c would have meant a second copy in the stub, and two copies
 * of a state machine is two state machines.
 */
#include "svc_net.h"

#include <stdio.h>
#include <string.h>

/* ==========================================================================
 * Wi-Fi, through whatever backend is plugged in.
 *
 * Nothing here talks to a radio. The co-processor link does not exist yet, so
 * this is bookkeeping plus a seam — the same shape mesh_phy uses, and for the
 * same reason: the screens above can be finished and driven before the hardware
 * arrives, and none of them change when it does.
 * ========================================================================== */

static const net_wifi_ops_t *s_wifi;
static net_join_t            s_join;
static net_status_t          s_wifi_status;

void svc_net_set_wifi_ops(const net_wifi_ops_t *ops) { s_wifi = ops; }

bool svc_net_wifi_available(void)
{
    return s_wifi != NULL && (s_wifi->available == NULL || s_wifi->available());
}

bool svc_net_wifi_join(const char *ssid, const char *password)
{
    if (!svc_net_wifi_available() || ssid == NULL || ssid[0] == '\0') return false;
    /* One at a time. Two joins would fight over one radio, and the second would
     * report the first one's phases. */
    if (s_join.state != NET_JOIN_IDLE && s_join.state != NET_JOIN_DONE &&
        s_join.state != NET_JOIN_FAILED)
        return false;

    memset(&s_join, 0, sizeof s_join);
    snprintf(s_join.ssid, sizeof s_join.ssid, "%s", ssid);
    s_join.state = NET_JOIN_SWITCHING;

    if (s_wifi->begin == NULL || !s_wifi->begin(ssid, password)) {
        s_join.state = NET_JOIN_FAILED;
        s_join.err   = NET_ERR_OTHER;
        return false;
    }
    /* The password is not kept anywhere. See the header: encrypted NVS is the
     * prerequisite and it is deliberately not built, so a password held here
     * would be one sitting in plain flash the moment anything persisted it. */
    return true;
}

void svc_net_wifi_join_state(net_join_t *out)
{
    if (out != NULL) *out = s_join;
}

void svc_net_wifi_disconnect(void)
{
    if (s_wifi != NULL && s_wifi->disconnect != NULL) s_wifi->disconnect();
    memset(&s_join, 0, sizeof s_join);
    memset(&s_wifi_status, 0, sizeof s_wifi_status);
}

void svc_net_poll(void)
{
    if (s_wifi == NULL || s_wifi->poll == NULL) return;
    s_wifi->poll(&s_join, &s_wifi_status);

}

/* What the Wi-Fi backend currently has, for the wired half to merge with.
 *
 * The merge lives in each svc_net_get() rather than here because ETHERNET WINS
 * when both are up: it is the one that costs nothing, and a device with a cable
 * in it should not report that its address came from the radio it had to stop
 * Remote ID for. Only the wired half knows whether it has a link. */
bool svc_net_wifi_status(net_status_t *out)
{
    if (out == NULL || !s_wifi_status.connected) return false;
    *out = s_wifi_status;
    out->backend = NET_BACKEND_WIFI;
    snprintf(out->ssid, sizeof out->ssid, "%s", s_join.ssid);
    return true;
}
