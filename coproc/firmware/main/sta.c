#include "sta.h"
#include "link.h"

#include <string.h>
#include <stdlib.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "esp_wifi_types.h"
#include "esp_event.h"
#include "esp_private/wifi.h"
#include "esp_eap_client.h"

static const char *TAG = "sta";

static bool s_running;
static uint8_t s_state = RID_LINK_STA_DOWN;
static uint8_t s_reason;
static uint8_t s_mac[6];
static int8_t s_rssi;
static uint8_t s_phy;
static uint8_t s_channel;
static uint8_t s_ssid[32];
static uint8_t s_ssid_len;
static bool s_scanning;

/* A roam in progress: the supplicant has left one AP for another of the same
 * network (802.11v) and the next association has not arrived yet. */
static volatile bool s_roaming;
static esp_timer_handle_t s_roam_timer;

/* HOW LONG A ROAM MAY TAKE before it counts as a lost connection. A Fast BSS
 * Transition takes tens of milliseconds; an Enterprise network without 11r
 * repeats its whole EAP exchange at the new AP, which is seconds. */
#define ROAM_TIMEOUT_US (10ull * 1000 * 1000)

/* ==========================================================================
 * Telling the P4 what happened.
 * ========================================================================== */

/* esp_wifi's enum to the link's. Translated here, on the chip that owns the
 * driver, for the same reason the disconnect reasons are: the P4 should not
 * carry a copy of an enum it does not otherwise need, and a firmware update to
 * the radio should not silently change what a screen means. */
static uint8_t phy_of(void)
{
    wifi_phy_mode_t m;
    if (esp_wifi_sta_get_negotiated_phymode(&m) != ESP_OK) {
        return RID_LINK_STA_PHY_NONE;
    }
    switch (m) {
    case WIFI_PHY_MODE_LR:
        return RID_LINK_STA_PHY_LR;
    case WIFI_PHY_MODE_11B:
        return RID_LINK_STA_PHY_11B;
    case WIFI_PHY_MODE_11G:
        return RID_LINK_STA_PHY_11G;
    case WIFI_PHY_MODE_11A:
        return RID_LINK_STA_PHY_11A;
    case WIFI_PHY_MODE_HT20:
        return RID_LINK_STA_PHY_HT20;
    case WIFI_PHY_MODE_HT40:
        return RID_LINK_STA_PHY_HT40;
    case WIFI_PHY_MODE_HE20:
        return RID_LINK_STA_PHY_HE20;
    case WIFI_PHY_MODE_VHT20:
        return RID_LINK_STA_PHY_VHT20;
    default:
        return RID_LINK_STA_PHY_NONE;
    }
}

static void publish(void)
{
    rid_link_sta_t st = {
        .state = s_state,
        .reason = s_reason,
        .rssi = s_rssi,
        .phy = s_phy,
        .channel = s_channel,
        .ssid_len = s_ssid_len,
    };
    memcpy(st.mac, s_mac, sizeof st.mac);
    if (s_ssid_len) {
        memcpy(st.ssid, s_ssid, s_ssid_len);
    }

    uint8_t body[RID_LINK_STA_HDR + 33];
    const size_t n = rid_link_sta_encode(&st, body, sizeof body);
    /* link_send(), not link_send_queued(): a state change dropped because the
     * queue happened to be full leaves the P4's join screen stuck on a phase
     * that has already ended, which is exactly the "spinner forever" the join
     * design exists to avoid. */
    if (n) {
        link_send(RID_LINK_MSG_STA, body, n);
    }
}

void sta_report(void)
{
    /* RE-READ, NOT RE-SENT. Signal strength changes as somebody walks around
     * the room, and a screen that shows the figure from the moment of
     * association is a screen that tells you nothing about where you are now.
     * The P4 asks for this on its own clock; see coproc_sta_refresh(). */
    if (s_state == RID_LINK_STA_CONNECTED) {
        wifi_ap_record_t ap;
        if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
            s_rssi = (int8_t)ap.rssi;
            s_channel = ap.primary;
        }
        s_phy = phy_of();
    }
    publish();
}

static void set_state(uint8_t state, uint8_t reason)
{
    if (state == s_state && reason == s_reason) {
        return;
    }
    s_state = state;
    s_reason = reason;
    publish();
}

