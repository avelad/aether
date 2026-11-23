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
#include "net_creds.h"
#include "os_svc.h"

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

/* The rejoin walk's state -- see "Rejoining without being asked" below. Up here
 * with the other statics because svc_net_wifi_disconnect() has to be able to
 * call the walk off, and it is declared before any of that. */
static bool s_auto_walking;
static int s_auto_next;        /* index into net_creds, counting downwards */
static int s_auto_current;     /* the one being tried, for the retry below */
static bool s_auto_retried;
static int s_auto_busy;        /* tries left while the link is lent out */

static net_join_t s_join;
static net_status_t s_wifi_status;

void svc_net_set_wifi_ops(const net_wifi_ops_t *ops)
{
    s_wifi = ops;
}

bool svc_net_wifi_available(void)
{
    return s_wifi != NULL && (s_wifi->available == NULL || s_wifi->available());
}

bool svc_net_wifi_join(const char *ssid, const char *password)
{
    return svc_net_wifi_join_eap(ssid, password, NULL, NULL);
}

bool svc_net_wifi_join_eap(const char *ssid, const char *password, const char *identity, const char *username)
{
    if (!svc_net_wifi_available() || ssid == NULL || ssid[0] == '\0') {
        return false;
    }

    /* AIRPLANE MODE IS NOT ADVICE. NET_ERR_AIRPLANE has been in the failure
     * list since the screens were written and nothing ever produced it: a join
     * started from Settings went straight past it and switched a transmitter on
     * inside a mode whose entire promise is that none are. */
    if (os_airplane()) {
        memset(&s_join, 0, sizeof s_join);
        snprintf(s_join.ssid, sizeof s_join.ssid, "%s", ssid);
        s_join.state = NET_JOIN_FAILED;
        s_join.err = NET_ERR_AIRPLANE;
        return false;
    }

    /* AND THE RADIO GOES ON HERE, THROUGH os_radio_set, so the exclusion with
     * Remote ID is enforced in the one place that owns it.
     *
     * A join that reaches the co-processor without the Wi-Fi toggle moving
     * would -- from a QR code, one tap from anywhere -- put the radio on a
     * network with the Wi-Fi switch still reading "off". A switch that lies about what the radio is doing is worse
     * than no switch. */
    if (!os_radio_on(OS_RADIO_WIFI)) {
        os_radio_set(OS_RADIO_WIFI, true);
    }
    /* One at a time. Two joins would fight over one radio, and the second would
     * report the first one's phases. */
    if (s_join.state != NET_JOIN_IDLE && s_join.state != NET_JOIN_DONE && s_join.state != NET_JOIN_FAILED) {
        return false;
    }

    memset(&s_join, 0, sizeof s_join);
    snprintf(s_join.ssid, sizeof s_join.ssid, "%s", ssid);
    s_join.state = NET_JOIN_SWITCHING;

    /* A LONE IDENTITY IS ALSO THE USERNAME. Most networks use one name for
     * both, and an Enterprise entry saved with only one of them must not
     * rejoin as a personal network -- that would offer the EAP password to
     * the access point as its key. */
    if (identity == NULL) {
        identity = "";
    }
    if (username == NULL || username[0] == '\0') {
        username = identity;
    }
    if (s_wifi->begin == NULL || !s_wifi->begin(ssid, password ? password : "", identity, username)) {
        s_join.state = NET_JOIN_FAILED;
        s_join.err = NET_ERR_OTHER;
        return false;
    }
    /* The password -- and an Enterprise identity -- is not kept here:
     * net_creds is the one place that stores it, so there is one place that
     * says how (ARCHITECTURE §7.8). */
    return true;
}

void svc_net_wifi_join_state(net_join_t *out)
{
    if (out != NULL) {
        *out = s_join;
    }
}

void svc_net_wifi_disconnect(void)
{
    /* ASKED FOR BY A PERSON, so the walk stops. Without this, disconnecting
     * from the network it had just rejoined would send it to the next one on
     * the list, which reads as the device refusing to be disconnected. */
    s_auto_walking = false;
    if (s_wifi != NULL && s_wifi->disconnect != NULL) {
        s_wifi->disconnect();
    }
    memset(&s_join, 0, sizeof s_join);
    memset(&s_wifi_status, 0, sizeof s_wifi_status);
}

