/*
 * svc_net in the simulator: the host's own connectivity, reported as Ethernet.
 *
 * The board has exactly one wired backend, so "is there internet" and "is the
 * PHY up" are the same question up there. Down here the Mac may be on Wi-Fi, on
 * a cable or on a phone's hotspot, and none of that is a distinction this OS
 * models. Presenting whatever the host has as the Ethernet link is the only
 * mapping that keeps the screens meaning what they say.
 *
 * This used to answer "no network" flatly, which exercised the offline paths
 * and nothing else -- so the online tile fetcher could not be run at all, and
 * the network settings screen only ever showed one of its four states.
 *
 * What it does NOT do is pretend. If the host is offline, so is this: turn the
 * Mac's Wi-Fi off and Maps goes back to the card, which is the behaviour worth
 * being able to try.
 */
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>

#include "svc_net.h"

static net_status_t s_st;
static time_t       s_checked;

/* The default gateway, from the routing table.
 *
 * Asked of `route` rather than parsed out of a PF_ROUTE sysctl: this is a
 * simulator, it runs at most once a second, and forty lines of sockaddr
 * arithmetic to learn one string is forty lines that can be wrong. */
static void read_gateway(char *out, size_t max)
{
    out[0] = '\0';
    FILE *p = popen("route -n get default 2>/dev/null", "r");
    if (!p) return;
    char line[256];
    while (fgets(line, sizeof line, p)) {
        const char *g = strstr(line, "gateway:");
        if (!g) continue;
        g += 8;
        while (*g == ' ' || *g == '\t') g++;
        snprintf(out, max, "%s", g);
        char *nl = strchr(out, '\n');
        if (nl) *nl = '\0';
        break;
    }
    pclose(p);
}

/* Anything up, running, not loopback, with a real IPv4 address. The first one
 * that qualifies is the one in use. */
static void refresh(void)
{
    time_t now = time(NULL);
    /* Cached: svc_tiles asks this per tile decision, and shelling out for every
     * one of those would be absurd. A second is faster than anybody can switch
     * Wi-Fi off and look. */
    if (now == s_checked) return;
    s_checked = now;

    memset(&s_st, 0, sizeof s_st);

    struct ifaddrs *list = NULL;
    if (getifaddrs(&list) != 0) return;

    for (struct ifaddrs *ia = list; ia; ia = ia->ifa_next) {
        if (!ia->ifa_addr || ia->ifa_addr->sa_family != AF_INET) continue;
        if (!(ia->ifa_flags & IFF_UP) || !(ia->ifa_flags & IFF_RUNNING)) continue;
        if (ia->ifa_flags & IFF_LOOPBACK) continue;

        const struct sockaddr_in *sin = (const struct sockaddr_in *)(void *)ia->ifa_addr;
        uint32_t a = ntohl(sin->sin_addr.s_addr);
        /* 169.254/16 is a link-local address, which means DHCP did not answer.
         * A machine holding one of those is not on a network. */
        if ((a >> 16) == 0xA9FE) continue;

        inet_ntop(AF_INET, &sin->sin_addr, s_st.ip, sizeof s_st.ip);
        if (ia->ifa_netmask) {
            const struct sockaddr_in *nm =
                (const struct sockaddr_in *)(void *)ia->ifa_netmask;
            inet_ntop(AF_INET, &nm->sin_addr, s_st.netmask, sizeof s_st.netmask);
        }
        s_st.connected = true;
        break;
    }
    freeifaddrs(list);

    if (s_st.connected) read_gateway(s_st.gw, sizeof s_st.gw);
    /* An address with no route to anywhere is a subnet, not the internet. */
    if (!s_st.gw[0]) s_st.connected = false;
}

bool svc_net_start(void)
{
    refresh();
    printf("I sim: net -> host is %s (%s), reported as Ethernet\n",
           s_st.connected ? "online" : "offline",
           s_st.connected ? s_st.ip : "no default route");
    return s_st.connected;
}

/* The "PHY" is always installed here: the host has a network stack whether or
 * not it is plugged into anything. Saying otherwise would hide the settings
 * screen's connected and disconnected states behind a third one the board
 * cannot reach while it is switched on. */
bool svc_net_available(void) { return true; }

void svc_net_get(net_status_t *out)
{
    if (!out) return;
    refresh();
    *out = s_st;

    /* Wired wins. Only if there is no cable does the radio's address show. */
    if (!out->connected) svc_net_wifi_status(out);
}