/* WHY THIS TRANSLATION IS HERE AND NOT IN THE UI.
 *
 * esp_wifi has about forty disconnect reasons and the join screen has four
 * things it can usefully say. Mapping them on the chip that owns the codes
 * keeps the P4 from carrying a copy of an enum it does not otherwise need, and
 * keeps a firmware update to the radio from silently changing what a screen
 * means. Anything not listed is OTHER, said honestly. */
static uint8_t translate(uint8_t reason)
{
    switch (reason) {
    /* The handshake got far enough to be refused, which only happens when the
     * key is wrong. NO_AP_FOUND is deliberately NOT here: a network out of
     * range must never ask anyone to retype a password that was correct. */
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_MIC_FAILURE:
    case WIFI_REASON_AUTH_FAIL:
    /* The RADIUS server refused the identity, username or password. */
    case WIFI_REASON_802_1X_AUTH_FAILED:
        return RID_LINK_STA_ERR_PASSWORD;

    case WIFI_REASON_NO_AP_FOUND:
        return RID_LINK_STA_ERR_NOT_FOUND;

    case WIFI_REASON_ASSOC_EXPIRE:
    case WIFI_REASON_AUTH_EXPIRE:
    case WIFI_REASON_CONNECTION_FAIL:
        return RID_LINK_STA_ERR_TIMEOUT;

    default:
        return RID_LINK_STA_ERR_OTHER;
    }
}

/* ==========================================================================
 * Roaming.
 * ========================================================================== */

static void roam_end(void)
{
    s_roaming = false;
    if (s_roam_timer) {
        esp_timer_stop(s_roam_timer);
    }
}

/* The roam did not land. Stop the supplicant trying and say what the P4 would
 * have heard without the roam: the connection is gone. */
static void on_roam_timeout(void *arg)
{
    (void)arg;
    if (!s_roaming) {
        return;
    }
    s_roaming = false;
    ESP_LOGW(TAG, "roam within %.*s never landed", (int)s_ssid_len, (const char *)s_ssid);
    esp_wifi_disconnect();
    set_state(RID_LINK_STA_FAILED, RID_LINK_STA_ERR_OTHER);
}

/* ==========================================================================
 * The bridge.
 * ========================================================================== */

static esp_err_t on_rx(void *buffer, uint16_t len, void *eb)
{
    /* THE BUFFER IS THE DRIVER'S AND MUST BE GIVEN BACK ON EVERY PATH,
     * including the ones where the frame is thrown away. Leaking these stalls
     * the radio a few seconds later with no message that says why. */
    if (buffer && len && len <= RID_LINK_ETH_MAX) {
        /* link_send_waiting(), because this is bulk. A dropped observation is
         * one sighting out of thousands; a dropped Ethernet frame is a TCP
         * retransmission and a visible stall. Twenty milliseconds is far longer
         * than the host takes to drain a batch and far shorter than the stack
         * above will wait. */
        if (!link_send_waiting(RID_LINK_MSG_ETH, buffer, len, 20)) {
            ESP_LOGD(TAG, "dropped a %u byte frame", (unsigned)len);
        }
    }
    if (eb) {
        esp_wifi_internal_free_rx_buffer(eb);
    }
    return ESP_OK;
}

bool sta_tx(const uint8_t *frame, size_t len)
{
    if (!s_running || frame == NULL || len == 0 || len > RID_LINK_ETH_MAX) {
        return false;
    }
    if (s_state != RID_LINK_STA_CONNECTED) {
        return false;
    }
    return esp_wifi_internal_tx(WIFI_IF_STA, (void *)frame, (uint16_t)len) == ESP_OK;
}

/* ==========================================================================
 * Surveying while associated.
 *
 * THE SNIFFER CANNOT DO THIS AND A STATION CAN. One radio: promiscuous capture
 * and an association are exclusive, so the moment somebody joins a network the
 * survey that fills the P4's network list stops dead and the list empties.
 * esp_wifi's own scan is the way out -- it steps off the working channel, listens,
 * and comes back, which is what every phone does behind its Wi-Fi screen.
 *
 * The results are emitted as RID_LINK_MSG_WIFI_OBS, byte for byte the record
 * the sniffer sends, so they land in the same table by the same path and no
 * screen has to know which of the two produced them.
 * ========================================================================== */

