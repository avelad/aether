/*
 * os_http — a small text from the internet, for an app from the card (API 1.7).
 *
 * For an app whose manifest names "internet", in `requires` (Home dims it
 * while there is no connection) or in `uses` (it opens either way). The Store
 * shows both lists before the app is installed.
 *
 *     os_http_get("https://example.org/orbits.csv", 32 * 1024);
 *     ...                                    in an lv_timer, until it ends:
 *     os_http_t r = {.size = sizeof r};
 *     if (os_http_result(&r)) {              r.text, r.len
 *     } else if (r.state != OS_HTTP_BUSY) {  why not
 *     }
 *
 * The firmware downloads it in a task of its own, so the screen never waits
 * and the app needs no task. One request at a time. https:// only, redirects
 * included, with the server's certificate checked. A GET with no headers or
 * cookies of the app's: anything that identifies the person would have to be
 * in the URL, and has no business there.
 *
 * Ask as seldom as the data changes, keep the answer (os_appdata.h), and stop
 * asking when the server says so: `status` is there for that. All of it on
 * the LVGL task.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OS_HTTP_MAX     (256 * 1024) /* the largest `max` */
#define OS_HTTP_URL_MAX 512          /* a URL's length, with its NUL */

typedef enum {
    OS_HTTP_IDLE = 0,    /* nothing asked, or stopped */
    OS_HTTP_BUSY,
    OS_HTTP_OK,          /* the whole text is there */
    OS_HTTP_E_OFFLINE,   /* no network: nobody was asked */
    OS_HTTP_E_NO_ANSWER, /* no server, no valid certificate, or an answer cut short */
    OS_HTTP_E_STATUS,    /* it answered, but not with 200: see `status` */
    OS_HTTP_E_TOO_BIG,   /* longer than `max` */
    OS_HTTP_E_MEMORY,
} os_http_state_t;

typedef struct {
    uint32_t size; /* set to sizeof(os_http_t) before the call */
    os_http_state_t state;
    int status;       /* the HTTP status; 0 while there is no answer */
    const char *text; /* NUL-terminated; only with OS_HTTP_OK */
    size_t len;
} os_http_t;

/* Starts downloading `url`, up to `max` bytes, and forgets the last answer.
 * False, with nothing started, when the manifest does not name "internet",
 * the URL is not https:// or too long, `max` is 0 or above OS_HTTP_MAX, one
 * is still OS_HTTP_BUSY, or there is no memory (OS_HTTP_E_MEMORY). */
bool os_http_get(const char *url, size_t max);

/* Fills `out`; true with OS_HTTP_OK. `text` stays until the next
 * os_http_get(), os_http_stop() or the app closes. */
bool os_http_result(os_http_t *out);

/* Forgets the request and its answer. Closing the app does it too. */
void os_http_stop(void);

#ifdef __cplusplus
}
#endif
