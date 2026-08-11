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
 *   and updates arrive with the Remote ID receiver still listening.
 *
 *   Wi-Fi costs REMOTE ID. The C6 runs the sniffer or esp-hosted, never both
 *   (ARCHITECTURE §8.1), so joining a network switches the aircraft receiver
 *   off. Disconnecting brings it back — that is what makes the trade
 *   acceptable, and the warning before the password says so.
 *
 * THE WI-FI HALF HAS NO RADIO BEHIND IT YET. The co-processor firmware and
 * rid_link do not exist, so `net_wifi_ops` is a seam in the same shape as
 * mesh_phy: the simulator fills it to drive the screens, the C6 fills it when
 * it lands, and nothing above here changes when that happens.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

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

typedef struct {
    bool          connected;
    net_backend_t backend;        /* which one produced the address */
    char          ip[16];
    char          gw[16];
    char          netmask[16];
    char          ssid[NET_SSID_MAX];   /* empty unless backend is WIFI */
} net_status_t;

bool svc_net_start(void);      /* init Ethernet; false if unavailable */
bool svc_net_available(void);  /* the wired driver installed OK */
void svc_net_get(net_status_t *out);

/* --- Wi-Fi ---------------------------------------------------------------
 *
 * Joining is a state machine because §3.2 of PHASE5-WIFI-JOIN says a spinner is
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
    /* The ONLY thing this device genuinely cannot join. Everything else the
     * C5 and C6 advertise — WPA2, WPA3-Personal (SAE), WPA2/WPA3 transition,
     * OWE, WPA3-Enterprise, PMF, SAE-PK, H2E — is supported, so there is no
     * "unsupported security" failure any more. There used to be a WPA3 one,
     * which was wrong: CONFIG_ESP_WIFI_ENABLE_WPA3_SAE is on by default on
     * both chips and transition-mode networks pick WPA3 automatically. */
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
 * and the UI must not block. */
typedef struct {
    bool (*begin)(const char *ssid, const char *password);
    void (*poll)(net_join_t *out, net_status_t *status);
    void (*disconnect)(void);
    bool (*available)(void);
} net_wifi_ops_t;

void svc_net_set_wifi_ops(const net_wifi_ops_t *ops);

/* True when a Wi-Fi backend is present at all. False here means the screens say
 * "not built yet" rather than offering a button that does nothing. */
bool svc_net_wifi_available(void);

/* Start joining. Returns false if there is no backend, or a join is already in
 * flight — only one at a time, because two would fight over one radio.
 *
 * THE PASSWORD IS NOT STORED. PHASE5-WIFI-JOIN §1.1 made encrypted NVS the
 * prerequisite for keeping one, and that is deliberately not built (see
 * ARCHITECTURE §7.8: both key-protection schemes burn eFuses and need a board).
 * So the password is used and forgotten, and the join screen says so rather
 * than letting somebody assume it was saved. */
bool svc_net_wifi_join(const char *ssid, const char *password);

/* Where the join has got to. Safe to call every tick; it is what drives the
 * progress screen. */
void svc_net_wifi_join_state(net_join_t *out);

/* Drop the Wi-Fi connection. Remote ID comes back — decision 3, and the promise
 * the pre-password warning makes. */
void svc_net_wifi_disconnect(void);

/* Poll the backend. Called from the UI tick; a no-op with no backend. */
void svc_net_poll(void);

/* What the Wi-Fi backend has, if anything. Used by the wired half's
 * svc_net_get() to merge the two into one answer — see svc_net_wifi.c. */
bool svc_net_wifi_status(net_status_t *out);

#ifdef __cplusplus
}
#endif
