/*
 * os_lan — who is on the local network, and how it is reached, for an app from
 * the card.
 *
 * Devices, the services they announce (mDNS and SSDP), the way to an address
 * hop by hop, and which ports answer. Each runs in the firmware's own task: the
 * app starts it and reads what there is so far from an lv_timer.
 *
 *     os_lan_start(OS_LAN_DEVICES, NULL);
 *     ...
 *     os_lan_info_t i = {.size = sizeof i};
 *     os_lan_info(OS_LAN_DEVICES, &i);
 *     for (int k = 0; k < i.count; k++) {
 *         os_lan_device_t d = {.size = sizeof d};
 *         if (os_lan_device(k, &d)) { ... }
 *     }
 *
 * The manifest names "lan"; OS_LAN_ROUTE to a public address needs "internet".
 * Look only at networks whose owner agrees: many report a scan as an attack.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    OS_LAN_DEVICES = 0, /* everybody on the network: up to 128, about a minute */
    OS_LAN_SERVICES,    /* what they announce: up to 64 */
    OS_LAN_ROUTE,       /* the hops to `target`: up to 20 */
} os_lan_job_t;

typedef enum {
    OS_LAN_IDLE = 0,
    OS_LAN_BUSY,
    OS_LAN_DONE,
    OS_LAN_E_OFFLINE,
    OS_LAN_E_DENIED, /* the manifest does not cover it */
    OS_LAN_E_NAME,   /* `target` has no address */
    OS_LAN_E_FAILED,
} os_lan_state_t;

/* Starts one, and forgets its last result; the three may run at once. `target`
 * is a name or an address, NULL for the first two. False when it is running
 * already, there is no network or the manifest does not cover it. */
bool os_lan_start(os_lan_job_t job, const char *target);
void os_lan_stop(os_lan_job_t job);

typedef struct {
    uint32_t size; /* set to sizeof(os_lan_info_t) before the call */
    os_lan_state_t state;
    int count;     /* found so far */
    int done, of;  /* the progress; `of` is 0 when it is not known */
    char ip[16];   /* the target's address, once known */
} os_lan_info_t;
os_lan_state_t os_lan_info(os_lan_job_t job, os_lan_info_t *out);

typedef struct {
    uint32_t size;       /* set to sizeof(os_lan_device_t) before the call */
    char ip[16];
    char name[64];       /* "" when nobody knows it, as every text here */
    char vendor[48];     /* who made its network card */
    char maker[64];      /* what it says of itself */
    char model[64];
    uint8_t mac[6];      /* zeros when it is not known */
    int16_t rtt_ms;      /* -1: it did not answer to a ping */
    bool self, gateway;
} os_lan_device_t;
bool os_lan_device(int index, os_lan_device_t *out);

typedef struct {
    uint32_t size;  /* set to sizeof(os_lan_service_t) before the call */
    char name[64];
    char type[128]; /* "_http._tcp", or an SSDP type */
    char host[64];
    char ip[16];
    uint16_t port;
} os_lan_service_t;
bool os_lan_service(int index, os_lan_service_t *out);

typedef struct {
    uint32_t size;  /* set to sizeof(os_lan_hop_t) before the call */
    char ip[16];    /* "": it kept silent */
    int16_t rtt_ms; /* -1 then */
} os_lan_hop_t;
bool os_lan_hop(int index, os_lan_hop_t *out);

/* --- ports ---------------------------------------------------------------------- */

#define OS_LAN_PORTS_MAX 1024 /* in one go */

typedef enum {
    OS_LAN_PORT_WAITING = 0,
    OS_LAN_PORT_OPEN,   /* somebody answers */
    OS_LAN_PORT_CLOSED, /* the machine says no */
    OS_LAN_PORT_SILENT, /* nothing in a second: a firewall, or no machine */
} os_lan_port_t;

/* Tries to connect to `n` ports of `host`, four at a time, and hangs up at once.
 * One run at a time: this drops the one before. */
bool os_lan_ports_start(const char *host, const uint16_t *ports, int n);
/* `count` in `out` is how many are open. */
os_lan_state_t os_lan_ports_info(os_lan_info_t *out);
os_lan_port_t os_lan_port(int index); /* of the `index`-th given */
void os_lan_ports_stop(void);

/* --- being found ------------------------------------------------------------------ */

/* Announces by mDNS that this device has `name` at `port`, so that others list
 * it: `type` is "_http._tcp" for a web page. For a server of the app's
 * (os_server.h, or listen()); the manifest names "server". One at a time, until
 * the app closes. The device then answers to "aether-XXXX.local", which
 * os_lan_announced() gives, or "" while it is not announced yet. */
bool os_lan_announce(const char *name, const char *type, uint16_t port);
const char *os_lan_announced(void);
void os_lan_withdraw(void);

#ifdef __cplusplus
}
#endif
