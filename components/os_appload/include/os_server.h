/*
 * os_server — an HTTP server, for an app from the card.
 *
 * A page to set the app up from a phone, an address for a sensor to post to, a
 * folder to download from. The app takes each request when it wants, from an
 * lv_timer, and answers it; the firmware does the rest in a task of its own.
 *
 *     os_server_cfg_t c = {.size = sizeof c, .port = 8080};
 *     os_server_t *s = os_server_open(&c);
 *     ...                                         in an lv_timer:
 *     os_server_call_t *q;
 *     while ((q = os_server_next(s))) {
 *         if (!strcmp(os_server_path(q), "/state")) {
 *             os_server_reply(q, 200, JSON, text, strlen(text));
 *         } else {
 *             os_server_reply_from(q, "/sdcard/appdata/mine/www");
 *         }
 *     }
 *
 * The manifest names "server". While it listens the status bar shows it, and
 * the person can stop it from the notification (OS_SERVER_STOPPED).
 *
 * WHO CAN CALL. Everybody on the same network, unless `user` and `password`
 * are set; and what goes over http:// can be read on the way. A page of
 * another site open in somebody's browser is refused anything but reading
 * (403), so that it cannot give orders here; `any_origin` lets it.
 *
 * Every call given by os_server_next() must be answered, once, by one of the
 * os_server_reply functions, os_server_begin() or os_server_ws(). What was read
 * from it is gone after that.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "os_ws.h"

#ifdef __cplusplus
extern "C" {
#endif

#define OS_SERVER_GUESTS   6          /* connections at a time; the next ones wait */
#define OS_SERVER_BODY_MAX (4u << 20) /* the largest `max`, and the largest answer from memory */

typedef struct os_server os_server_t;
typedef struct os_server_call os_server_call_t;

typedef enum {
    OS_SERVER_STARTING = 0,
    OS_SERVER_LISTENING,
    OS_SERVER_STOPPED,  /* by the person */
    OS_SERVER_E_DENIED, /* the manifest does not name "server" */
    OS_SERVER_E_PORT,   /* somebody else has that port */
    OS_SERVER_E_MEMORY,
} os_server_state_t;

typedef struct {
    uint32_t size;         /* set to sizeof(os_server_cfg_t) */
    uint16_t port;         /* 0 = 8080 */
    const char *user;      /* with `password`: HTTP Basic authentication for all of it */
    const char *password;
    size_t max;            /* the longest body to keep in memory; 0 = 64 KB */
    const char *spool_dir; /* a folder of the app's: longer ones go to a file in it, */
    int64_t spool_max;     /*   up to this many bytes. NULL: they are refused (413) */
    int answer_ms;         /* how long the app may take to answer; 0 = 30 s */
    bool any_origin;       /* see WHO CAN CALL */
} os_server_cfg_t;

/* Starts. Everything in `cfg` is copied. NULL, with the reason on the console,
 * when something in it is not valid or there is no memory. */
os_server_t *os_server_open(const os_server_cfg_t *cfg);

typedef struct {
    uint32_t size;   /* set to sizeof(os_server_info_t) before the call */
    os_server_state_t state;
    uint16_t port;   /* the address is os_net_status()'s */
    uint16_t guests; /* connected now */
    uint32_t calls;  /* taken so far */
} os_server_info_t;

/* The state, and the rest in `out` unless it is NULL. */
os_server_state_t os_server_info(os_server_t *s, os_server_info_t *out);

/* The next request, whole, or NULL when there is none. */
os_server_call_t *os_server_next(os_server_t *s);
/* In a task of the app's: waits until there is one or the server is over
 * (true), or until `ms` have gone (false; -1 waits for as long as it takes).
 * On the LVGL task it only looks. */
bool os_server_wait(os_server_t *s, int ms);

/* Stops listening and cuts who is connected; answers already given are still
 * sent, for up to 2 s. Its calls are gone. WebSockets stay open. */
void os_server_close(os_server_t *s);

/* --- what they ask ------------------------------------------------------------ */

const char *os_server_method(os_server_call_t *q); /* "GET", "POST"... */
const char *os_server_path(os_server_call_t *q);   /* "/a b": without the query, %XX decoded */
const char *os_server_from(os_server_call_t *q);   /* the address it came from */
const char *os_server_header(os_server_call_t *q, const char *name, int index);
/* A value of the query, or of a form that was posted: `out` gets it decoded.
 * Its length, as snprintf(); -1 when there is none of that name. */
int os_server_value(os_server_call_t *q, const char *name, char *out, size_t cap);
/* The body, with a NUL after it, "" when there is none; NULL when it went to a
 * file. That file is deleted after the answer unless the app has moved it. */
const char *os_server_body(os_server_call_t *q, size_t *len);
const char *os_server_body_path(os_server_call_t *q);

/* --- the answer ----------------------------------------------------------------- */

/* `headers` are "Name: value" each, NULL-terminated, or NULL. The framing
 * headers are not the app's to send. All of them are true when the answer is on
 * its way, and false when whoever asked has gone; the call is over either way. */
bool os_server_reply(
    os_server_call_t *q, int status, const char *const *headers, const void *body, size_t len);
/* A file, with a Content-Type by its name unless `headers` has one; 404 when
 * it is not there. A part of it is sent when that is what is asked for. */
bool os_server_reply_file(os_server_call_t *q, const char *path, const char *const *headers);
/* The file that the call's path names inside `dir`, and index.html for a path
 * that ends in "/". Never outside it, nor a name that begins with a dot. */
bool os_server_reply_from(os_server_call_t *q, const char *dir);

/* An answer whose end is not known, or that never ends (server-sent events).
 * write() is false with errno EWOULDBLOCK while 64 KB wait to be sent, and
 * with ECONNRESET when they have gone. end() is needed in every case. */
bool os_server_begin(os_server_call_t *q, int status, const char *const *headers);
bool os_server_write(os_server_call_t *q, const void *data, size_t len);
void os_server_end(os_server_call_t *q);

/* The call becomes a WebSocket, used and closed as os_ws.h says. `protocol` is
 * one that Sec-WebSocket-Protocol offers, or NULL; `max` as os_ws_cfg_t's. NULL
 * when it did not ask for one: the call is still to be answered. */
os_ws_t *os_server_ws(os_server_call_t *q, const char *protocol, size_t max);

#ifdef __cplusplus
}
#endif
