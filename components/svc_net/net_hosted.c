/*
 * net_hosted — the Wi-Fi backend, when the radio is on the other chip.
 *
 * THE SPLIT. The co-processor associates with the access point and does nothing
 * above layer 2; every packet it receives crosses the link as a bare 802.3
 * frame and is handed to lwIP here. DHCP, DNS, TCP, SNTP, every socket in the
 * OS: all of it runs on the P4, against an esp_netif whose driver is the link.
 *
 * That is esp-hosted's architecture and it is the only one that works on this
 * device. The alternative -- an IP stack on the co-processor -- would mean
 * every app that wants a socket asking another chip for one over a
 * request/response link, and would put the tile downloader and the vendor-table
 * fetcher on the far side of a bus from the filesystem they write to.
 *
 * WHY IT LOOKS LIKE ETHERNET TO esp_netif. The frames are 802.3 and the netif's
 * job is to move them. The Wi-Fi flavour of netif exists to drive esp_wifi's
 * own events and wants a radio in this chip to talk to; there isn't one. From
 * lwIP's point of view this genuinely is a wired interface whose cable happens
 * to be an SDIO bus.
 *
 * IT OWNS A TASK, AND THAT IS NOT OPTIONAL. Frames arrive whenever the network
 * sends them, so somebody has to be reading the link the whole time a
 * connection is up -- not when a screen happens to tick. It takes the link the
 * same way Settings' update screen does (svc_scan_link_borrow) and gives it
 * back on disconnect, which is also what puts the sniffers back to work.
 */
#include "svc_net.h"

#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "coproc.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "os_svc.h"
#include "svc_scan.h"
#include "svc_periph.h"

static const char *TAG = "net_hosted";

/* The link's PHY numbering and svc_net's must agree, because net_status_t
 * carries one and the screens read the other. Asserted rather than converted:
 * a switch statement here would be a second place to forget a value. */
_Static_assert((int)NET_PHY_LR == (int)RID_LINK_STA_PHY_LR, "phy enums drifted");
_Static_assert((int)NET_PHY_11B == (int)RID_LINK_STA_PHY_11B, "phy enums drifted");
_Static_assert((int)NET_PHY_11G == (int)RID_LINK_STA_PHY_11G, "phy enums drifted");
_Static_assert((int)NET_PHY_11A == (int)RID_LINK_STA_PHY_11A, "phy enums drifted");
_Static_assert((int)NET_PHY_HT20 == (int)RID_LINK_STA_PHY_HT20, "phy enums drifted");
_Static_assert((int)NET_PHY_HT40 == (int)RID_LINK_STA_PHY_HT40, "phy enums drifted");
_Static_assert((int)NET_PHY_HE20 == (int)RID_LINK_STA_PHY_HE20, "phy enums drifted");
_Static_assert((int)NET_PHY_VHT20 == (int)RID_LINK_STA_PHY_VHT20, "phy enums drifted");

/* Long enough for the receiver to START, not merely to finish a poll. Switching
 * Wi-Fi on with every other radio off powers the co-processor from cold, and
 * svc_scan's task does not look at the borrow until coproc_start() (a 1.55 s
 * power cycle and the enumeration) and the mode request are over. MEASURED on
 * V1: the link comes up 1.8 s after the toggle, so a 2000 ms borrow would give
 * up first and the join would fail with NET_ERR_COPROC whenever Wi-Fi is the
 * first radio on. Still short enough that a join that cannot start says so. */
#define BORROW_MS 5000

typedef enum {
    HOSTED_OFF = 0,
    HOSTED_JOINING,   /* the task has been asked to switch mode and associate */
    HOSTED_RUNNING,   /* the task owns the link and is pumping it */
    HOSTED_FAILED,
} hosted_state_t;

static esp_netif_t *s_netif;
static TaskHandle_t s_task;
static volatile bool s_stop;
/* THE PAUSE, so somebody else can borrow the bus. Not a teardown: the station
 * stays associated and the co-processor stays in station mode; this task simply
 * stops touching the link until it is let go. See svc_scan_link_set_holder(). */
static volatile bool s_pause_req, s_paused;
/* Set by whoever wants a survey, acted on by the worker: requests go out on the
 * one task that owns the link, like everything else here. */
