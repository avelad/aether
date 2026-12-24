/*
 * One file from the Internet onto the card, checked before it is believed.
 *
 * The body is written to `<path>.part`, hashed as it arrives, and renamed over
 * `path` only when its length and SHA-256 are the ones the caller expected. A
 * failed or cancelled download leaves `path` as it was and removes the part.
 *
 * Blocking, in the caller's task: a download has its own task anyway (it must
 * never hold the LVGL task or a worker the UI waits on), and that task needs
 * about 8 KB of stack for the TLS handshake. Redirects are followed, so a
 * GitHub release or raw URL works as it is.
 */
#pragma once

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    OS_FETCH_OK,
    OS_FETCH_E_OFFLINE,   /* no network */
    OS_FETCH_E_CARD,      /* the card refused the write or the rename */
    OS_FETCH_E_HTTP,      /* no answer, one cut short, or not 200 */
    OS_FETCH_E_CORRUPT,   /* the length or the SHA-256 is not the expected one */
    OS_FETCH_E_TOO_BIG,   /* more text than the caller's buffer holds */
    OS_FETCH_E_CANCELLED, /* the caller's flag was raised */
    OS_FETCH_E_MEMORY,
} os_fetch_err_t;

typedef struct {
    const char *url;
    const char *path;
    uint32_t size;          /* exact length expected */
    const uint8_t *sha256;  /* 32 bytes expected */
    const char *user_agent; /* NULL: "aether/1.0" */
} os_fetch_req_t;

/* Called after every chunk written, with the bytes of this file so far. */
typedef void (*os_fetch_progress_t)(uint32_t done, void *ctx);

/* True while a network route is up (Ethernet, Wi-Fi or USB). */
bool os_fetch_online(void);

/* Downloads `req` and returns how it ended. `cancel` and `progress` may be
 * NULL. Checks the network itself, so an offline call returns at once. */
os_fetch_err_t os_fetch_file(
    const os_fetch_req_t *req, const atomic_bool *cancel, os_fetch_progress_t progress, void *ctx);

/* Reads a small text resource (a catalogue, a manifest) at `url` into `buf`,
 * NUL-terminated, with its length in `*len`. A body of `cap` - 1 bytes or more is
 * OS_FETCH_E_TOO_BIG: more than the caller can hold is not that resource.
 * There is no hash to check it against, so a body shorter than the server
 * announced is OS_FETCH_E_HTTP. `*status`, unless NULL, is the HTTP status, 0
 * without an answer. `cancel` is seen between reads of 2 KB; a server that
 * says nothing holds the call for its 20 s timeout. */
os_fetch_err_t os_fetch_text(
    const char *url, char *buf, size_t cap, size_t *len, int *status, const atomic_bool *cancel);

#ifdef __cplusplus
}
#endif