/* ==========================================================================
 * Rejoining without being asked.
 *
 * A LIST WALK, NOT A RETRY LOOP. The state is which saved network we are
 * currently trying; poll() below advances it when that one turns out not to be
 * in range, and abandons the walk for any other failure. Two networks marked
 * for rejoining is the ordinary case -- home and work -- and neither is in
 * range of the other, so "not found" has to mean "try the next one" rather
 * than "give up".
 * ========================================================================== */

bool svc_net_wifi_autojoining(void)
{
    return s_auto_walking;
}

/* The next saved network marked for rejoining, newest first, or -1.
 *
 * NEWEST FIRST BECAUSE IT IS THE ONLY HONEST ORDER. We do not record when a
 * network was last joined, only when its password was saved, and inventing a
 * number to sort by would be worse than "the one you set up most recently". */
static int next_auto(int from)
{
    for (int i = from; i >= 0; i--) {
        const net_cred_t *c = net_creds_at(i);
        if (c != NULL && c->autoconnect) {
            return i;
        }
    }
    return -1;
}

/* How many times a rejoin waits out a co-processor that is busy -- see
 * autojoin_poll(). Each try already waits five seconds for the link inside the
 * backend (net_hosted.c, BORROW_MS), so eight is about fifty seconds: several
 * times the 6.5 s a co-processor update MEASURED on V1, and short enough that
 * a co-processor that is genuinely gone stops being asked. */
#define AUTO_BUSY_TRIES 8

/* A saved network, with whatever it was saved with: an Enterprise entry
 * rejoins as Enterprise. */
static bool join_saved(const net_cred_t *c)
{
    return svc_net_wifi_join_eap(c->ssid, c->password, c->identity, c->username);
}

static bool try_auto(int index)
{
    const net_cred_t *c = net_creds_at(index);
    if (c == NULL) {
        return false;
    }
    s_auto_next = index - 1;
    s_auto_current = index;
    s_auto_retried = false;
    s_auto_busy = AUTO_BUSY_TRIES;
    return join_saved(c);
}

/* ONCE MORE BEFORE BELIEVING IT. An association can be refused for reasons that
 * look exactly like a wrong key from here: an access point that ignores the
 * authentication frame because it is busy or has seen too many attempts, a
 * radio that has just come out of sniffer mode.
 *
 * MEASURED as an intermittent "reason 202" on the rejoin at boot -- the same
 * stored key that had worked minutes earlier, refused about half the time, and
 * the co-processor's own log showing "state: init -> auth" and straight back:
 * it reached authentication and got no answer.
 *
 * One retry, of the same network, only on a rejoin nobody asked for. A join
 * somebody is watching is not retried -- they can see what happened and retype
 * the key -- and a key that really is wrong ends up reported either way. */
static bool retry_auto(void)
{
    if (s_auto_retried) {
        return false;
    }
    s_auto_retried = true;
    const net_cred_t *c = net_creds_at(s_auto_current);
    if (c == NULL) {
        return false;
    }
    return join_saved(c);
}

void svc_net_wifi_autojoin(void)
{
    if (!svc_net_wifi_available()) {
        return;
    }
    if (s_auto_walking) {
        return;
    }
    if (s_wifi_status.connected) {
        return;
    }

    /* A CABLE IS ALREADY A CONNECTION. Rejoining beside one buys nothing --
     * the traffic goes over the cable either way -- and costs the aircraft
     * receiver, which is the one thing this whole feature is careful about.
     * Somebody who wants Wi-Fi as well can still ask for it by hand. */
    {
        net_status_t eth;
        if (svc_net_eth_status(&eth) && eth.connected) {
            return;
        }
    }
    if (s_join.state == NET_JOIN_SWITCHING || s_join.state == NET_JOIN_ASSOCIATING ||
        s_join.state == NET_JOIN_GETTING_IP) {
        return;
    }

    /* READ THEM FIRST.
     *
     * net_creds keeps the table in RAM and fills it from NVS on demand, and
     * the other callers of net_creds_load() are SCREENS. On a device that has
     * just booted, or just come out of airplane mode, the table would be
     * empty, next_auto() would find nothing marked, and rejoining would do
     * nothing until somebody visited Settings' Wi-Fi screen.
     *
     * Loading here rather than at startup keeps the ownership where it belongs:
     * this is the only thing in the OS that needs the table without a screen
     * attached, and it runs when a toggle moves, not in a loop. Every mutation
     * saves immediately, so re-reading can never lose an edit. */
    net_creds_load();

    const int first = next_auto(net_creds_count() - 1);
    if (first < 0) {
        return;
    }

    s_auto_walking = true;
    if (!try_auto(first)) {
        s_auto_walking = false;
    }
}