static volatile bool s_scan_req;
#define SURVEY_EVERY_US (8 * 1000000LL)
static volatile hosted_state_t s_state;

static bool s_link_up;       /* the far side says it is associated */
static uint8_t s_mac[6];
static rid_link_sta_t s_sta;
static bool s_have_sta;
static net_err_t s_err;

/* What to join, written by the UI task before the worker starts and read only
 * by the worker. */
static char s_pass[NET_PASS_MAX];
static char s_ident[NET_IDENT_MAX];   /* Enterprise only, else "" */
static char s_user[NET_IDENT_MAX];
static uint8_t s_ssid[32];
static size_t s_ssid_len;

/* ==========================================================================
 * The driver esp_netif drives.
 * ========================================================================== */

typedef struct {
    esp_netif_driver_base_t base;
} hosted_drv_t;

static esp_err_t drv_transmit(void *h, void *buffer, size_t len)
{
    (void)h;
    /* PAUSED MEANS PAUSED IN BOTH DIRECTIONS. This runs on lwIP's task, not on
     * the one that yielded, so without this the borrower would still be sharing
     * the bus with every outgoing packet -- which is the whole thing the yield
     * exists to stop. A dropped frame is a retransmission; a collided request
     * is a screen saying the co-processor is absent. */
    if (s_pause_req) {
        return ESP_OK;
    }
    /* A REFUSAL IS A DROPPED PACKET, NOT A BROKEN INTERFACE. Returning a
     * failure to lwIP makes it report the link as down; what has actually
     * happened is one frame lost on a busy bus, which TCP already survives and
     * which UDP was never promised anything about. */
    coproc_eth_send((const uint8_t *)buffer, len);
    return ESP_OK;
}

static void drv_free_rx(void *h, void *buffer)
{
    (void)h;
    free(buffer);
}

static esp_err_t drv_attach(esp_netif_t *netif, void *args)
{
    hosted_drv_t *drv = args;
    drv->base.netif = netif;

    const esp_netif_driver_ifconfig_t cfg = {
        .handle = drv,
        .transmit = drv_transmit,
        .driver_free_rx_buffer = drv_free_rx,
    };
    return esp_netif_set_driver_config(netif, &cfg);
}

/* ==========================================================================
 * What arrives on the link. Both run on the worker below.
 * ========================================================================== */

static void on_eth(const uint8_t *frame, size_t len)
{
    if (s_netif == NULL || !s_link_up) {
        return;
    }

    /* COPIED, BECAUSE THE FRAME DOES NOT OUTLIVE THE CALL. It is a window into
     * the SDIO read buffer and the next read overwrites it, while lwIP keeps
     * what it is given until the stack is done. drv_free_rx() gives it back. */
    void *copy = malloc(len);
    if (copy == NULL) {
        return;              /* a dropped packet, and TCP's problem */
    }
    memcpy(copy, frame, len);
    esp_netif_receive(s_netif, copy, len, copy);
}

static net_err_t translate(uint8_t reason);

