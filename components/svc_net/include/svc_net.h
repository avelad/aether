/*
 * svc_net — the device's IP connection, whichever way it arrives.
 *
 * TWO BACKENDS, ONE STATUS. Wired Ethernet (IP101 over RMII, base board only)
 * and Wi-Fi through the co-processor. They are mutually exclusive in practice
 * and completely different in cost, so the screens need to know which one is up
 * — but everything downstream of them (SNTP, map tiles, whatever comes later)
 * only wants to know whether there is an address.
 *
 * WHY THE TWO ARE NOT INTERCHANGEABLE, and why the UI says so:
 *
 *   Ethernet costs NOTHING. It never touches the co-processor, so time, tiles
 *   and updates arrive with every radio doing exactly what it was doing.
 *
 *   Wi-Fi costs the SURVEY. Associating holds one channel and the C6's Wi-Fi
 *   capture hops (ARCHITECTURE §8.1), so joining a network stops that ear and
 *   disconnecting brings it back. Bluetooth is a separate stack and keeps
 *   running throughout.
 *
 * THE SEAM. `net_wifi_ops` has the same shape as mesh_phy: the simulator fills
 * it to drive the screens, net_hosted.c fills it on the device. Nothing above
 * here knows which.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    NET_BACKEND_NONE = 0,
    NET_BACKEND_ETH,
    NET_BACKEND_WIFI,
} net_backend_t;

#define NET_SSID_MAX  33          /* 32 octets and a terminator */
#define NET_PASS_MAX  64          /* WPA2 allows 63 characters   */
/* An Enterprise identity or username. The link carries up to 127 bytes, as
 * esp_eap_client accepts; this is what the form and the store keep. */
#define NET_IDENT_MAX 64

/* THE NEGOTIATED PHY MODE, AND DELIBERATELY NOT A BIT RATE.
 *
 * esp_wifi answers with the mode and nothing else. The number a phone shows
 * beside a network is the rate of its last frame, which comes from the MCS and
 * changes several times a second, and IDF does not expose a station's MCS. So
 * the screen names the mode and neither of us invents a speed.
 *
 * The values match rid_link_sta_phy_t and net_hosted.c static-asserts that they
 * do -- the same arrangement svc_gatt uses, so the two enums cannot drift while
 * keeping this header free of the link's. */
typedef enum {
    NET_PHY_NONE = 0,
    NET_PHY_LR   = 1,
    NET_PHY_11B  = 2,
    NET_PHY_11G  = 3,
    NET_PHY_11A  = 4,
    NET_PHY_HT20 = 5,
    NET_PHY_HT40 = 6,
    NET_PHY_HE20 = 7,
    NET_PHY_VHT20 = 8,
} net_phy_t;

typedef struct {
    bool          connected;
    net_backend_t backend;        /* which one produced the address */
    char          ip[16];
    char          gw[16];         /* the router */
    char          netmask[16];
    char          dns[16];
    char          ssid[NET_SSID_MAX];   /* empty unless backend is WIFI */

    /* Ethernet only. What the PHY actually settled on with the switch, which is
     * the one link figure on this device that IS a real negotiated rate. */
    uint16_t      speed_mbps;     /* 10 or 100; zero when the link is down */
    bool          full_duplex;

    /* Wi-Fi only. */
    int8_t        rssi;
    uint8_t       channel;
    uint8_t       phy;            /* net_phy_t */
} net_status_t;

bool svc_net_start(void);      /* init Ethernet; false if unavailable */
bool svc_net_available(void);  /* the wired driver installed OK */

/* THE MERGED ANSWER, and the merge is "the cable wins".
 *
 * Everything downstream -- SNTP, tiles, the vendor tables -- only wants to know
 * whether there is an address. When both transports have one it says Ethernet,
 * because that is the steadier of the two: a cable shares its medium with
 * nothing, while the radio shares an antenna with everything else.
 * The routing agrees rather than being told separately: net_hosted gives its
 * interface a worse route_prio than the wired one. */
void svc_net_get(net_status_t *out);

/* --- the two transports, separately -------------------------------------
 *
 * For the screens, which show both at once and have to say which is carrying
 * the traffic. svc_net_get() above cannot answer that: it is the merge. */
bool svc_net_eth_status(net_status_t *out);   /* false when the driver is off */

/* Switch the wired driver itself off, not just its route. With it off there is
 * no PHY, no DHCP and no address -- which is the honest meaning of an Ethernet
 * toggle, and the only one that saves anything. Remembered across a reboot. */
void svc_net_eth_enable(bool on);
bool svc_net_eth_enabled(void);

/* The wired interface itself, or NULL when there is none. Only net_hosted wants
 * it, and only to decide which of the two carries the default route -- see
 * route_arbitrate() there for why esp_netif cannot decide that on its own. */
struct esp_netif_obj;
struct esp_netif_obj *svc_net_eth_netif(void);

/* The device name as a DHCP hostname: lower-case letters, digits and '-',
 * spaces turned into '-', the rest dropped. Empty when nothing survives. Both
 * interfaces ask, so the device is called the same thing on either. */
void svc_net_hostname(char *out, size_t cap);

/* --- Wi-Fi ---------------------------------------------------------------
 *
 * Joining is a state machine because §3.2 of WIFI says a spinner is
 * not good enough: three of the eight failures are only tellable apart by HOW
 * FAR it got, and a screen that cannot say which one produces the useless
 * "could not connect". So the phase is published, not hidden. */
typedef enum {
    NET_JOIN_IDLE = 0,
    NET_JOIN_SWITCHING,     /* asking the co-processor to leave sniffer mode */
    NET_JOIN_ASSOCIATING,   /* talking to the access point */
    NET_JOIN_GETTING_IP,    /* associated; waiting on DHCP */
    NET_JOIN_DONE,
    NET_JOIN_FAILED,
} net_join_state_t;