static void autojoin_poll(void)
{
    if (!s_auto_walking) {
        return;
    }

    if (s_join.state == NET_JOIN_DONE) {
        s_auto_walking = false;
        return;
    }
    if (s_join.state != NET_JOIN_FAILED) {
        return;
    }

    /* A BUSY CO-PROCESSOR IS NOT A FAILED NETWORK. At boot the rejoin and
     * os_update_boot() start within the same second, and when the system
     * carries a newer co-processor image the update borrows the link for the
     * whole transfer. The join could not get the link, said NET_ERR_COPROC,
     * and -- that being neither "not found" nor a refused key -- the walk
     * ended there. MEASURED on V1: every boot that updated the co-processor
     * came up with Wi-Fi on and no network.
     *
     * So the same network again, a bounded number of times, until the link is
     * free. Unless a cable has come up meanwhile: the rejoin does not start
     * beside one (svc_net_wifi_autojoin()), and it does not continue beside one
     * either. */
    if (s_join.err == NET_ERR_COPROC && s_auto_busy > 0) {
        net_status_t eth;
        if (svc_net_eth_status(&eth) && eth.connected) {
            s_auto_walking = false;
            return;
        }
        s_auto_busy--;
        const net_cred_t *c = net_creds_at(s_auto_current);
        if (c != NULL && join_saved(c)) {
            return;
        }
        s_auto_walking = false;
        return;
    }

    /* A REFUSED KEY GETS A SECOND GO, and then it is believed. So does an
     * access point that never answered: the co-processor reports
     * AUTH_EXPIRE / ASSOC_EXPIRE as a timeout, which arrives here as
     * NET_ERR_NO_ADDRESS. MEASURED on V1 as "state: init -> auth" and, a
     * second later, "disconnected, reason 2" on a boot rejoin, with the same
     * stored key joining moments after -- the reason-202 story again, under
     * another code. */
    if ((s_join.err == NET_ERR_BAD_PASSWORD || s_join.err == NET_ERR_NO_ADDRESS) && retry_auto()) {
        return;
    }

    /* ONLY "not in range" MOVES ON. A wrong password is not a reason to try
     * somewhere else -- the next network is not a better guess at this one, and
     * a device that walks a list until something accepts it is a device that
     * ends up joined somewhere nobody chose. */
    if (s_join.err != NET_ERR_NOT_FOUND) {
        s_auto_walking = false;
        return;
    }

    const int next = next_auto(s_auto_next);
    if (next < 0 || !try_auto(next)) {
        s_auto_walking = false;
    }
}

void svc_net_wifi_scan(void)
{
    /* Through the backend, because only it knows whether there is a radio and
     * whose task may talk to it. The simulator's has nothing to survey and says
     * so by not defining this -- see the weak definition below. */
    void net_hosted_scan(void);
    net_hosted_scan();
}

void svc_net_poll(void)
{
    if (s_wifi == NULL || s_wifi->poll == NULL) {
        return;
    }
    s_wifi->poll(&s_join, &s_wifi_status);
    autojoin_poll();
}

/* What the Wi-Fi backend currently has, for the wired half to merge with.
 *
 * The merge lives in each svc_net_get() rather than here because ETHERNET WINS
 * when both are up: it is the steadier of the two, and a device with a cable in
 * it should not report that its address came from the radio. Only the wired
 * half knows whether it has a link. */
bool svc_net_wifi_status(net_status_t *out)
{
    if (out == NULL || !s_wifi_status.connected) {
        return false;
    }
    *out = s_wifi_status;
    out->backend = NET_BACKEND_WIFI;
    snprintf(out->ssid, sizeof out->ssid, "%s", s_join.ssid);
    return true;
}