static void on_sta(const rid_link_sta_t *st)
{
    s_sta = *st;
    s_have_sta = true;

    if (st->state == RID_LINK_STA_CONNECTED) {
        if (memcmp(s_mac, st->mac, 6) != 0) {
            memcpy(s_mac, st->mac, 6);
            if (s_netif) {
                esp_netif_set_mac(s_netif, s_mac);
            }
        }
        if (!s_link_up) {
            s_link_up = true;
            /* THE DEVICE'S NAME, NOT lwIP's. This interface never had one, so
             * DHCP sent CONFIG_LWIP_LOCAL_HOSTNAME and the router listed the
             * device as "espressif" over Wi-Fi and "aether-p4" over the cable
             * (seen in the Network app on V1). Set before every
             * DHCP start, so a rename counts from the next join. */
            char host[32];
            svc_net_hostname(host, sizeof host);
            if (host[0]) {
                esp_netif_set_hostname(s_netif, host);
            }
            /* ACTION_CONNECTED IS WHAT STARTS DHCP. Without it the interface is
             * up and silent, which looks exactly like an access point that took
             * the password and then ignored us. */
            esp_netif_action_connected(s_netif, NULL, 0, NULL);
            ESP_LOGI(TAG, "associated with %.*s; asking for an address", (int)st->ssid_len, st->ssid);
        }
        return;
    }

    const bool was_up = s_link_up;
    if (s_link_up) {
        s_link_up = false;
        esp_netif_action_disconnected(s_netif, NULL, 0, NULL);
    }

    /* A STATION THAT HAS FAILED HAS NO BUSINESS HOLDING THE RADIO.
     *
     * The worker only ever stopped when somebody pressed disconnect, so a join
     * that failed -- a wrong password, an access point that refused, a rejoin
     * at boot that did not take -- left it holding the link in station mode for
     * ever. MEASURED after an auto-join answered reason 202: an empty network
     * list, because the co-processor cannot survey while it is a station and
     * nothing was going to tell it to stop being one.
     *
     * Letting go here puts the co-processor back where svc_scan wants it. A
     * retry is a new worker, which is what the join screen already does. */
    /* AND THE FAILURE IS LATCHED, not left for the poll to read off s_sta. The
     * co-processor follows FAILED with DOWN within milliseconds, and the poll
     * runs on a UI tick: it saw DOWN, reported IDLE, and the one retry that
     * exists for exactly this (svc_net_wifi.c, retry_auto: the intermittent
     * reason 202 at boot) never fired. MEASURED on V1: the rejoin failed on 2
     * of 4 boots in a row and then sat idle with Wi-Fi on; with the latch, 8 of 8
     * boots joined, 7 of them on the retry. */
    if (st->state == RID_LINK_STA_FAILED) {
        s_err = translate(st->reason);
        s_state = HOSTED_FAILED;
        s_stop = true;
    }

    /* And neither has one whose connection has ended. The first DOWN is the
     * station announcing that it exists, which is not that -- hence was_up. */
    if (st->state == RID_LINK_STA_DOWN && was_up) {
        s_stop = true;
    }
}

/* ==========================================================================
 * The interface.
 * ========================================================================== */

static bool netif_up(void)
{
    if (s_netif != NULL) {
        return true;
    }

    esp_netif_inherent_config_t base = ESP_NETIF_INHERENT_DEFAULT_ETH();
    /* ITS OWN KEY, OR esp_netif REFUSES IT. The Ethernet defaults carry
     * if_key "ETH_DEF", and the wired half has already registered one under
     * that name on the base board -- so this returned NULL with
     * "config or if_key is NULL or duplicate key" and the whole Wi-Fi path was
     * dead on a board with a socket, and fine on one without. */
    base.if_key = "WIFI_CP";
    base.if_desc = "coproc";

    /* ITS OWN IP EVENTS. The Ethernet defaults carry get_ip_event =
     * IP_EVENT_ETH_GOT_IP, so with them this interface would announce its DHCP
     * lease as the CABLE'S -- and svc_net, which listens for exactly that
     * event, would write the Wi-Fi address into the wired half's status: the
     * Ethernet screen showing an address and a link speed with no cable in.
     *
     * STA rather than none: this genuinely is a Wi-Fi station, nothing else on
     * this device posts these (esp_wifi does not run on the P4), and an
     * interface with no event at all is one nothing can react to. */
    base.get_ip_event = IP_EVENT_STA_GOT_IP;
    base.lost_ip_event = IP_EVENT_STA_LOST_IP;
    /* A WORSE ROUTE THAN THE CABLE, DELIBERATELY. A larger priority wins,
     * and the cable is the steadier of the two: it shares its medium with
     * nothing, while this one shares an antenna with everything else the
     * co-processor is doing. With a cable in, traffic goes over the cable. */
    base.route_prio = 40;

    const esp_netif_config_t cfg = {
        .base = &base,
        .driver = NULL,
        .stack = ESP_NETIF_NETSTACK_DEFAULT_ETH,
    };

    s_netif = esp_netif_new(&cfg);
    if (s_netif == NULL) {
        ESP_LOGE(TAG, "esp_netif_new failed");
        return false;
    }

    static hosted_drv_t drv;
    memset(&drv, 0, sizeof drv);
    drv.base.post_attach = drv_attach;

    if (esp_netif_attach(s_netif, &drv) != ESP_OK) {
        ESP_LOGE(TAG, "esp_netif_attach failed");
        esp_netif_destroy(s_netif);
        s_netif = NULL;
        return false;
    }
    esp_netif_action_start(s_netif, NULL, 0, NULL);
    return true;
}

