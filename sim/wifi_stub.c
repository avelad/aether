/*
 * A Wi-Fi backend for the simulator, so the join screens can be finished and
 * looked at before the co-processor exists.
 *
 * It does NOT touch the Mac's Wi-Fi. Joining a real network from here would be
 * a different thing from what the board does — the board switches a radio out
 * of sniffer mode and back — and a stub that half-does the real thing is worse
 * than one that is honestly scripted.
 *
 * WHAT IT IS FOR is the failures. WIFI §3.3 lists eight, each with
 * a different answer for the person holding the device, and seven of them
 * cannot be produced on demand with real hardware — you cannot ask a café to
 * put up a captive portal at the moment you want to check the wording. So the
 * outcome is chosen by AETHER_WIFI_RESULT, which makes every one of those
 * screens reachable in a single command and testable in the smoke run.
 *
 *   ok | bad_password | not_found | no_address | captive | coproc | none
 *
 * `none` installs no backend at all, which is what the BOARD looks like today:
 * the co-processor hears networks and has no station mode to join one with, so
 * the Join button is disabled and the screen has to say why. That state was
 * unreachable here -- the stub always installed itself -- so the one message
 * only the hardware could show was the one nobody could look at.
 *
 * There is no `wpa3` outcome: both chips do WPA3-Personal with SAE enabled by
 * default, so refusing one would be simulating a limitation we do not have.
 *
 * Unset behaves as `ok`. The phases are stepped over real time rather than
 * jumped, because §3.2's whole point is that the screen shows WHERE it got to,
 * and a state machine that arrives instantly never renders the middle.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>

#include "svc_net.h"
#include "net_creds.h"
#include <time.h>

static net_err_t s_scripted;
static uint32_t  s_t0_ms;
static bool      s_running;
static char      s_ssid[NET_SSID_MAX];

static uint32_t now_ms(void)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (uint32_t)(tv.tv_sec * 1000 + tv.tv_usec / 1000);
}

static net_err_t scripted(void)
{
    const char *r = getenv("AETHER_WIFI_RESULT");
    if (r == NULL || strcmp(r, "ok") == 0)   return NET_ERR_NONE;
    if (strcmp(r, "bad_password") == 0)      return NET_ERR_BAD_PASSWORD;
    if (strcmp(r, "not_found") == 0)         return NET_ERR_NOT_FOUND;
    if (strcmp(r, "no_address") == 0)        return NET_ERR_NO_ADDRESS;
    if (strcmp(r, "captive") == 0)           return NET_ERR_CAPTIVE;
    if (strcmp(r, "coproc") == 0)            return NET_ERR_COPROC;
    return NET_ERR_OTHER;
}

/* What the last join handed the backend, for settings_wifi_tests.inc. */
static char s_last_ident[NET_IDENT_MAX], s_last_user[NET_IDENT_MAX];
const char *sim_wifi_last_identity(void) { return s_last_ident; }
const char *sim_wifi_last_username(void) { return s_last_user; }

static bool sim_begin(const char *ssid, const char *password,
                      const char *identity, const char *username)
{
    /* The password is looked at only to prove it arrived, and then forgotten,
     * as the real backend does: net_creds is the one place that keeps it. An
     * Enterprise join says which names reached the backend -- never the
     * password -- so a script can tell the form passed them on. */
    (void)password;
    snprintf(s_last_ident, sizeof s_last_ident, "%s", identity);
    snprintf(s_last_user, sizeof s_last_user, "%s", username);
    if (username[0])
        printf("I sim: wifi -> join %s as Enterprise, identity \"%s\", username \"%s\"\n",
               ssid ? ssid : "", identity, username);
    snprintf(s_ssid, sizeof s_ssid, "%s", ssid ? ssid : "");
    s_scripted = scripted();
    s_t0_ms    = now_ms();
    s_running  = true;
    return true;
}

/* Where each failure stops. This is the table §3.2 exists for: a password
 * rejection happens while associating, a DHCP failure only after association
 * succeeded, and the difference is the whole diagnosis. */
static net_join_state_t fail_phase(net_err_t e)
{
    switch (e) {
    case NET_ERR_COPROC:                        return NET_JOIN_SWITCHING;
    case NET_ERR_NOT_FOUND:
    case NET_ERR_BAD_PASSWORD:                  return NET_JOIN_ASSOCIATING;
    case NET_ERR_NO_ADDRESS:
    case NET_ERR_CAPTIVE:                       return NET_JOIN_GETTING_IP;
    default:                                    return NET_JOIN_ASSOCIATING;
    }
}

