/* What os_request.h and os_ws.h stand on (appload_web.c): the task that serves
 * them, its connections, and the parts of HTTP both need. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "os_request.h"
#include "os_server.h"
#include "os_tls.h"

#define WEB_HOST_MAX 256
#define WEB_RX       8192 /* bytes read at a time */
#define WEB_TX       4096 /* bytes written at a time: a TLS record */
#define WEB_TURNS    8    /* reads, and writes, before another connection's turn */

typedef enum {
    WEB_E_OFFLINE = 1,
    WEB_E_DENIED,
    WEB_E_CONNECT,
    WEB_E_CERT,
    WEB_E_CUT,
    WEB_E_MEMORY,
} web_err_t;

/* Large blocks, in PSRAM. */
void *web_alloc(size_t n);
void *web_calloc(size_t n);
void web_free(void *p);

/* --- addresses, headers, TLS settings: copied and checked ------------------------ */

typedef struct {
    bool secure;
    uint16_t port;
    char host[WEB_HOST_MAX]; /* an IPv6 address without its brackets */
    char *path;              /* and the query; into the URL it came from */
} web_url_t;

/* `url` is `plain`://... or `secure`://..., and loses its fragment. The reason
 * goes to the console. */
bool web_url_parse(char *url, const char *plain, const char *secure, web_url_t *out);
/* Where a Location header leads from `base`: false when it does not fit. */
bool web_url_join(const char *base, const char *location, char *out, size_t cap);
bool web_same_origin(const web_url_t *a, const web_url_t *b);
/* "Host: ..." with its port when it is not the usual one. */
int web_host_line(const web_url_t *u, char *out, size_t cap);

/* The app's headers as they are sent, "Name: value\r\n" each, with Basic
 * authentication after them; "" for none, NULL when one is not valid. */
char *web_headers_copy(const char *const *headers, const char *user, const char *password);
bool web_headers_have(const char *lines, const char *name);
/* Leaves only what may go to a server the app did not name. */
void web_headers_strip(char *lines);

#define WEB_ALPN_MAX 8

typedef struct {
    os_tls_cfg_t cfg;
    uint8_t pin[32];
    uint8_t id[32]; /* tells whether two are the same */
    const char *alpn[WEB_ALPN_MAX + 1];
} web_tls_t;
/* False when there is no memory. *out is NULL for a NULL `cfg`. */
bool web_tls_copy(const os_tls_cfg_t *cfg, bool alpn, web_tls_t **out);

/* The headers of an answer, as http_parser gives them: in pieces. */
typedef struct {
    char *text; /* name NUL value NUL ... */
    size_t len;
    size_t cap;
    bool in_value;
} web_heads_t;
void web_heads_clear(web_heads_t *h);
bool web_heads_add(web_heads_t *h, bool value, const char *at, size_t n);
bool web_heads_end(web_heads_t *h);
const char *web_heads_find(const web_heads_t *h, const char *name, int index);

/* --- a connection, on the task ----------------------------------------------------- */

typedef struct {
    bool used;   /* taken by a job, or idle */
    bool idle;
    bool up;
    bool reused; /* it served another request before */
    bool secure;
    uint16_t port;
    char host[WEB_HOST_MAX];
    uint8_t id[32];
    struct appload_dns *dns;
    const struct addrinfo *next;
    int fd; /* -1: none */
    os_tls_t *tls;
    short want; /* the poll() events that would let it go on */
    bool again; /* it can go on at once */
    uint32_t since; /* idle: from when */
    web_err_t err;
} web_conn_t;

/* One to `u`: an idle one unless `fresh`, or a new one. NULL while there is
 * none to be had. */
web_conn_t *web_conn_take(const web_url_t *u, const web_tls_t *tls, bool fresh);
int web_conn_up(web_conn_t *c, const web_tls_t *tls); /* 1; 0 not yet; -1 with c->err */
/* The count; 0 at the end; -1 with errno, EWOULDBLOCK when it would wait. */
int web_conn_read(web_conn_t *c, void *buf, size_t n);
int web_conn_write(web_conn_t *c, const void *buf, size_t n);
void web_conn_keep(web_conn_t *c);
void web_conn_drop(web_conn_t *c);
/* For a server: one over a held socket that is connected or that listens. They
 * have places of their own; NULL when there are none left. */
#define WEB_SERVED 7
web_conn_t *web_conn_adopt(int fd);
bool web_conn_room(void);
bool web_offline(void);

/* --- a job: one request, or one WebSocket ------------------------------------------ */

typedef struct web_job web_job_t;

typedef struct {
    /* On the task. True when it could go on at once. */
    bool (*step)(web_job_t *j, uint32_t now);
    /* On the task, for one the app has closed: whether it can be freed. */
    bool (*finished)(const web_job_t *j);
    /* Whether the app has something to take. Locked. */
    bool (*ready)(const web_job_t *j);
    void (*free)(web_job_t *j);
    bool inner; /* made by another job, not by the app: it is not counted */
} web_kind_t;

struct web_job {
    struct web_job *next;
    const web_kind_t *kind;
    SemaphoreHandle_t moved; /* something changed for who waits */
    bool closed;             /* by the app. Locked. */
};

/* Guards what a job shows the app. Held briefly. */
void web_lock(void);
void web_unlock(void);
void web_moved(web_job_t *j);
void web_wake(void); /* the task has something to do */
uint8_t *web_rx(void); /* WEB_RX bytes, the task's */

/* Hands a job over: false when there are too many or no memory, and it is
 * still the caller's. */
bool web_job_start(web_job_t *j, const web_kind_t *kind);
/* The same from another job's step, for an inner one. */
bool web_job_add(web_job_t *j, const web_kind_t *kind);
/* The app's calls on a job begin and end here: true with the lock held, false
 * when `j` is not one of that kind or the app is closing. */
bool web_job_enter(const web_job_t *j, const web_kind_t *kind);
void web_job_leave(void);
bool web_job_wait(web_job_t *j, const web_kind_t *kind, int ms);
void web_job_close(web_job_t *j, const web_kind_t *kind);

/* A server's call becomes a WebSocket (appload_ws.c). guest() is the app's: `head`,
 * which it takes, is the answer to send first, and the connection comes with
 * join(), on the task, with what had been read from it; NULL when it broke. */
struct os_ws;
struct os_ws *web_ws_guest(char *head, const char *from, const char *protocol, size_t max);
void web_ws_join(struct os_ws *w, web_conn_t *c, const uint8_t *early, size_t n);

/* --- the app opens; it has closed (appload_track.c) ----------------------------------- */

void appload_web_begin(void);
/* After quiesce(). The count the app left open. */
unsigned appload_web_end(bool all_out);