/* ==========================================================================
 * The worker that owns the link for as long as Wi-Fi is up.
 * ========================================================================== */

/* WHICH INTERFACE CARRIES THE DEFAULT ROUTE, decided here because esp_netif
 * cannot decide it.
 *
 * MEASURED AS: connected to Wi-Fi, with an address on screen, and not one byte
 * downloadable. esp_netif picks the default by route_prio alone --
 *
 *     if (s_last_default && esp_netif_is_netif_up(s_last_default)
 *         && (s_last_default->route_prio > esp_netif->route_prio))
 *         esp_netif_set_default_netif_internal(s_last_default);
 *
 * -- and never asks whether the incumbent has an address. The wired interface
 * comes up at boot with prio 50, no cable and no address, and keeps the default
 * route against this one's 40 for ever. DHCP still worked, which is what made
 * it look like a working connection: the DHCP client sends bound to its own
 * netif and never consults the default route. Everything else did not.
 *
 * The priorities are still right -- with a cable in, the cable should win --
 * so what is wrong is that "up" is not the same as "usable". This says so
 * explicitly, once a second, and hands the route back on the way out.
 *
 * esp_netif_set_default_netif() latches an override that stops the automatic
 * rule for good, which is why the exit path has to put it back rather than
 * leaving it to work itself out. */
static void route_arbitrate(void)
{
    esp_netif_t *eth = (esp_netif_t *)svc_net_eth_netif();
    net_status_t st;
    const bool eth_up = eth != NULL && svc_net_eth_status(&st) && st.connected;

    esp_netif_t *want;
    if (eth_up) {
        want = eth;
    } else if (s_link_up) {
        want = s_netif;
    } else {
        want = NULL;
    }
    if (want != NULL && want != esp_netif_get_default_netif()) {
        esp_netif_set_default_netif(want);
    }
}

/* Handing the bus over without giving up the connection. The station stays
 * associated the whole time -- what stops is this side reading and writing --
 * so a borrower gets a quiet link and the network is still there afterwards. */
static bool hosted_yield(uint32_t timeout_ms)
{
    if (s_task == NULL) {
        return true;          /* nothing of ours on the bus */
    }
    s_pause_req = true;
    for (uint32_t w = 0; !s_paused && w < timeout_ms; w += 10) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    if (!s_paused) {
        s_pause_req = false;
        return false;
    }
    return true;
}

static void hosted_resume(void)
{
    s_pause_req = false;
}

