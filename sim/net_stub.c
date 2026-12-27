/*
 * svc_net in the simulator: the host's own connectivity, reported as Ethernet.
 *
 * The board has exactly one wired backend, so "is there internet" and "is the
 * PHY up" are the same question up there. Down here the Mac may be on Wi-Fi, on
 * a cable or on a phone's hotspot, and none of that is a distinction this OS
 * models. Presenting whatever the host has as the Ethernet link is the only
 * mapping that keeps the screens meaning what they say.
 *
 * Answering "no network" flatly would exercise the offline paths and nothing
 * else -- no online tile fetcher, and one of the network screen's four states.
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
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>

#include "svc_net.h"
#include "svc_net_usb.h"
#include "board.h"

static net_status_t s_st;
static time_t s_checked;

/* The default gateway, from the routing table.
 *
 * Asked of `route` rather than parsed out of a PF_ROUTE sysctl: this is a
 * simulator, it runs at most once a second, and forty lines of sockaddr
 * arithmetic to learn one string is forty lines that can be wrong. */
static void read_gateway(char *out, size_t max, char iface[IF_NAMESIZE])
{
    out[0] = '\0';
    iface[0] = '\0';
    FILE *p = popen("route -n get default 2>/dev/null", "r");
    if (!p) {
        return;
    }
    char line[256];
    while (fgets(line, sizeof line, p)) {
        const char *g = strstr(line, "gateway:");
        if (g) {
            g += 8;
            while (*g == ' ' || *g == '\t') {
                ++g;
            }
            snprintf(out, max, "%s", g);
            out[strcspn(out, "\r\n")] = 0;
        }
        g = strstr(line, "interface:");
        if (g) {
            g += 10;
            while (*g == ' ' || *g == '\t') {
                ++g;
            }
            snprintf(iface, IF_NAMESIZE, "%s", g);
            iface[strcspn(iface, "\r\n")] = 0;
        }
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
    if (now == s_checked) {
        return;
    }
    s_checked = now;

    memset(&s_st, 0, sizeof s_st);

    /* AETHER_SIM_OFFLINE=1: the board with no network, whatever the host is
     * on -- the state the field mostly sees, and the one a Mac never shows. */
    const char *offline = getenv("AETHER_SIM_OFFLINE");
    if (offline && offline[0] && strcmp(offline, "0")) {
        return;
    }

    if (getenv("AETHER_LAN_FIXTURE")) {
        s_st.connected = true;
        s_st.backend = NET_BACKEND_ETH;
        strcpy(s_st.ip, "192.0.2.10");
        strcpy(s_st.netmask, "255.255.255.0");
        strcpy(s_st.gw, "192.0.2.1");
        strcpy(s_st.dns, "192.0.2.1");
        return;
    }
    char route_iface[IF_NAMESIZE];
    read_gateway(s_st.gw, sizeof s_st.gw, route_iface);
    struct ifaddrs *list = NULL;
    if (getifaddrs(&list) != 0) {
        return;
    }

    for (struct ifaddrs *ia = list; ia; ia = ia->ifa_next) {
        if (!ia->ifa_addr || ia->ifa_addr->sa_family != AF_INET) {
            continue;
        }
        if (!(ia->ifa_flags & IFF_UP) || !(ia->ifa_flags & IFF_RUNNING)) {
            continue;
        }
        if (ia->ifa_flags & IFF_LOOPBACK) {
            continue;
        }
        if (route_iface[0] && strcmp(ia->ifa_name, route_iface)) {
            continue;
        }

        const struct sockaddr_in *sin = (const struct sockaddr_in *)(void *)ia->ifa_addr;
        uint32_t a = ntohl(sin->sin_addr.s_addr);
        /* 169.254/16 is a link-local address, which means DHCP did not answer.
         * A machine holding one of those is not on a network. */
        if ((a >> 16) == 0xA9FE) {
            continue;
        }

        inet_ntop(AF_INET, &sin->sin_addr, s_st.ip, sizeof s_st.ip);
        if (ia->ifa_netmask) {
            const struct sockaddr_in *nm = (const struct sockaddr_in *)(void *)ia->ifa_netmask;
            inet_ntop(AF_INET, &nm->sin_addr, s_st.netmask, sizeof s_st.netmask);
        }
        s_st.connected = true;
        break;
    }
    freeifaddrs(list);

    /* An address with no route to anywhere is a subnet, not the internet. */
    if (!s_st.gw[0]) {
        s_st.connected = false;
    }
}

bool svc_net_start(void)
{
    refresh();
    printf("I sim: net -> host is %s (%s), reported as Ethernet\n", s_st.connected ? "online" : "offline",
        s_st.connected ? s_st.ip : "no default route");
    return s_st.connected;
}

/* The "PHY" is always installed here: the host has a network stack whether or
 * not it is plugged into anything. Saying otherwise would hide the settings
 * screen's connected and disconnected states behind a third one the board
 * cannot reach while it is switched on. */
bool svc_net_available(void)
{
    return true;
}

void svc_net_get(net_status_t *out)
{
    if (!out) {
        return;
    }
    memset(out, 0, sizeof *out);

    /* Wired wins, and it has to SAY it is the wired one: the row on the
     * settings list names the transport in use, and a status with no backend
     * set reads as Wi-Fi to everything downstream. */
    if (svc_net_eth_status(out) && out->connected) {
        return;
    }
    memset(out, 0, sizeof *out);
    svc_net_wifi_status(out);
}

/* THE WI-FI HALF IS wifi_stub.c'S, and it was there first. This file grew a
 * second copy of it -- ops, phases, scripted failures and all -- which the
 * installer below then handed over only for sim_wifi_install() to replace a few
 * lines later in main_sim.c. Two stubs, one seam, and the one that lost was the
 * one being edited. Grep before writing a stand-in.
 *
 * net_hosted_install() is the name the DEVICE uses for filling the seam, so it
 * is the name main_sim calls; up here it points at the stub that already
 * exists. */
void sim_wifi_install(void);
void net_hosted_install(void)
{
    sim_wifi_install();
}

/* Nothing to survey up here: the network list comes from the Mac's own radio
 * through the scan bridge, and it never stops the way the board's does. */
static int s_surveys;
void net_hosted_scan(void)
{
    s_surveys++;
}
int sim_net_surveys(void)
{
    return s_surveys;
}

/* ==========================================================================
 * The wired half's own answers.
 *
 * Up here "Ethernet" is whatever the Mac is plugged into, and the toggle is a
 * flag: there is no PHY to stop. What it gives the screens is the SHAPE -- a
 * transport that can be switched off, that reports a negotiated speed while it
 * is up, and that goes blank when it is not.
 *
 * A hundred megabits full duplex because that is what the board's IP101 does;
 * inventing a gigabit here would make the layout look right for a number the
 * device can never show.
 * ========================================================================== */

static bool s_eth_on = true;
static bool s_type_a_on;

bool svc_net_eth_enabled(void)
{
    return s_eth_on;
}

void svc_net_eth_enable(bool on)
{
    s_eth_on = on;
    if (!on) {
        memset(&s_st, 0, sizeof s_st);
    }
}

bool svc_net_eth_status(net_status_t *out)
{
    if (out == NULL) {
        return false;
    }
    memset(out, 0, sizeof *out);
    if (!s_eth_on) {
        return false;
    }

    const char *fixture = getenv("AETHER_USB_STATE");
    if (board_info()->target == BOARD_TARGET_T_DISPLAY_P4_V2 && fixture) {
        out->backend = NET_BACKEND_ETH;
        if (!strcmp(fixture, "connected")) {
            out->connected = true;
            strcpy(out->ip, "192.0.2.10");
            strcpy(out->netmask, "255.255.255.0");
            strcpy(out->gw, "192.0.2.1");
            strcpy(out->dns, "192.0.2.1");
        }
        return true;
    }

    refresh();
    *out = s_st;
    out->backend = NET_BACKEND_ETH;
    if (out->connected) {
        out->speed_mbps = 100;
        out->full_duplex = true;
        /* The host's resolver is not something this stub can ask for portably,
         * and the gateway is what a home router answers DNS on nine times in
         * ten. Marked here so nobody reads it as measured. */
        snprintf(out->dns, sizeof out->dns, "%s", out->gw);
    }
    if (board_info()->target == BOARD_TARGET_T_DISPLAY_P4_V2) {
        out->speed_mbps = 0;
    }
    return true;
}

bool svc_net_usb_power_enabled(void)
{
    return s_type_a_on;
}
void svc_net_usb_power_enable(bool on)
{
    s_type_a_on = on;
}
bool svc_net_usb_stop(void)
{
    return true;
}
void svc_net_usb_status(net_usb_status_t *out)
{
    memset(out, 0, sizeof *out);
    out->power_known = true;
    out->type_a_requested = out->type_a_powered = s_type_a_on;
    const char *state = getenv("AETHER_USB_STATE");
    if (!s_eth_on) {
        out->phase = NET_USB_OFF;
    } else if (state && !strcmp(state, "starting")) {
        out->phase = NET_USB_STARTING;
    } else if (state && !strcmp(state, "missing")) {
        out->phase = NET_USB_NO_DEVICE;
    } else if (state && !strcmp(state, "dhcp")) {
        out->phase = NET_USB_DHCP;
    } else if (state && !strcmp(state, "error")) {
        out->phase = NET_USB_ERROR;
    } else {
        net_status_t net;
        svc_net_eth_status(&net);
        out->phase = net.connected ? NET_USB_CONNECTED : NET_USB_NO_LINK;
    }
}
