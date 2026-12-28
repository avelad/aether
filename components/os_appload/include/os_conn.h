/*
 * os_conn — a TCP connection, encrypted or not, that needs no task.
 *
 * For a protocol of one's own from an lv_timer: the firmware's task finds the
 * name, connects, shakes hands and moves the bytes, and no call here waits
 * except os_conn_wait(). The SDK's MQTT library stands on it. With a task of
 * the app's, the C library's sockets and os_tls.h do the same.
 *
 *     os_conn_cfg_t c = {.size = sizeof c, .host = "example.org", .port = 6697, .secure = true};
 *     os_conn_t *n = os_conn_open(&c);
 *     os_conn_write(n, "hello\r\n", 7);            goes once connected
 *     ...                                         in an lv_timer:
 *     while ((got = os_conn_read(n, buf, sizeof buf)) > 0) { ... }
 *     if (got == 0 || errno != EWOULDBLOCK) { os_conn_close(n); }
 *
 * The manifest names "internet" or "lan", as for sockets (os_net.h). Its limits
 * are shared with os_request.h: OS_REQUEST_OPEN exist, OS_REQUEST_AT_ONCE are
 * connected.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "os_tls.h"

#ifdef __cplusplus
extern "C" {
#endif

#define OS_CONN_QUEUE (64 * 1024) /* bytes that may wait to be sent */

typedef struct os_conn os_conn_t;

typedef enum {
    OS_CONN_CONNECTING = 0,
    OS_CONN_OPEN,
    OS_CONN_CLOSED,    /* by the other end; what it sent can still be read */
    OS_CONN_E_OFFLINE, /* no network */
    OS_CONN_E_DENIED,  /* the manifest does not cover that address */
    OS_CONN_E_CONNECT, /* no such name, or nobody answers there */
    OS_CONN_E_CERT,    /* somebody answers, but not who was asked for */
    OS_CONN_E_CUT,
    OS_CONN_E_MEMORY,
} os_conn_state_t;

typedef struct {
    uint32_t size;           /* set to sizeof(os_conn_cfg_t) */
    const char *host;        /* a name or an address */
    uint16_t port;
    bool secure;             /* TLS, */
    const os_tls_cfg_t *tls; /*   with os_tls.h's `ca_pem`, `pin`, `cert_pem`,
                              *   `server_name` and `alpn` (8 at most); NULL = a
                              *   public server */
    int timeout_ms;          /* to connect; 0 = 15 s */
} os_conn_cfg_t;

/* Starts connecting. Everything in `cfg` is copied. NULL, with the reason on
 * the console, when something in it is not valid or there is no memory. */
os_conn_t *os_conn_open(const os_conn_cfg_t *cfg);

os_conn_state_t os_conn_state(os_conn_t *n);
/* Bytes that wait to be sent. */
size_t os_conn_unsent(os_conn_t *n);

/* Takes what has come: the count; 0 when the other end has closed and all of it
 * was read; or -1 with errno, EWOULDBLOCK when there is nothing yet. The other
 * end is held back while 16 KB wait here. */
int os_conn_read(os_conn_t *n, void *buf, size_t len);

/* Queues all of it (true) or none: false with errno EWOULDBLOCK when it would
 * be more than OS_CONN_QUEUE, and ENOTCONN when the connection is over. */
bool os_conn_write(os_conn_t *n, const void *data, size_t len);

/* In a task of the app's: waits until there is something to read or the
 * connection is over (true), or until `ms` have gone (false; -1 waits for as
 * long as it takes). On the LVGL task it only looks. */
bool os_conn_wait(os_conn_t *n, int ms);

/* Lets it go: what was queued is still sent, for up to 2 s. */
void os_conn_close(os_conn_t *n);

#ifdef __cplusplus
}
#endif