static void hosted_task(void *arg)
{
    (void)arg;

    if (!svc_scan_link_borrow(BORROW_MS)) {
        ESP_LOGE(TAG, "the receiver would not let go of the link");
        s_err = NET_ERR_COPROC;
        s_state = HOSTED_FAILED;
        goto done;
    }

    /* Called off while waiting for the link -- the toggle, or airplane mode
     * whose release found the bus down and cut the rail. Starting the chip now
     * would power it back up inside the mode that just switched it off. */
    if (s_stop) {
        goto give_back;
    }

    /* The receiver leaves the bus UP when it yields, so this is usually a
     * no-op. It is not when Wi-Fi is the first radio switched on since boot. */
    if (!coproc_is_up() && !coproc_start()) {
        ESP_LOGE(TAG, "no co-processor");
        s_err = NET_ERR_COPROC;
        s_state = HOSTED_FAILED;
        goto give_back;
    }

    coproc_on_eth(on_eth);
    coproc_on_sta(on_sta);

    /* THE WI-FI SURVEY STOPS HERE, AND NOTHING ELSE DOES. A station cannot
     * hop channels, so the co-processor's Wi-Fi capture goes; its BLE observer
     * does not have to, because the two stacks coexist on the far chip. So the
     * ear the Bluetooth toggle asks for is passed straight through, and the
     * device keeps hearing Bluetooth while it is on a network. */
    uint8_t ears = os_radio_on(OS_RADIO_BT) ? (uint8_t)RID_LINK_RADIO_BLE : 0;
    if (!coproc_set_mode(RID_LINK_MODE_WIFI_STA, ears)) {
        ESP_LOGE(TAG, "the co-processor would not switch to station mode");
        s_err = NET_ERR_COPROC;
        s_state = HOSTED_FAILED;
        goto give_back;
    }

    /* WAIT FOR THE STATION TO SAY IT IS THERE. Switching mode stops two
     * sniffers and starts a station, and esp_wifi announces the last of that
     * with its own event -- asking it to associate before then is asking a
     * radio that is still being set up, and it answers with a refused
     * authentication that looks exactly like a wrong password.
     *
     * MEASURED as an intermittent reason 202 on the rejoin at boot: the same
     * stored key that had just worked, failing on the next power-up. */
    for (int i = 0; !s_have_sta && i < 40; i++) {
        coproc_poll(50);
    }

    if (!coproc_sta_connect(s_ssid, s_ssid_len, s_pass, s_ident, s_user)) {
        s_err = NET_ERR_COPROC;
        s_state = HOSTED_FAILED;
        goto give_back;
    }

    s_state = HOSTED_RUNNING;

    /* Registered only now: everything above still had to BORROW the link, and a
     * holder that yields to its own borrow would deadlock on itself. */
    static const svc_scan_link_holder_t HOLDER = {
        .yield = hosted_yield,
        .resume = hosted_resume,
    };
    svc_scan_link_set_holder(&HOLDER);

    /* AND NOW JUST READ, FOREVER. Two hundred milliseconds is the receiver's
     * figure and it is not a latency: coproc_poll() returns the moment the far
     * side has something, and only waits that long when it has nothing.
     *
     * Once a second the far chip is asked to say its state again. That is for
     * signal strength alone -- everything else in the record only changes when
     * something happens, and something happening already sends one. It costs a
     * request on a link that measures three megabytes a second. */
    int64_t next_refresh = 0;
    while (!s_stop) {
        if (s_pause_req) {
            /* Announced only after the last poll has returned, so a borrower
             * that sees this knows the bus is genuinely idle. */
            s_paused = true;
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }
        s_paused = false;
        /* BEFORE THE POLL, and it is the receiver's slot rather than ours.
         * While this worker holds the link, svc_scan's own task does not
         * exist -- so a GATT walk asked for from the Bluetooth app has nobody
         * to send it unless this does. That was the whole of "GATT does
         * nothing while you are on a network": the two radios were fine and
         * the command never left the P4. */
        svc_scan_link_send_pending();
        coproc_poll(svc_periph_hurry() ? 10 : 200);
        if (s_scan_req) {
            s_scan_req = false;
            coproc_sta_scan();
        }
        const int64_t now = esp_timer_get_time();
        if (now >= next_refresh) {
            next_refresh = now + 1000LL * 1000;
            route_arbitrate();
            /* The Bluetooth toggle can move while the station is up, and the
             * far chip only learns about it here: this is the task that owns
             * the bus, and coproc_set_mode() blocks for an answer. */
            const uint8_t now_ears = os_radio_on(OS_RADIO_BT) ? (uint8_t)RID_LINK_RADIO_BLE : 0;
            if (now_ears != ears && coproc_set_mode(RID_LINK_MODE_WIFI_STA, now_ears)) {
                ears = now_ears;
            }
            if (s_link_up) {
                coproc_sta_refresh();
            }
        }
    }

    coproc_sta_disconnect();

give_back:
    /* The route goes back to the cable -- or to nothing, if there is no cable
     * either. Left alone it would stay latched on an interface that is about to
     * stop having an address. */
    {
        esp_netif_t *eth = (esp_netif_t *)svc_net_eth_netif();
        if (eth != NULL) {
            esp_netif_set_default_netif(eth);
        }
    }
    svc_scan_link_set_holder(NULL);
    s_pause_req = s_paused = false;
    coproc_on_eth(NULL);
    coproc_on_sta(NULL);
    if (s_link_up) {
        s_link_up = false;
        if (s_netif) {
            esp_netif_action_disconnected(s_netif, NULL, 0, NULL);
        }
    }
    /* REMOTE ID GETS ITS RADIO BACK. svc_scan puts the co-processor into
     * RID_SCAN itself when it takes the link again -- it is the side that knows
     * which ears the toggles ask for -- so this only has to let go.
     *
     * UNLESS NOBODY WILL. With no radio left that wants the receiver -- the
     * Wi-Fi toggle and airplane mode both end here -- the last one off the
     * link is the one that powers the co-processor down. Otherwise the chip
     * stays powered and enumerated with nobody reading it. Before the link is
     * returned: whoever is waiting for it (svc_sdr) starts the chip at once,
     * and this must not then stop it. */
    if (!svc_scan_running()) {
        coproc_stop();
    }
    svc_scan_link_return();

done:
    s_task = NULL;
    vTaskDelete(NULL);
}