static uint8_t auth_of(wifi_auth_mode_t a)
{
    /* esp_wifi's modes to the link's. Only the ones a station scan can report;
     * anything else is WPA2, which is the safe thing to say about a network we
     * are about to ask for a password for. */
    switch (a) {
    case WIFI_AUTH_OPEN:
        return RID_LINK_AUTH_OPEN;
    case WIFI_AUTH_WEP:
        return RID_LINK_AUTH_WEP;
    case WIFI_AUTH_WPA_PSK:
        return RID_LINK_AUTH_WPA_PSK;
    case WIFI_AUTH_WPA2_PSK:
        return RID_LINK_AUTH_WPA2_PSK;
    case WIFI_AUTH_WPA_WPA2_PSK:
        return RID_LINK_AUTH_WPA_WPA2_PSK;
    case WIFI_AUTH_WPA3_PSK:
        return RID_LINK_AUTH_WPA3_PSK;
    case WIFI_AUTH_WPA2_WPA3_PSK:
        return RID_LINK_AUTH_WPA2_WPA3_PSK;
    case WIFI_AUTH_ENTERPRISE:
        return RID_LINK_AUTH_ENTERPRISE;
    case WIFI_AUTH_WAPI_PSK:
        return RID_LINK_AUTH_WAPI_PSK;
    case WIFI_AUTH_OWE:
        return RID_LINK_AUTH_OWE;
    default:
        return RID_LINK_AUTH_WPA2_PSK;
    }
}

/* What the sniffer reads off the beacon's elements, from the driver's record:
 * without the width, every network on the P4's channel graph is 20 MHz wide. */
static void shape_of(const wifi_ap_record_t *a, rid_link_wifi_obs_t *w)
{
    static const uint8_t WIDTH_MHZ[] = {
        [WIFI_BW20] = 20, [WIFI_BW40] = 40, [WIFI_BW80] = 80, [WIFI_BW160] = 160};
    w->width_mhz = (size_t)a->bandwidth < sizeof WIDTH_MHZ ? WIDTH_MHZ[a->bandwidth] : 0;
    w->sec = (uint8_t)a->second; /* the same numbers: none, above, below */
    w->phy = (uint8_t)(a->phy_11b | a->phy_11g << 1 | a->phy_11n << 2 | a->phy_11ax << 3);
}

static void scan_publish(void)
{
    uint16_t n = 0;
    if (esp_wifi_scan_get_ap_num(&n) != ESP_OK || n == 0) {
        return;
    }
    if (n > 24) {
        n = 24;          /* a screen shows a dozen; the rest is noise */
    }

    wifi_ap_record_t *aps = calloc(n, sizeof *aps);
    if (aps == NULL) {
        esp_wifi_clear_ap_list();
        return;
    }
    if (esp_wifi_scan_get_ap_records(&n, aps) != ESP_OK) {
        free(aps);
        return;
    }

    for (uint16_t i = 0; i < n; i++) {
        const wifi_ap_record_t *a = &aps[i];
        rid_link_wifi_obs_t w = {
            .rssi = (int8_t)a->rssi,
            .channel = a->primary,
            .band = (a->primary > 14) ? RID_LINK_BAND_5G : RID_LINK_BAND_2G4,
            .auth = auth_of(a->authmode),
            .ssid_len = (uint8_t)strnlen((const char *)a->ssid, sizeof a->ssid),
        };
        memcpy(w.bssid, a->bssid, 6);
        if (w.ssid_len) {
            memcpy(w.ssid, a->ssid, w.ssid_len);
        }
        w.hidden = (w.ssid_len == 0);
        shape_of(a, &w);

        uint8_t body[RID_LINK_WIFI_OBS_HDR + RID_LINK_SSID_MAX + 8];
        const size_t bn = rid_link_wifi_obs_encode(&w, body, sizeof body);
        /* Queued, not insisted on: a survey result is one of many and the
         * next scan will carry it again. */
        if (bn) {
            link_send_queued(RID_LINK_MSG_WIFI_OBS, body, bn);
        }
    }
    free(aps);
    esp_wifi_clear_ap_list();
    ESP_LOGI(TAG, "scan: %u networks", (unsigned)n);
}

bool sta_scan(void)
{
    if (!s_running || s_scanning) {
        return false;
    }
    /* Non-blocking: the answer arrives as WIFI_EVENT_SCAN_DONE. Blocking here
     * would hold the link's own task for the length of a channel sweep. */
    const wifi_scan_config_t cfg = {.show_hidden = true};
    if (esp_wifi_scan_start(&cfg, false) != ESP_OK) {
        return false;
    }
    s_scanning = true;
    return true;
}

/* ==========================================================================
 * Events.
 * ========================================================================== */

