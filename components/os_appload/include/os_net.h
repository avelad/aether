/*
 * os_net — the network, for an app from the card.
 *
 * SOCKETS are the C library's: include <sys/socket.h>, <netinet/in.h>,
 * <arpa/inet.h>, <netdb.h>, <sys/poll.h>, <fcntl.h> and use them as on any system:
 * TCP and UDP, client and server, multicast, raw ICMP, IPv4 and IPv6. Up to 16
 * at a time. os_tls.h encrypts one. This header adds what sockets do not say.
 *
 * THE MANIFEST names what the app does, in `requires` or in `uses`, and the
 * Store tells the person before the app is installed:
 *
 *     "internet"  public addresses
 *     "lan"       the local network: private, link-local, multicast and
 *                 broadcast addresses, and binding a UDP port
 *     "server"    listen(): others may connect to the app
 *
 * A call the manifest does not cover fails with EACCES and says so on the
 * console.
 *
 * WAITING. In a task of the app's, calls block as they do anywhere, with
 * SO_RCVTIMEO, SO_SNDTIMEO and O_NONBLOCK. On the LVGL task none of them ever
 * waits: what would block fails with EWOULDBLOCK, connect() with EINPROGRESS,
 * poll() and select() only look, and getaddrinfo() of a name fails.
 *
 * WHEN THE APP CLOSES, whatever its tasks were waiting for returns with
 * ECONNABORTED (getaddrinfo() fails and leaves it in errno), the tasks end and
 * the sockets close. Nothing stays connected in the background.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    OS_NET_NONE = 0,
    OS_NET_WIFI,
    OS_NET_WIRED, /* Ethernet, on the board or over USB */
} os_net_kind_t;

typedef struct {
    uint32_t size; /* set to sizeof(os_net_status_t) before the call */
    os_net_kind_t kind; /* OS_NET_NONE: no address, nobody can be reached */
    int8_t rssi;        /* dBm; Wi-Fi only */
    char ip[16];        /* the rest is "" unless the manifest names "lan" or "server" */
    char gateway[16];
    char netmask[16];
    char dns[16];
    char ssid[33];
} os_net_status_t;

/* What the device is connected to; true when it is. Cheap: ask from an
 * lv_timer. */
bool os_net_status(os_net_status_t *out);

/* --- ping --------------------------------------------------------------------
 *
 *     os_net_ping_start("example.org", 4, 1000);
 *     ...                                         in an lv_timer:
 *     os_net_ping_t p = {.size = sizeof p};
 *     os_net_ping_get(&p);
 *
 * The firmware sends the echoes from a task of its own; the app needs none. */

typedef enum {
    OS_NET_PING_IDLE = 0,
    OS_NET_PING_BUSY,
    OS_NET_PING_DONE,
    OS_NET_PING_E_OFFLINE, /* no network */
    OS_NET_PING_E_NAME,    /* the name has no address */
    OS_NET_PING_E_DENIED,  /* the manifest does not cover that address */
    OS_NET_PING_E_FAILED,  /* no memory, or no socket */
} os_net_ping_state_t;

typedef struct {
    uint32_t size; /* set to sizeof(os_net_ping_t) before the call */
    os_net_ping_state_t state;
    char ip[16];        /* who is asked, once the name is known */
    uint16_t sent;
    uint16_t received;
    int32_t last_us;    /* the last echo's round trip; -1: it did not come back */
    int32_t min_us, avg_us, max_us; /* of those received; -1: none yet */
} os_net_ping_t;

#define OS_NET_PING_MAX 1000 /* the largest `count` */

/* Sends `count` echoes, one every `interval_ms` (200 or more), and forgets the
 * last result. False when the manifest names no network, an argument is out of
 * range or there is no memory. IPv4. */
bool os_net_ping_start(const char *host, uint16_t count, uint32_t interval_ms);
bool os_net_ping_get(os_net_ping_t *out); /* true while there is a result to read */
void os_net_ping_stop(void);

#ifdef __cplusplus
}
#endif
