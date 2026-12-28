/*
 * os_request — any HTTP request, for an app from the card.
 *
 * Every method, headers of the app's, a body to send, and the answer in
 * memory, in pieces or straight to a file. For one small text by https://,
 * os_http.h is shorter; for a connection that stays open, os_ws.h.
 *
 *     os_request_cfg_t c = {.size = sizeof c, .url = "https://example.org/api",
 *                           .method = "POST", .body = json, .body_len = n,
 *                           .headers = (const char *const[]){"Content-Type: application/json", NULL},
 *                           .max = 32 * 1024};
 *     os_request_t *r = os_request_open(&c);
 *     ...                                         in an lv_timer:
 *     os_request_info_t i = {.size = sizeof i};
 *     if (os_request_info(r, &i) == OS_REQUEST_DONE && i.status == 200) {
 *         const char *text = os_request_body(r, &len);
 *     }
 *     os_request_close(r);                        always, whatever happened
 *
 * The firmware does the work in a task of its own, so the app needs none and
 * the screen never waits: no call here waits except os_request_wait(). Up to
 * OS_REQUEST_OPEN requests and WebSockets exist at a time, OS_REQUEST_AT_ONCE
 * of them connected; the rest wait their turn. A connection is kept a few
 * seconds for the next request to the same server, which then needs no
 * handshake.
 *
 * The manifest names "internet" for public addresses and "lan" for the local
 * network's, http:// or https:// (os_net.h). Prefer https://: what goes over
 * http:// can be read and changed on the way.
 *
 * One request belongs to one task at a time. Closing the app closes them all.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "os_tls.h"

#ifdef __cplusplus
extern "C" {
#endif

#define OS_REQUEST_OPEN    16
#define OS_REQUEST_AT_ONCE 6
#define OS_REQUEST_URL_MAX 2048        /* a URL's length, with its NUL */
#define OS_REQUEST_MAX     (4u << 20)  /* the largest `max`, and the largest `body_len` */

typedef struct os_request os_request_t;

typedef enum {
    OS_REQUEST_BUSY = 0,    /* asking: nothing is known yet */
    OS_REQUEST_ANSWERING,   /* the status and the headers are here, the body is coming */
    OS_REQUEST_DONE,        /* the whole answer came, whatever its status */
    OS_REQUEST_E_OFFLINE,   /* no network */
    OS_REQUEST_E_DENIED,    /* the manifest does not cover that address */
    OS_REQUEST_E_CONNECT,   /* no such name, or nobody answers there */
    OS_REQUEST_E_CERT,      /* somebody answers, but not who was asked for */
    OS_REQUEST_E_TIMEOUT,   /* silence for longer than `timeout_ms` */
    OS_REQUEST_E_CUT,       /* the connection broke, or what came is not HTTP */
    OS_REQUEST_E_REDIRECT,  /* too many, or from https:// to http:// */
    OS_REQUEST_E_TOO_BIG,   /* longer than `max` */
    OS_REQUEST_E_FILE,      /* `body_path` or `save_path` cannot be used */
    OS_REQUEST_E_MEMORY,
} os_request_state_t;

typedef struct {
    uint32_t size;              /* set to sizeof(os_request_cfg_t) */
    const char *url;            /* http:// or https://; see os_request_escape() */
    const char *method;         /* NULL: GET, or POST when there is a body */
    const char *const *headers; /* "Name: value" each, NULL-terminated */
    const char *user;           /* with `password`: HTTP Basic authentication */
    const char *password;
    const void *body;           /* what to send, */
    size_t body_len;
    const char *body_path;      /*   or the file that holds it */
    /* The answer's body goes to one of three places:
     *   save_path  that file, which appears whole or not at all, and only with
     *              a 2xx status;
     *   max        memory, up to that many bytes: os_request_body();
     *   neither    the app, piece by piece: os_request_read(). */
    const char *save_path;
    size_t max;
    int timeout_ms;             /* the longest silence; 0 = 15 s */
    int redirects;              /* how many to follow; 0 = 5, -1 = none */
    const os_tls_cfg_t *tls;    /* os_tls.h's `ca_pem`, `pin`, `cert_pem` and
                                 * `server_name`, for https://; NULL = a public server */
} os_request_cfg_t;

/* Starts. Everything in `cfg` is copied. NULL, with the reason on the console,
 * when something in it is not valid, OS_REQUEST_OPEN are open or there is no
 * memory. Host, User-Agent and Accept are sent unless `headers` has them;
 * Connection, Content-Length, Transfer-Encoding, Upgrade and Expect are not
 * the app's to send. */
os_request_t *os_request_open(const os_request_cfg_t *cfg);

typedef struct {
    uint32_t size;    /* set to sizeof(os_request_info_t) before the call */
    os_request_state_t state;
    int status;       /* 200, 404...; 0 while there is no answer */
    int64_t length;   /* the body's, as announced; -1 when the server does not say */
    int64_t received; /* of the body, so far */
    int64_t sent;     /* of the app's own body */
} os_request_info_t;

/* The state, and the rest in `out` unless it is NULL. */
os_request_state_t os_request_info(os_request_t *r, os_request_info_t *out);

/* From OS_REQUEST_ANSWERING on: the `index`-th header of that name (0 is the
 * first), or NULL; and the URL that answered, after the redirects. Both stay
 * until os_request_close(). */
const char *os_request_header(os_request_t *r, const char *name, int index);
const char *os_request_url(os_request_t *r);

/* With `max`: the whole body, with a NUL after it, once OS_REQUEST_DONE; NULL
 * before. It stays until os_request_close(). */
const char *os_request_body(os_request_t *r, size_t *len);

/* With neither `max` nor `save_path`: takes the next bytes. The count; 0 at the
 * end of the body; or -1 with errno: EWOULDBLOCK when none have come yet, EIO
 * when the request failed. The server is held back while nobody reads. */
int os_request_read(os_request_t *r, void *buf, size_t n);

/* In a task of the app's: waits until there is something to read or the request
 * is over (true), or until `ms` have gone (false; -1 waits for as long as it
 * takes). On the LVGL task it only looks. */
bool os_request_wait(os_request_t *r, int ms);

/* Drops the request, finished or not, and all it holds. */
void os_request_close(os_request_t *r);

/* `text` as it goes inside a URL's path or query: everything but letters,
 * digits and "-._~" becomes %XX. The length it needs, as snprintf(). */
size_t os_request_escape(const char *text, char *out, size_t cap);

#ifdef __cplusplus
}
#endif