static void on_wifi(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;

    switch (id) {
    case WIFI_EVENT_SCAN_DONE:
        s_scanning = false;
        scan_publish();
        break;

    case WIFI_EVENT_STA_START:
        esp_wifi_get_mac(WIFI_IF_STA, s_mac);
        break;

    case WIFI_EVENT_STA_CONNECTED: {
        const wifi_event_sta_connected_t *e = data;
        if (s_roaming) {
            ESP_LOGI(TAG, "roamed to channel %u", (unsigned)e->channel);
        }
        roam_end();
        s_ssid_len = e->ssid_len > sizeof s_ssid ? (uint8_t)sizeof s_ssid : e->ssid_len;
        memcpy(s_ssid, e->ssid, s_ssid_len);
        esp_wifi_get_mac(WIFI_IF_STA, s_mac);

        /* THE RECEIVE CALLBACK IS REGISTERED HERE, NOT AT START. Before the
         * interface is associated the driver has no station netif to attach it
         * to and answers ESP_ERR_WIFI_IF -- and ignored, that leaves an
         * association with an address and not one packet arriving. */
        const esp_err_t rc = esp_wifi_internal_reg_rxcb(WIFI_IF_STA, on_rx);
        if (rc != ESP_OK) {
            ESP_LOGE(TAG, "no receive path: %d", rc);
        }

        wifi_ap_record_t ap;
        if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
            s_rssi = (int8_t)ap.rssi;
            s_channel = ap.primary;
        } else {
            s_rssi = 0;
            s_channel = 0;
        }
        s_phy = phy_of();
        set_state(RID_LINK_STA_CONNECTED, RID_LINK_STA_ERR_NONE);
        ESP_LOGI(TAG, "associated with %.*s", (int)s_ssid_len, (const char *)s_ssid);
        break;
    }

    case WIFI_EVENT_STA_DISCONNECTED: {
        const wifi_event_sta_disconnected_t *e = data;
        esp_wifi_internal_reg_rxcb(WIFI_IF_STA, NULL);
        /* A ROAM IS NOT A FAILURE. When the access point asks the station to
         * move (802.11v), the supplicant disconnects with reason 12 and joins
         * the AP it was pointed at by itself. Reported as FAILED, the P4 would
         * tear the station down mid-roam; reported as anything but CONNECTED,
         * it would drop the interface and ask DHCP again for an address that
         * is still valid -- same network, same L2. So the state stands, the
         * frames in between are lost (TCP's problem), and the timer turns a
         * roam that never lands into the failure it then is. */
        if (e->reason == WIFI_REASON_BSS_TRANSITION_DISASSOC && s_state == RID_LINK_STA_CONNECTED &&
            s_roam_timer != NULL) {
            s_roaming = true;
            esp_timer_stop(s_roam_timer);
            esp_timer_start_once(s_roam_timer, ROAM_TIMEOUT_US);
            ESP_LOGI(TAG, "roaming within %.*s", (int)s_ssid_len, (const char *)s_ssid);
            break;
        }
        roam_end();
        /* NO AUTOMATIC RETRY ON THIS CHIP. The P4 decides whether to try again
         * -- it is the side that knows whether a person is watching a join
         * screen, whether the network was chosen or remembered, and whether
         * anything else is waiting for the radio. A retry loop here would hold
         * it against all three. */
        set_state(RID_LINK_STA_FAILED, translate(e->reason));
        ESP_LOGW(TAG, "disconnected, reason %u", (unsigned)e->reason);
        break;
    }

    default:
        break;
    }
}

/* ==========================================================================
 * Bring-up.
 * ========================================================================== */