/* ==========================================================================
 * The ops svc_net drives. All of these run on the UI task.
 * ========================================================================== */

static bool hosted_available(void)
{
    return true;
}

static bool hosted_begin(const char *ssid, const char *password, const char *identity, const char *username)
{
    if (ssid == NULL || ssid[0] == '\0') {
        return false;
    }

    if (!netif_up()) {
        return false;
    }

    /* ALREADY THERE IS NOT A FAILURE. Tapping the network you are on -- which
     * is what somebody does after a rejoin, to look at it -- asked for a second
     * join, found the worker running, refused, and the screen said it could not
     * connect. About a network it was connected to. */
    if (s_task != NULL && s_link_up && s_sta.ssid_len && strncmp(s_sta.ssid, ssid, s_sta.ssid_len) == 0 &&
        ssid[s_sta.ssid_len] == '\0') {
        return true;
    }

    /* A DIFFERENT NETWORK MEANS LEAVING THIS ONE FIRST, and that is a wait.
     *
     * The worker owns the link and the station mode for as long as it lives, so
     * there is no way to start a second one; and it only notices a stop when
     * its poll returns, up to a poll interval later. Waiting a quarter of a
     * second and refusing anything else would make switching networks, the
     * ordinary case, the one thing it cannot do.
     *
     * Waited for on the UI task because the alternative -- keeping a worker
     * alive between connections -- means holding the radio in station mode
     * while disconnected, so the sniffers never come back after somebody has
     * asked for them. */
    if (s_task != NULL) {
        s_stop = true;
        for (int i = 0; s_task != NULL && i < 60; i++) {
            vTaskDelay(pdMS_TO_TICKS(10));
        }
        if (s_task != NULL) {
            return false;
        }
    }

    s_ssid_len = strnlen(ssid, sizeof s_ssid);
    memcpy(s_ssid, ssid, s_ssid_len);
    snprintf(s_pass, sizeof s_pass, "%s", password ? password : "");
    snprintf(s_ident, sizeof s_ident, "%s", identity ? identity : "");
    snprintf(s_user, sizeof s_user, "%s", username ? username : "");

    s_stop = false;
    s_have_sta = false;
    s_err = NET_ERR_NONE;
    s_state = HOSTED_JOINING;
    memset(&s_sta, 0, sizeof s_sta);

    /* NOT ON THIS THREAD. Borrowing the link waits for the receiver to finish
     * a poll and switching the co-processor's mode waits for it to answer --
     * hundreds of milliseconds either way, and this is the LVGL task. */
    if (xTaskCreate(hosted_task, "net_hosted", 6144, NULL, 4, &s_task) != pdPASS) {
        s_state = HOSTED_FAILED;
        s_err = NET_ERR_OTHER;
        return false;
    }
    return true;
}

static void hosted_disconnect(void)
{
    s_stop = true;
    /* Not waited for. The task leaves within a poll interval, and the UI task
     * may not spend that; every screen reads the state rather than assuming. */
    s_state = HOSTED_OFF;
    s_have_sta = false;
}