/* Every failure §3.3 enumerates, because each one has a different answer and
 * "could not connect" has none. */
typedef enum {
    NET_ERR_NONE = 0,
    NET_ERR_BAD_PASSWORD,   /* retype it — and the field KEEPS what was typed */
    NET_ERR_NOT_FOUND,      /* out of range. Do NOT ask for the password again */
    NET_ERR_NO_ADDRESS,     /* associated, no DHCP: the password was right */
    /* The ONLY thing this device genuinely cannot join, besides the
     * Enterprise 192-bit suite the co-processor image leaves out. WPA2,
     * WPA3-Personal (SAE, with H2E and SAE-PK), WPA2/WPA3 transition, OWE,
     * WPA2/WPA3-Enterprise and PMF are built in (coproc/firmware/
     * sdkconfig.defaults), so there is no "unsupported security" failure, and
     * a transition-mode network joins with WPA3. */
    NET_ERR_CAPTIVE,        /* wants a browser sign-in, and we have no browser */
    NET_ERR_AIRPLANE,
    NET_ERR_COPROC,         /* the ugly one: must return to sniffer mode */
    NET_ERR_OTHER,
} net_err_t;

typedef struct {
    net_join_state_t state;
    net_err_t        err;
    char             ssid[NET_SSID_MAX];
} net_join_t;

/* What a backend has to provide. Filled by the simulator today and by the
 * co-processor link when it exists.
 *
 * `begin` starts a join and returns false only if it could not be started at
 * all; everything else is reported through `poll`, because a join takes seconds
 * and the UI must not block.
 *
 * `identity` and `username` are never NULL. A non-empty `username` makes the
 * join WPA2/WPA3-Enterprise (PEAP or TTLS, the inner method MSCHAPv2), with
 * `password` as the EAP password and `identity` as the outer identity -- the
 * username stands in when no identity was given. Empty, it is a personal or
 * open network and `password` is the pre-shared key. */
typedef struct {
    bool (*begin)(const char *ssid, const char *password,
                  const char *identity, const char *username);
    void (*poll)(net_join_t *out, net_status_t *status);
    void (*disconnect)(void);
    bool (*available)(void);
} net_wifi_ops_t;

void svc_net_set_wifi_ops(const net_wifi_ops_t *ops);

/* Install the co-processor backend. Called once at startup on the device; the
 * simulator installs its own instead, which is the whole reason the seam above
 * is a struct of function pointers and not a call into this file. */
void net_hosted_install(void);

/* True when a Wi-Fi backend is present at all. False here means the screens say
 * "not built yet" rather than offering a button that does nothing. */
bool svc_net_wifi_available(void);

/* Start joining. Returns false if there is no backend, or a join is already in
 * flight — only one at a time, because two would fight over one radio.
 *
 * THE PASSWORD IS NOT KEPT HERE — see net_creds, which stores it, in PLAIN
 * TEXT, with the debt written down. This function only hands it to the backend
 * for one attempt. */
bool svc_net_wifi_join(const char *ssid, const char *password);

/* The same, for a network that may be Enterprise: see net_wifi_ops_t for what
 * `identity` and `username` mean. NULL or empty for both is
 * svc_net_wifi_join(). */
bool svc_net_wifi_join_eap(const char *ssid, const char *password,
                           const char *identity, const char *username);

/* Where the join has got to. Safe to call every tick; it is what drives the
 * progress screen. */
void svc_net_wifi_join_state(net_join_t *out);

/* Drop the Wi-Fi connection. The co-processor goes back to listening the way
 * the toggles ask — decision 3. */
void svc_net_wifi_disconnect(void);

/* Poll the backend. Called from the UI tick; a no-op with no backend. */
void svc_net_poll(void);

/* --- rejoining a network nobody was asked about --------------------------
 *
 * Called when the Wi-Fi toggle goes ON, and at no other time. Tries the saved
 * networks that were marked for it, most recently saved first, and stops at the
 * first one that associates.
 *
 * WHY THE TOGGLE AND NOT BOOT, NOT PROXIMITY, NOT A TIMER. Joining a network
 * is a decision. The person who moves that switch is the one making it, at the
 * moment they make it — so there is no path by which this device ends up on a
 * network behind somebody's back.
 *
 * Networks are tried in turn only while the failure is "not in range". A wrong
 * password stops the sequence: the next network is not a better guess, and
 * quietly moving on would leave a device joined to somewhere unexpected.
 *
 * Does nothing when no network is marked, when one is already connected, or
 * when a join is in flight. Safe to call more than once. */
void svc_net_wifi_autojoin(void);

/* Ask the radio to survey the air. Only means anything while ASSOCIATED: the
 * co-processor runs one radio, so joining a network stops the promiscuous
 * survey that fills the network list, and a station scan is the only way to
 * keep listing what else is around. Results arrive through the ordinary
 * observation path and land in svc_scan's tables.
 *
 * Cheap to call and safe to call often -- it is ignored while one is already
 * running -- but it does take the radio off its working channel for a moment,
 * so ask when somebody is looking at a list, not on a timer nobody asked for. */
void svc_net_wifi_scan(void);

/* True while svc_net_wifi_autojoin() is still working through the list. The
 * join screen uses it to say "connecting automatically" rather than showing a
 * join nobody on that screen started. */
bool svc_net_wifi_autojoining(void);

/* What the Wi-Fi backend has, if anything. Used by the wired half's
 * svc_net_get() to merge the two into one answer — see svc_net_wifi.c. */
bool svc_net_wifi_status(net_status_t *out);

#ifdef __cplusplus
}
#endif