bool sta_start(void)
{
    if (s_running) {
        return true;
    }

    /* Same reason wifi_sniff_start() does this: esp_wifi posts events whether
     * or not anyone listens, and without a loop every post fails noisily. Here
     * we actually consume them. ESP_ERR_INVALID_STATE means it already exists. */
    esp_event_loop_create_default();
    esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi, NULL, NULL);

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    esp_err_t rc = esp_wifi_init(&cfg);
    if (rc != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_init: %d", rc);
        return false;
    }

    /* RAM, NOT NVS -- and here it is a correctness point rather than tidiness.
     * With NVS storage esp_wifi remembers the last network and reconnects to it
     * by itself the next time the station starts, which on this device would
     * be a radio joining a network nobody asked it to join. The P4 keeps the
     * credentials; this chip is told them one attempt at a time. */
    esp_wifi_set_storage(WIFI_STORAGE_RAM);

    rc = esp_wifi_set_mode(WIFI_MODE_STA);
    if (rc != ESP_OK) {
        ESP_LOGE(TAG, "set_mode: %d", rc);
        esp_wifi_deinit();
        return false;
    }

    rc = esp_wifi_start();
    if (rc != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_start: %d", rc);
        esp_wifi_deinit();
        return false;
    }

    /* NO MODEM SLEEP. esp_wifi starts a station in WIFI_PS_MIN_MODEM, which
     * dozes between beacons and leaves the access point to hold whatever
     * arrives meanwhile -- up to a DTIM period per round trip, per IDF's own
     * Wi-Fi guide. Over a LAN the stream keeps the radio awake and it barely
     * shows; over the internet, where each round trip is long enough to fall
     * asleep in, it is the difference between a download and a stall.
     *
     * MEASURED on V1, the vendor table (standards-oui.ieee.org,
     * 3.8 MB) with the station buffers in sdkconfig.defaults:
     *     MIN_MODEM  66, 285, 1, 9 KB/s -- two of four runs stalled for good
     *     NONE       179, 158, 196, 120 KB/s
     *     the cable  145, 233 KB/s over the same path
     * Before either change it ran at 3-7 KB/s.
     *
     * The cost is the radio's idle current while associated, and only then:
     * the station exists only while the P4 has Wi-Fi switched on. With the BLE
     * ear on, coexistence still sleeps the Wi-Fi side in BLE's slots. */
    rc = esp_wifi_set_ps(WIFI_PS_NONE);
    if (rc != ESP_OK) {
        ESP_LOGW(TAG, "set_ps(NONE): %d", rc);
    }

    if (s_roam_timer == NULL) {
        const esp_timer_create_args_t targs = {
            .callback = on_roam_timeout,
            .name = "sta_roam",
        };
        rc = esp_timer_create(&targs, &s_roam_timer);
        if (rc != ESP_OK) {
            ESP_LOGW(TAG, "roam timer: %d", rc);
        }
    }

    esp_wifi_get_mac(WIFI_IF_STA, s_mac);
    s_running = true;
    s_state = RID_LINK_STA_DOWN;
    s_reason = RID_LINK_STA_ERR_NONE;
    publish();
    ESP_LOGI(TAG, "station up, %02x:%02x:%02x:%02x:%02x:%02x", s_mac[0], s_mac[1], s_mac[2], s_mac[3],
        s_mac[4], s_mac[5]);
    return true;
}

void sta_stop(void)
{
    if (!s_running) {
        return;
    }
    s_running = false;
    roam_end();
    esp_wifi_internal_reg_rxcb(WIFI_IF_STA, NULL);
    esp_wifi_disconnect();
    esp_wifi_stop();
    esp_wifi_deinit();
    esp_event_handler_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi);
    s_ssid_len = 0;
    s_rssi = 0;
    set_state(RID_LINK_STA_DOWN, RID_LINK_STA_ERR_NONE);
}

bool sta_running(void)
{
    return s_running;
}

/* Arm the EAP client for one join, or disarm it.
 *
 * DISARMED FOR EVERY PERSONAL JOIN, not only armed for Enterprise ones: the
 * supplicant keeps its EAP state across connects, and a network joined after
 * an Enterprise one would otherwise try 802.1X on a PSK access point.
 *
 * NO CA CERTIFICATE. The P4 has nowhere to ask for one yet, so the server's
 * certificate is not checked -- the same as an Android phone told "do not
 * validate". It is what the join form's note says out loud. */
static bool eap_arm(const uint8_t *ident, size_t ident_len, const uint8_t *user, size_t user_len,
    const uint8_t *pass, size_t pass_len)
{
    if (user_len == 0) {
        esp_wifi_sta_enterprise_disable();
        return true;
    }
    /* An outer identity is optional; a server that wants one and was given
     * none is answered with the username, which is what every supplicant
     * does. */
    if (ident_len == 0) {
        ident = user;
        ident_len = user_len;
    }

    esp_err_t rc = esp_eap_client_set_identity(ident, (int)ident_len);
    if (rc == ESP_OK) {
        rc = esp_eap_client_set_username(user, (int)user_len);
    }
    if (rc == ESP_OK) {
        if (pass_len) {
            rc = esp_eap_client_set_password(pass, (int)pass_len);
        } else {
            esp_eap_client_clear_password();
        }
    }
    if (rc == ESP_OK) {
        rc = esp_wifi_sta_enterprise_enable();
    }
    if (rc != ESP_OK) {
        ESP_LOGE(TAG, "enterprise: %d", rc);
        esp_wifi_sta_enterprise_disable();
        return false;
    }
    return true;
}