static void sim_poll(net_join_t *out, net_status_t *status)
{
    if (out == NULL || status == NULL) return;
    if (!s_running) return;

    const uint32_t dt = now_ms() - s_t0_ms;

    /* Roughly what a real join feels like: a second or so per phase. Slow
     * enough that the middle states are actually on screen. */
    net_join_state_t phase = NET_JOIN_SWITCHING;
    if (dt > 2400)      phase = NET_JOIN_GETTING_IP;
    else if (dt > 1200) phase = NET_JOIN_ASSOCIATING;

    snprintf(out->ssid, sizeof out->ssid, "%s", s_ssid);

    if (s_scripted != NET_ERR_NONE) {
        const net_join_state_t stop = fail_phase(s_scripted);
        const bool reached = (phase >= stop);
        if (reached) {
            out->state = NET_JOIN_FAILED;
            out->err   = s_scripted;
            s_running  = false;
            /* NET_ERR_COPROC is the one that leaves the device with no radio at
             * all if nobody puts it back. The real backend has to return to
             * sniffer mode here; the stub records that it would. */
            if (s_scripted == NET_ERR_COPROC)
                printf("I sim: wifi -> co-processor failed; would restore sniffer mode\n");
            return;
        }
        out->state = phase;
        return;
    }

    if (dt > 3400) {
        out->state = NET_JOIN_DONE;
        out->err   = NET_ERR_NONE;
        s_running  = false;
        status->connected = true;
        status->backend   = NET_BACKEND_WIFI;
        snprintf(status->ip,      sizeof status->ip,      "192.168.1.74");
        snprintf(status->gw,      sizeof status->gw,      "192.168.1.1");
        snprintf(status->netmask, sizeof status->netmask, "255.255.255.0");
        snprintf(status->ssid,    sizeof status->ssid,    "%s", s_ssid);
        snprintf(status->dns,     sizeof status->dns,     "192.168.1.1");
        /* Enough to draw the connected card honestly. HT20 because that is what
         * a 2,4 GHz link to a domestic router actually negotiates, and the
         * signal drifts so a screen claiming to follow it can be seen doing so.
         * No bit rate anywhere: there is none to read -- see net_phy_t. */
        status->phy     = NET_PHY_HT20;
        status->channel = 6;
        status->rssi    = (int8_t)(-55 - (int)((dt / 3000) % 12));
        return;
    }
    out->state = phase;
}

static void sim_disconnect(void)
{
    s_running = false;
    s_ssid[0] = '\0';
}

static bool sim_available(void) { return true; }

static const net_wifi_ops_t SIM_WIFI = {
    .begin      = sim_begin,
    .poll       = sim_poll,
    .disconnect = sim_disconnect,
    .available  = sim_available,
};

/* Start already joined, for the screenshot harness.
 *
 * The connected card is the main state of the Wi-Fi screen and the only one a
 * scripted tap cannot reach: getting there means the radio toggle, a network
 * row, a warning screen, a password and four seconds of association, over a
 * list that reorders itself between runs. */
void sim_wifi_join_now(const char *ssid)
{
    snprintf(s_ssid, sizeof s_ssid, "%s", ssid ? ssid : "");
    s_scripted = NET_ERR_NONE;
    s_running  = true;
    /* Back-dated past every phase, so the next poll lands on DONE. */
    s_t0_ms = now_ms() - 4000;
    /* Remembered too, because the real join form does it on the attempt -- and
     * the card's bottom half (rejoin automatically, forget this network) only
     * exists for a network the device knows. Without this the harness reaches a
     * state the device never reaches. */
    net_creds_load();
    net_creds_put(s_ssid, "0123456789", "", "", (uint32_t)time(NULL));
    net_creds_save();
    printf("I sim: wifi -> joined %s for the harness\n", s_ssid);
}

void sim_wifi_install(void)
{
    const char *r = getenv("AETHER_WIFI_RESULT");
    if (r && strcmp(r, "none") == 0) {
        printf("I sim: no wifi backend (AETHER_WIFI_RESULT=none) -- as on the board\n");
        return;
    }
    svc_net_set_wifi_ops(&SIM_WIFI);
    printf("I sim: wifi backend installed (AETHER_WIFI_RESULT=%s)\n", r ? r : "ok");
}
