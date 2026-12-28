/*
 * os_ws — a WebSocket: messages both ways over one connection, for an app from
 * the card.
 *
 *     os_ws_cfg_t c = {.size = sizeof c, .url = "wss://example.org/live"};
 *     os_ws_t *w = os_ws_open(&c);
 *     os_ws_send_text(w, "hello");                it goes once connected
 *     ...                                         in an lv_timer:
 *     os_ws_msg_t m = {.size = sizeof m};
 *     while (os_ws_next(w, &m)) {                 m.data, m.len, m.text
 *     }
 *     if (os_ws_info(w, NULL) >= OS_WS_CLOSED) {  over: close it, and open
 *         os_ws_close(w);                         another after a while
 *     }
 *
 * Who does the work, what the manifest must name, how many there may be and
 * whose task it is are as in os_request.h: none of these calls waits except
 * os_ws_wait(). Pings are answered and sent by the firmware, so a connection
 * that died is noticed.
 *
 * It does not connect again by itself. An app that does should wait longer
 * after each failure, from a second to a few minutes: every board with the app
 * does the same when a server restarts.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "os_tls.h"

#ifdef __cplusplus
extern "C" {
#endif

#define OS_WS_MAX (1u << 20) /* the largest `max`, and the most that may wait to be sent */

typedef struct os_ws os_ws_t;

typedef enum {
    OS_WS_CONNECTING = 0,
    OS_WS_OPEN,
    /* From here on it is over. Messages that came before may still be read. */
    OS_WS_CLOSED,     /* the server said goodbye: `code` and `reason` */
    OS_WS_E_OFFLINE,  /* no network */
    OS_WS_E_DENIED,   /* the manifest does not cover that address */
    OS_WS_E_CONNECT,  /* no such name, or nobody answers there */
    OS_WS_E_CERT,     /* somebody answers, but not who was asked for */
    OS_WS_E_REFUSED,  /* it answers, but not with a WebSocket: see `status` */
    OS_WS_E_CUT,      /* the connection broke without a goodbye */
    OS_WS_E_PROTOCOL, /* what came is not valid */
    OS_WS_E_TOO_BIG,  /* a message longer than `max` */
    OS_WS_E_MEMORY,
} os_ws_state_t;

typedef struct {
    uint32_t size;              /* set to sizeof(os_ws_cfg_t) */
    const char *url;            /* ws:// or wss:// */
    const char *const *headers; /* "Name: value" each, NULL-terminated */
    const char *user;           /* with `password`: HTTP Basic authentication */
    const char *password;
    const char *protocols;      /* the subprotocols to offer: "mqtt" or "a, b" */
    size_t max;                 /* the longest message to accept; 0 = 64 KB */
    int timeout_ms;             /* to connect; 0 = 15 s */
    int ping_s;                 /* silence before a ping is sent, and again before
                                 * the connection is given up; 0 = 30 s, -1 = never */
    const os_tls_cfg_t *tls;    /* as in os_request.h */
} os_ws_cfg_t;

/* Starts connecting. Everything in `cfg` is copied. NULL, with the reason on
 * the console, as os_request_open(). */
os_ws_t *os_ws_open(const os_ws_cfg_t *cfg);

typedef struct {
    uint32_t size;     /* set to sizeof(os_ws_info_t) before the call */
    os_ws_state_t state;
    int status;        /* the HTTP status of the answer: 101 when it is a WebSocket */
    int code;          /* why it closed (RFC 6455 §7.4.1); 1005: it did not say */
    char reason[124];
    char protocol[32]; /* the subprotocol the server chose, or "" */
    size_t unsent;     /* bytes that wait to be sent */
} os_ws_info_t;

/* The state, and the rest in `out` unless it is NULL. */
os_ws_state_t os_ws_info(os_ws_t *w, os_ws_info_t *out);

/* Queues a message and returns: true unless the connection is over, there is no
 * memory, or more than OS_WS_MAX bytes would be waiting. Text is UTF-8. */
bool os_ws_send(os_ws_t *w, const void *data, size_t len);
bool os_ws_send_text(os_ws_t *w, const char *text);

typedef struct {
    uint32_t size;    /* set to sizeof(os_ws_msg_t) before the call */
    const char *data; /* with a NUL after it, which `len` does not count */
    size_t len;
    bool text;        /* valid UTF-8; otherwise bytes */
} os_ws_msg_t;

/* Takes the next message; false when there is none. `data` stays until the next
 * call or os_ws_close(). The server is held back while `max` bytes or more are
 * waiting here. */
bool os_ws_next(os_ws_t *w, os_ws_msg_t *out);

/* In a task of the app's: waits until there is a message or the connection is
 * over (true), or until `ms` have gone (false; -1 waits for as long as it
 * takes). On the LVGL task it only looks. */
bool os_ws_wait(os_ws_t *w, int ms);

/* Lets it go: what was queued is sent, for up to 2 s, then the goodbye. `w` is
 * gone when this returns, which is at once. */
void os_ws_close(os_ws_t *w);

#ifdef __cplusplus
}
#endif