bool sta_connect(const uint8_t *ssid, size_t ssid_len, const uint8_t *pass, size_t pass_len,
    const uint8_t *ident, size_t ident_len, const uint8_t *user, size_t user_len)
{
    if (!s_running || ssid == NULL || ssid_len == 0 || ssid_len > 32) {
        return false;
    }
    if (pass_len > RID_LINK_STA_PASS_MAX) {
        return false;
    }
    if (ident_len > RID_LINK_STA_IDENT_MAX || user_len > RID_LINK_STA_IDENT_MAX) {
        return false;
    }
    const bool eap = user_len > 0;

    wifi_config_t cfg = {0};
    memcpy(cfg.sta.ssid, ssid, ssid_len);
    /* The EAP password belongs to the supplicant, not to the 4-way handshake,
     * so an Enterprise join leaves the station's own key empty. */
    if (pass_len && !eap) {
        memcpy(cfg.sta.password, pass, pass_len);
    }

    /* WPA2 AND ANYTHING BETTER. The default threshold is OPEN, which will
     * happily associate with an unencrypted network of the same name -- an
     * evil-twin handed the device for free. WPA3 and transition-mode networks
     * still match, because the threshold is a floor. An Enterprise join
     * floors at WPA2-Enterprise, so a PSK network of the same name is never
     * offered these credentials. */
    cfg.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
    if (pass_len == 0) {
        cfg.sta.threshold.authmode = WIFI_AUTH_OPEN;
    }
    if (eap) {
        cfg.sta.threshold.authmode = WIFI_AUTH_WPA2_ENTERPRISE;
    }
    cfg.sta.pmf_cfg.capable = true;
    /* WPA3-PERSONAL: SAE needs PMF (capable is enough; a WPA3-only network
     * requires it and gets it), and both ways of deriving the SAE password
     * element. Hunt-and-peck is what most WPA3 routers use; hash-to-element is
     * what an AP in "H2E only" mode -- and every 6 GHz one -- accepts. The
     * zeroed config means UNSPECIFIED, so it is said here. */
    cfg.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
    /* ROAMING WITHIN THE NETWORK (sdkconfig.defaults): answer the AP's radio
     * measurements (11k), follow its steering to a better AP (11v), say so in
     * the way MBO access points look for, and move with a Fast BSS Transition
     * where the network offers one (11r). Each is a no-op on an AP that does
     * not offer it. NO BSSID IS PINNED, and none may be: BTM clears a pinned
     * one, and a station that must roam cannot hold to one AP. The roam
     * itself is the supplicant's; on_wifi() keeps it from reading as a lost
     * connection. */
    cfg.sta.rm_enabled = 1;
    cfg.sta.btm_enabled = 1;
    cfg.sta.mbo_enabled = 1;
    cfg.sta.ft_enabled = 1;

    roam_end();
    if (!eap_arm(ident, ident_len, user, user_len, pass, pass_len)) {
        return false;
    }

    esp_err_t rc = esp_wifi_set_config(WIFI_IF_STA, &cfg);
    if (rc != ESP_OK) {
        ESP_LOGE(TAG, "set_config: %d", rc);
        return false;
    }

    s_ssid_len = (uint8_t)ssid_len;
    memcpy(s_ssid, ssid, ssid_len);
    set_state(RID_LINK_STA_ASSOCIATING, RID_LINK_STA_ERR_NONE);
    if (eap) {
        ESP_LOGI(TAG, "joining %.*s as Enterprise", (int)ssid_len, (const char *)ssid);
    }

    rc = esp_wifi_connect();
    if (rc != ESP_OK) {
        ESP_LOGE(TAG, "connect: %d", rc);
        set_state(RID_LINK_STA_FAILED, RID_LINK_STA_ERR_OTHER);
        return false;
    }
    return true;
}

void sta_disconnect(void)
{
    if (!s_running) {
        return;
    }
    roam_end();
    esp_wifi_internal_reg_rxcb(WIFI_IF_STA, NULL);
    esp_wifi_disconnect();
    s_ssid_len = 0;
    s_rssi = 0;
    s_phy = s_channel = 0;
    s_scanning = false;
    /* DOWN, not FAILED: this was asked for. The join screen tells those two
     * apart and shows an error for one of them. */
    set_state(RID_LINK_STA_DOWN, RID_LINK_STA_ERR_NONE);
}