static void fill_status(net_status_t *out)
{
    memset(out, 0, sizeof *out);
    if (s_netif == NULL || !s_link_up) {
        return;
    }

    esp_netif_ip_info_t ip;
    if (esp_netif_get_ip_info(s_netif, &ip) != ESP_OK || ip.ip.addr == 0) {
        return;
    }

    out->connected = true;
    out->backend = NET_BACKEND_WIFI;
    esp_ip4addr_ntoa(&ip.ip, out->ip, sizeof out->ip);
    esp_ip4addr_ntoa(&ip.gw, out->gw, sizeof out->gw);
    esp_ip4addr_ntoa(&ip.netmask, out->netmask, sizeof out->netmask);
    snprintf(out->ssid, sizeof out->ssid, "%.*s", (int)s_sta.ssid_len, s_sta.ssid);

    esp_netif_dns_info_t dns;
    if (esp_netif_get_dns_info(s_netif, ESP_NETIF_DNS_MAIN, &dns) == ESP_OK) {
        esp_ip4addr_ntoa(&dns.ip.u_addr.ip4, out->dns, sizeof out->dns);
    }

    /* From the far chip, refreshed on its own clock -- see the poll below. */
    out->rssi = s_sta.rssi;
    out->channel = s_sta.channel;
    out->phy = s_sta.phy;
}

static net_err_t translate(uint8_t reason)
{
    switch (reason) {
    case RID_LINK_STA_ERR_PASSWORD:
        return NET_ERR_BAD_PASSWORD;
    case RID_LINK_STA_ERR_NOT_FOUND:
        return NET_ERR_NOT_FOUND;
    case RID_LINK_STA_ERR_TIMEOUT:
        return NET_ERR_NO_ADDRESS;
    default:
        return NET_ERR_OTHER;
    }
}

static void hosted_poll(net_join_t *join, net_status_t *status)
{
    /* DERIVED WHOLE, EVERY TIME. Writing into whatever the caller already
     * holds and leaving the rest alone would let a phase and an error from two
     * different moments sit side by side -- "switching mode" carrying the error
     * code of a join that ended a minute earlier, for ever, because nothing
     * corrects a field nobody is writing.
     *
     * Read only. Everything that can block happens on the worker; this is the
     * UI's window onto it, called from a timer several times a second. */
    net_join_state_t st = NET_JOIN_IDLE;
    net_err_t err = NET_ERR_NONE;

    if (s_state == HOSTED_FAILED) {
        st = NET_JOIN_FAILED;
        err = s_err;
    } else if (s_have_sta) {
        switch (s_sta.state) {
        case RID_LINK_STA_ASSOCIATING:
            st = NET_JOIN_ASSOCIATING;
            break;
        case RID_LINK_STA_CONNECTED:
            /* Associated is not connected. The address is what the screens and
             * every downstream service need, and between the two there is a
             * DHCP exchange that fails on its own -- a captive portal that
             * associates anyone and answers nothing looks exactly like this. */
            st = NET_JOIN_GETTING_IP;
            break;
        case RID_LINK_STA_FAILED:
            st = NET_JOIN_FAILED;
            err = translate(s_sta.reason);
            break;
        default:
            /* DOWN. Which is "switching" only while we are still setting one
             * up -- the station says DOWN the moment it exists, and again
             * after a connection ends, and calling the second one "switching
             * mode" is a spinner that never stops. */
            st = (s_state == HOSTED_JOINING) ? NET_JOIN_SWITCHING : NET_JOIN_IDLE;
            break;
        }
    } else if (s_state == HOSTED_JOINING) {
        st = NET_JOIN_SWITCHING;
    }

    fill_status(status);
    if (status->connected) {
        st = NET_JOIN_DONE;
        err = NET_ERR_NONE;
    }

    join->state = st;
    join->err = err;
}

static const net_wifi_ops_t HOSTED_OPS = {
    .begin = hosted_begin,
    .poll = hosted_poll,
    .disconnect = hosted_disconnect,
    .available = hosted_available,
};

void net_hosted_scan(void)
{
    /* A scan steps off the working channel, so the pace is kept here and the
     * screens just ask on every tick. */
    static int64_t next;
    const int64_t now = esp_timer_get_time();
    if (s_task != NULL && s_link_up && now >= next) {
        next = now + SURVEY_EVERY_US;
        s_scan_req = true;
    }
}

void net_hosted_install(void)
{
    svc_net_set_wifi_ops(&HOSTED_OPS);
}