/* ==========================================================================
 * A Wi-Fi radio, up here, made of a clock.
 *
 * svc_net.h has said since the seam was cut that "the simulator fills it to
 * drive the screens". It never did, so the whole join flow -- the phases, the
 * failures, the auto-connect switch -- could only be looked at on the board,
 * which is the one place a layout mistake costs a flash cycle to see.
 *
 * IT DOES NOT PRETEND TO HAVE JOINED ANYTHING. The address it reports is the
 * host's own, the same one the wired half reports, because that is the only
 * address up here that is true. What it simulates is the SEQUENCE: switching,
 * associating, waiting for DHCP, and the four ways it ends.
 *
 * The failures are reachable on purpose, and by a rule somebody can remember
 * rather than at random -- a screenshot of an error state has to be
 * reproducible or it is not a check.
 * ========================================================================== */

#include <stdbool.h>
#include <stdlib.h>

static bool      s_wj_active;
static int       s_wj_ticks;
static net_err_t s_wj_fail;
static char      s_wj_ssid[NET_SSID_MAX];

/* Roughly a second per phase at the join screen's 250 ms tick, which is slow
 * enough to photograph and fast enough not to be irritating. */
#define PHASE_TICKS 4

static bool sim_wifi_available(void) { return true; }

static bool sim_wifi_begin(const char *ssid, const char *password)
{
    snprintf(s_wj_ssid, sizeof s_wj_ssid, "%s", ssid ? ssid : "");
    s_wj_ticks  = 0;
    s_wj_active = true;

    /* THE RULES, so a failure can be asked for rather than waited for:
     *
     *   a password under 8 characters   -> rejected, as WPA2 would
     *   an SSID containing "far"        -> out of range
     *   an SSID containing "portal"     -> associates, no address
     *
     * Anything else joins. */
    const size_t plen = password ? strlen(password) : 0;
    if (strstr(s_wj_ssid, "far"))         s_wj_fail = NET_ERR_NOT_FOUND;
    else if (strstr(s_wj_ssid, "portal")) s_wj_fail = NET_ERR_NO_ADDRESS;
    else if (plen > 0 && plen < 8)        s_wj_fail = NET_ERR_BAD_PASSWORD;
    else                                  s_wj_fail = NET_ERR_NONE;
    return true;
}

static void sim_wifi_disconnect(void)
{
    s_wj_active = false;
    s_wj_ticks  = 0;
}

static void sim_wifi_poll(net_join_t *join, net_status_t *status)
{
    memset(status, 0, sizeof *status);
    if (!s_wj_active) return;

    s_wj_ticks++;

    /* Each failure happens at the phase it really would: a wrong key is found
     * out during association, a missing network before it, a captive portal
     * only after DHCP has had its chance. A screen that shows the wrong phase
     * before an error is a screen that teaches the wrong lesson. */
    if (s_wj_ticks < PHASE_TICKS) { join->state = NET_JOIN_SWITCHING; return; }

    if (s_wj_fail == NET_ERR_NOT_FOUND && s_wj_ticks >= PHASE_TICKS + 2) {
        join->state = NET_JOIN_FAILED; join->err = s_wj_fail; s_wj_active = false; return;
    }
    if (s_wj_ticks < PHASE_TICKS * 2) { join->state = NET_JOIN_ASSOCIATING; return; }

    if (s_wj_fail == NET_ERR_BAD_PASSWORD) {
        join->state = NET_JOIN_FAILED; join->err = s_wj_fail; s_wj_active = false; return;
    }
    if (s_wj_ticks < PHASE_TICKS * 3) { join->state = NET_JOIN_GETTING_IP; return; }

    if (s_wj_fail != NET_ERR_NONE) {
        join->state = NET_JOIN_FAILED; join->err = s_wj_fail; s_wj_active = false; return;
    }

    refresh();
    *status = s_st;
    status->backend = NET_BACKEND_WIFI;
    snprintf(status->ssid, sizeof status->ssid, "%s", s_wj_ssid);
    /* The host may genuinely be offline, and then this reports a join that got
     * an association and no address -- which is the truth, and is exactly what
     * that failure looks like on the board. */
    if (!status->connected) {
        join->state = NET_JOIN_FAILED;
        join->err   = NET_ERR_NO_ADDRESS;
        s_wj_active = false;
        return;
    }
    join->state = NET_JOIN_DONE;
}

static const net_wifi_ops_t SIM_WIFI_OPS = {
    .begin      = sim_wifi_begin,
    .poll       = sim_wifi_poll,
    .disconnect = sim_wifi_disconnect,
    .available  = sim_wifi_available,
};

void net_hosted_install(void) { svc_net_set_wifi_ops(&SIM_WIFI_OPS); }
