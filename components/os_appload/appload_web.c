/*
 * The task that serves os_request, os_ws, os_conn and os_server, and its
 * connections.
 *
 * ONE TASK, SEVERAL CONNECTIONS. A TLS handshake needs a stack in fast internal
 * memory, which this chip has little of, so a task per connection does not
 * scale. Each job is a state machine whose step() goes as far as it can without
 * waiting, and the only wait is the poll() between turns. The one thing that
 * holds the others up is the arithmetic of a handshake, a step at a time.
 *
 * CLOSING THE APP. The task is the firmware's, but its sockets are the app's
 * (appload_net.c): a turn is inside appload_net_enter(), so
 * appload_net_quiesce() waits for it to end, and the next one does not begin.
 * What is left is then freed from the LVGL task, with nobody inside.
 *
 * Everything lives in PSRAM but the stack.
 */
#include "appload_web.h"

#include <arpa/inet.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/poll.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/task.h"
#ifdef ESP_PLATFORM
#include "freertos/idf_additions.h"
#endif
#include "http_parser.h"
#include "mbedtls/base64.h"
#include "mbedtls/sha256.h"

#include "appload_net.h"
#include "appload_private.h"
#include "svc_net.h"

static const char *TAG = "os_web";

#define STACK     5120 /* bytes: 3.0 KB used, with TLS and a file on the card (V1) */
#define PRIO      3    /* below LVGL */
#define SLICE_MS  20   /* how long a call of the app's may wait to be seen */
#define IDLE_MAX  2
#define IDLE_MS   15000 /* servers let go of an idle connection from 5 s to minutes */
#define CONNS     (OS_REQUEST_AT_ONCE + IDLE_MAX)
#define HEADS_MAX (16 * 1024) /* an answer's headers */

typedef struct {
    TaskHandle_t task;
    SemaphoreHandle_t wake;
    SemaphoreHandle_t gone; /* given once the task is out of its loop */
    web_job_t *jobs;        /* locked */
    web_conn_t conns[CONNS + WEB_SERVED]; /* the task's; the last ones are a server's */
    uint8_t rx[WEB_RX];
} web_t;

static SemaphoreHandle_t s_lock;
static web_t *s_web; /* made by the first job, gone with the app */

/* --- memory ------------------------------------------------------------------------ */

void *web_alloc(size_t n)
{
    return heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
}

void *web_calloc(size_t n)
{
    return heap_caps_calloc(1, n, MALLOC_CAP_SPIRAM);
}

void web_free(void *p)
{
    heap_caps_free(p);
}

/* --- URLs --------------------------------------------------------------------------- */

static bool bad_url(const char *why)
{
    ESP_LOGW(TAG, "refused: the URL %s", why);
    return false;
}

bool web_url_parse(char *url, const char *plain, const char *secure, web_url_t *out)
{
    for (const char *p = url; *p; p++) {
        if (*p <= ' ' || *p > '~') {
            return bad_url("has a character that must be escaped");
        }
    }
    struct http_parser_url u;
    http_parser_url_init(&u);
    if (http_parser_parse_url(url, strlen(url), 0, &u) != 0 || !(u.field_set & (1 << UF_HOST))) {
        return bad_url("is not valid");
    }
    if (u.field_set & (1 << UF_USERINFO)) {
        return bad_url("carries a user: give it apart");
    }
    const size_t scheme = u.field_data[UF_SCHEMA].len;
    if (scheme == strlen(secure) && strncasecmp(url, secure, scheme) == 0) {
        out->secure = true;
    } else if (scheme == strlen(plain) && strncasecmp(url, plain, scheme) == 0) {
        out->secure = false;
    } else {
        return bad_url("is of another protocol");
    }
    const size_t host = u.field_data[UF_HOST].len;
    if (!host || host >= sizeof out->host) {
        return bad_url("is not valid");
    }
    memcpy(out->host, url + u.field_data[UF_HOST].off, host);
    out->host[host] = '\0';
    out->port = u.port;
    if (!(u.field_set & (1 << UF_PORT))) {
        out->port = out->secure ? 443 : 80;
    } else if (!u.port) {
        return bad_url("is not valid");
    }
    if (u.field_set & (1 << UF_FRAGMENT)) {
        url[u.field_data[UF_FRAGMENT].off - 1] = '\0';
    }
    /* After "://", whatever follows the host is the path or the query. */
    char *rest = url + scheme + 3;
    out->path = rest + strcspn(rest, "/?");
    return true;
}

/* RFC 3986 §5.2.4, over the path in place; the query stays. */
static void remove_dots(char *path)
{
    char *in = path;
    char *out = path;
    const char *end = path + strcspn(path, "?");
    while (in < end) {
        const size_t seg = 1 + strcspn(in + 1, "/?"); /* "/name" */
        const bool last = in + seg >= end;
        const bool up = seg == 3 && in[1] == '.' && in[2] == '.';
        if (up || (seg == 2 && in[1] == '.')) {
            while (up && out > path) {
                out--;
                if (*out == '/') {
                    break;
                }
            }
            if (last) {
                *out++ = '/';
            }
        } else {
            memmove(out, in, seg);
            out += seg;
        }
        in += seg;
    }
    memmove(out, end, strlen(end) + 1);
}

bool web_url_join(const char *base, const char *location, char *out, size_t cap)
{
    const size_t scheme = strcspn(location, ":/?#");
    int n;
    if (location[scheme] == ':') {
        n = snprintf(out, cap, "%s", location);
    } else {
        const char *host = strstr(base, "://");
        if (!host) {
            return false;
        }
        const size_t origin = (size_t)(host + 3 - base) + strcspn(host + 3, "/?");
        const char *path = base + origin;
        size_t keep = origin; /* of `base` */
        const char *slash = "";
        if (strncmp(location, "//", 2) == 0) {
            keep = (size_t)(host + 1 - base);
        } else if (*location == '?' || *location == '#' || !*location) {
            keep += strcspn(path, *location == '?' ? "?" : "");
        } else if (*location != '/') {
            const size_t whole = strcspn(path, "?");
            size_t dir = whole;
            while (dir && path[dir - 1] != '/') {
                dir--;
            }
            keep += dir;
            slash = dir ? "" : "/";
        }
        n = snprintf(out, cap, "%.*s%s%s", (int)keep, base, slash, location);
    }
    if (n < 0 || (size_t)n >= cap) {
        return false;
    }
    char *host = strstr(out, "://");
    char *path = host ? host + 3 + strcspn(host + 3, "/?") : out + n;
    if (*path == '/') {
        remove_dots(path);
    }
    return true;
}

bool web_same_origin(const web_url_t *a, const web_url_t *b)
{
    return a->secure == b->secure && a->port == b->port && strcasecmp(a->host, b->host) == 0;
}

int web_host_line(const web_url_t *u, char *out, size_t cap)
{
    const bool v6 = strchr(u->host, ':') != NULL;
    char port[8] = "";
    if (u->port != (u->secure ? 443 : 80)) {
        snprintf(port, sizeof port, ":%u", u->port);
    }
    return snprintf(out, cap, "Host: %s%s%s%s\r\n", v6 ? "[" : "", u->host, v6 ? "]" : "", port);
}

/* --- headers that are sent ------------------------------------------------------------ */

static bool token(const char *s, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        const char c = s[i];
        const bool alnum = (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
        if (!alnum && (!c || !strchr("!#$%&'*+-.^_`|~", c))) {
            return false;
        }
    }
    return n > 0;
}

static bool one_of(const char *const *names, const char *s, size_t n)
{
    for (; *names; names++) {
        if (strlen(*names) == n && strncasecmp(*names, s, n) == 0) {
            return true;
        }
    }
    return false;
}

static bool valid_header(const char *h)
{
    static const char *const OURS[] = {"Connection", "Content-Length", "Transfer-Encoding", "Upgrade", "Expect",
        "Sec-WebSocket-Key", "Sec-WebSocket-Version", "Sec-WebSocket-Extensions", "Sec-WebSocket-Protocol", NULL};
    const size_t name = strcspn(h, ":");
    if (!h[name] || !token(h, name)) {
        return false;
    }
    for (const unsigned char *p = (const unsigned char *)h + name; *p; p++) {
        if ((*p < ' ' && *p != '\t') || *p == 0x7f) {
            return false; /* a line end would be another header */
        }
    }
    return !one_of(OURS, h, name);
}

/* "Authorization: Basic ...\r\n", or NULL. */
static char *basic_auth(const char *user, const char *password)
{
    static const char NAME[] = "Authorization: Basic ";
    const size_t plain = strlen(user) + 1 + strlen(password);
    const size_t cap = sizeof NAME + (plain + 2) / 3 * 4 + 1 + 2;
    char *both = web_alloc(plain + 1);
    char *line = web_alloc(cap);
    size_t n = 0;
    bool ok = both && line && !strchr(user, ':');
    if (ok) {
        snprintf(both, plain + 1, "%s:%s", user, password);
        memcpy(line, NAME, sizeof NAME - 1);
        ok = mbedtls_base64_encode((uint8_t *)line + sizeof NAME - 1, cap - sizeof NAME, &n, (const uint8_t *)both,
                 plain) == 0;
    }
    if (ok) {
        memcpy(line + sizeof NAME - 1 + n, "\r\n", 3);
    } else {
        web_free(line);
        line = NULL;
    }
    web_free(both);
    return line;
}

char *web_headers_copy(const char *const *headers, const char *user, const char *password)
{
    size_t total = 1;
    for (int i = 0; headers && headers[i]; i++) {
        if (!valid_header(headers[i])) {
            ESP_LOGW(TAG, "refused: header \"%.*s\" is not valid, or is not the app's to send",
                (int)strcspn(headers[i], ":"), headers[i]);
            return NULL;
        }
        total += strlen(headers[i]) + 2;
    }
    char *auth = NULL;
    if (user) {
        auth = basic_auth(user, password ? password : "");
        if (!auth) {
            return NULL;
        }
        total += strlen(auth);
    }
    char *all = web_alloc(total);
    if (all) {
        size_t n = 0;
        all[0] = '\0';
        for (int i = 0; headers && headers[i]; i++) {
            n += (size_t)snprintf(all + n, total - n, "%s\r\n", headers[i]);
        }
        snprintf(all + n, total - n, "%s", auth ? auth : "");
    }
    web_free(auth);
    return all;
}

bool web_headers_have(const char *lines, const char *name)
{
    const size_t n = strlen(name);
    for (const char *p = lines; *p;) {
        if (strncasecmp(p, name, n) == 0 && p[n] == ':') {
            return true;
        }
        p = strstr(p, "\r\n") + 2; /* each line ends so */
    }
    return false;
}

/* A key may be in a header of any name, so what is known to be harmless goes
 * and the rest stays home. */
void web_headers_strip(char *lines)
{
    static const char *const HARMLESS[] = {"Accept", "Accept-Language", "Accept-Encoding", "Content-Type",
        "Content-Encoding", "Content-Language", "Range", "If-Modified-Since", "If-None-Match", "User-Agent", NULL};
    char *out = lines;
    for (char *p = lines; *p;) {
        const size_t line = (size_t)(strstr(p, "\r\n") - p) + 2;
        if (one_of(HARMLESS, p, strcspn(p, ":"))) {
            memmove(out, p, line);
            out += line;
        }
        p += line;
    }
    *out = '\0';
}

/* --- TLS settings ------------------------------------------------------------------------- */

bool web_tls_copy(const os_tls_cfg_t *given, bool alpn, web_tls_t **out)
{
    *out = NULL;
    if (!given) {
        return true;
    }
    os_tls_cfg_t cfg = {0};
    memcpy(&cfg, given, given->size < sizeof cfg ? given->size : sizeof cfg);
    const char **const texts[] = {&cfg.server_name, &cfg.ca_pem, &cfg.cert_pem, &cfg.key_pem};
    size_t total = sizeof(web_tls_t);
    for (size_t i = 0; i < 4; i++) {
        total += *texts[i] ? strlen(*texts[i]) + 1 : 0;
    }
    int protocols = 0;
    for (; alpn && cfg.alpn && cfg.alpn[protocols]; protocols++) {
        if (protocols == WEB_ALPN_MAX) {
            return false;
        }
        total += strlen(cfg.alpn[protocols]) + 1;
    }
    web_tls_t *t = web_calloc(total);
    if (!t) {
        return false;
    }
    mbedtls_sha256_context sha;
    mbedtls_sha256_init(&sha);
    mbedtls_sha256_starts(&sha, 0);
    char *p = (char *)(t + 1);
    for (size_t i = 0; i < 4; i++) {
        const uint8_t there = *texts[i] != NULL;
        mbedtls_sha256_update(&sha, &there, 1);
        if (there) {
            const size_t n = strlen(*texts[i]) + 1;
            memcpy(p, *texts[i], n);
            mbedtls_sha256_update(&sha, (const uint8_t *)p, n);
            *texts[i] = p;
            p += n;
        }
    }
    if (cfg.pin) {
        memcpy(t->pin, cfg.pin, sizeof t->pin);
        cfg.pin = t->pin;
        mbedtls_sha256_update(&sha, t->pin, sizeof t->pin);
    }
    mbedtls_sha256_finish(&sha, t->id);
    mbedtls_sha256_free(&sha);
    for (int i = 0; i < protocols; i++) {
        const size_t n = strlen(cfg.alpn[i]) + 1;
        t->alpn[i] = memcpy(p, cfg.alpn[i], n);
        p += n;
    }
    cfg.alpn = protocols ? t->alpn : NULL;
    cfg.size = sizeof cfg;
    t->cfg = cfg;
    *out = t;
    return true;
}

/* --- headers that came ------------------------------------------------------------------------ */

void web_heads_clear(web_heads_t *h)
{
    web_free(h->text);
    *h = (web_heads_t){0};
}

static bool heads_put(web_heads_t *h, const char *at, size_t n)
{
    if (h->len + n > HEADS_MAX) {
        ESP_LOGW(TAG, "more than %d bytes of headers", HEADS_MAX);
        return false;
    }
    if (h->len + n > h->cap) {
        size_t cap = h->cap ? h->cap : 1024;
        while (cap < h->len + n) {
            cap *= 2;
        }
        char *bigger = heap_caps_realloc(h->text, cap, MALLOC_CAP_SPIRAM);
        if (!bigger) {
            return false;
        }
        h->text = bigger;
        h->cap = cap;
    }
    memcpy(h->text + h->len, at, n);
    h->len += n;
    return true;
}

bool web_heads_add(web_heads_t *h, bool value, const char *at, size_t n)
{
    if (value != h->in_value) { /* the other one has ended */
        h->in_value = value;
        if (!heads_put(h, "", 1)) {
            return false;
        }
    }
    return heads_put(h, at, n);
}

/* Every name has a value, "" when the server sent none, so it ends in one. */
bool web_heads_end(web_heads_t *h)
{
    if (!h->len) {
        return true;
    }
    return (h->in_value || heads_put(h, "", 1)) && heads_put(h, "", 1);
}

const char *web_heads_find(const web_heads_t *h, const char *name, int index)
{
    for (size_t at = 0; at < h->len;) {
        const char *n = h->text + at;
        const char *v = n + strlen(n) + 1;
        if (strcasecmp(n, name) == 0 && index-- == 0) {
            return v;
        }
        at = (size_t)(v + strlen(v) + 1 - h->text);
    }
    return NULL;
}

/* --- connections --------------------------------------------------------------------------------- */

bool web_offline(void)
{
    net_status_t net = {0};
    svc_net_get(&net);
    return !net.connected;
}

void web_conn_drop(web_conn_t *c)
{
    if (!c) {
        return;
    }
    if (c->tls) {
        appload_tls_free(c->tls);
    }
    if (c->fd >= 0) {
        appload_net_hang_up(c->fd);
    }
    appload_net_forget(c->dns);
    *c = (web_conn_t){.fd = -1};
}

void web_conn_keep(web_conn_t *c)
{
    web_conn_t *oldest = NULL;
    int idle = 0;
    for (int i = 0; i < CONNS; i++) {
        web_conn_t *o = &s_web->conns[i];
        if (o->idle) {
            idle++;
            oldest = !oldest || (int32_t)(o->since - oldest->since) < 0 ? o : oldest;
        }
    }
    if (idle >= IDLE_MAX) {
        web_conn_drop(oldest);
    }
    c->idle = true;
    c->want = 0;
    c->since = appload_net_now();
}

/* Nothing may have come while nobody asked: it is the server's goodbye. */
static bool still_there(web_conn_t *c)
{
    uint8_t b;
    return web_conn_read(c, &b, 1) < 0 && errno == EWOULDBLOCK;
}

web_conn_t *web_conn_take(const web_url_t *u, const web_tls_t *tls, bool fresh)
{
    static const uint8_t PUBLIC[32];
    const uint8_t *id = u->secure && tls ? tls->id : PUBLIC;
    web_conn_t *empty = NULL;
    int taken = 0;
    for (int i = 0; i < CONNS; i++) {
        web_conn_t *c = &s_web->conns[i];
        if (!c->used) {
            empty = c;
            continue;
        }
        if (!c->idle) {
            taken++;
            continue;
        }
        if (fresh || c->secure != u->secure || c->port != u->port || strcasecmp(c->host, u->host) != 0 ||
            memcmp(c->id, id, sizeof c->id) != 0) {
            continue;
        }
        if (still_there(c)) {
            c->idle = false;
            c->reused = true;
            return c;
        }
        web_conn_drop(c);
        empty = c;
    }
    if (taken >= OS_REQUEST_AT_ONCE || !empty) {
        return NULL;
    }
    *empty = (web_conn_t){.used = true, .fd = -1, .secure = u->secure, .port = u->port};
    memcpy(empty->host, u->host, sizeof empty->host);
    memcpy(empty->id, id, sizeof empty->id);
    return empty;
}

static web_conn_t *served_place(void)
{
    for (int i = CONNS; i < CONNS + WEB_SERVED; i++) {
        if (!s_web->conns[i].used) {
            return &s_web->conns[i];
        }
    }
    return NULL;
}

bool web_conn_room(void)
{
    return served_place() != NULL;
}

web_conn_t *web_conn_adopt(int fd)
{
    web_conn_t *c = served_place();
    if (c) {
        *c = (web_conn_t){.used = true, .up = true, .fd = fd};
    }
    return c;
}

static int conn_failed(web_conn_t *c, web_err_t err)
{
    c->err = err;
    return -1;
}

/* Why there is no connection, from errno. */
static web_err_t dial_error(int e)
{
    if (e == EACCES) {
        return WEB_E_DENIED;
    }
    if (e == ENOMEM || e == ENOBUFS || e == EMFILE || e == ENFILE) {
        return WEB_E_MEMORY;
    }
    return web_offline() ? WEB_E_OFFLINE : WEB_E_CONNECT;
}

/* Towards an open socket: 1, 0 or -1. */
static int dial(web_conn_t *c)
{
    if (!c->dns) {
        c->dns = appload_net_ask(c->host, c->port);
        if (!c->dns) {
            return conn_failed(c, WEB_E_MEMORY);
        }
    }
    if (!c->next && c->fd < 0) {
        if (!appload_net_answer(c->dns, &c->next)) {
            return 0;
        }
        if (!c->next) {
            return conn_failed(c, dial_error(EHOSTUNREACH));
        }
    }
    int why = EHOSTUNREACH;
    for (;;) {
        if (c->fd >= 0) {
            if (appload_net_dialled(c->fd) == 0) {
                appload_net_forget(c->dns);
                c->dns = NULL;
                c->next = NULL;
                return 1;
            }
            if (errno == EINPROGRESS) {
                c->want = POLLOUT;
                return 0;
            }
            why = errno;
            appload_net_hang_up(c->fd);
            c->fd = -1;
        }
        while (c->next && c->fd < 0) {
            c->fd = appload_net_dial(c->next);
            why = c->fd < 0 ? errno : why;
            c->next = c->next->ai_next;
        }
        if (c->fd < 0) {
            return conn_failed(c, dial_error(why));
        }
    }
}

int web_conn_up(web_conn_t *c, const web_tls_t *tls)
{
    if (c->up) {
        return 1;
    }
    c->want = 0;
    c->again = false;
    if (!c->tls) {
        if (c->fd < 0 || c->dns) {
            const int r = dial(c);
            if (r <= 0) {
                return r;
            }
        }
        if (!c->secure) {
            c->up = true;
            return 1;
        }
        const os_tls_err_t e = appload_tls_new(c->fd, c->host, tls ? &tls->cfg : NULL, &c->tls);
        if (e != OS_TLS_OK) {
            /* E_ARG: a certificate of the app's that cannot be read. */
            return conn_failed(c, e == OS_TLS_E_MEMORY ? WEB_E_MEMORY : WEB_E_CERT);
        }
    }
    os_tls_err_t e = OS_TLS_OK;
    const short want = appload_tls_shake(c->tls, c->host, tls ? tls->cfg.pin : NULL, &e);
    if (want) {
        c->again = want == APPLOAD_TLS_AGAIN;
        c->want = (short)(c->again ? 0 : want);
        return 0;
    }
    if (e == OS_TLS_E_CERT) {
        return conn_failed(c, WEB_E_CERT);
    }
    if (e != OS_TLS_OK) {
        return conn_failed(c, e == OS_TLS_E_MEMORY ? WEB_E_MEMORY : WEB_E_CUT);
    }
    c->up = true;
    return 1;
}

int web_conn_read(web_conn_t *c, void *buf, size_t n)
{
    const int r = c->tls ? appload_tls_try(c->tls, buf, NULL, n) : (int)NET(recv)(c->fd, buf, n, 0);
    if (r < 0 && (errno == EWOULDBLOCK || errno == EAGAIN)) {
        errno = EWOULDBLOCK;
        c->want |= POLLIN;
    }
    return r;
}

int web_conn_write(web_conn_t *c, const void *buf, size_t n)
{
    const int r = c->tls ? appload_tls_try(c->tls, NULL, buf, n) : (int)NET(send)(c->fd, buf, n, NET_QUIET);
    if (r < 0 && (errno == EWOULDBLOCK || errno == EAGAIN)) {
        errno = EWOULDBLOCK;
        c->want |= POLLOUT;
    }
    return r;
}

static void expire_idle(web_t *w)
{
    for (int i = 0; i < CONNS; i++) {
        web_conn_t *c = &w->conns[i];
        if (c->idle && appload_net_now() - c->since > IDLE_MS) {
            web_conn_drop(c);
        }
    }
}

/* --- the task --------------------------------------------------------------------------------------- */

void web_lock(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
}

void web_unlock(void)
{
    xSemaphoreGive(s_lock);
}

void web_moved(web_job_t *j)
{
    xSemaphoreGive(j->moved);
}

void web_wake(void)
{
    xSemaphoreGive(s_web->wake);
}

uint8_t *web_rx(void)
{
    return s_web->rx;
}

static void job_unlink(web_t *w, const web_job_t *j)
{
    web_lock();
    for (web_job_t **pp = &w->jobs; *pp; pp = &(*pp)->next) {
        if (*pp == j) {
            *pp = j->next;
            break;
        }
    }
    web_unlock();
}

static void job_free(web_job_t *j)
{
    SemaphoreHandle_t moved = j->moved;
    j->kind->free(j);
    vSemaphoreDelete(moved);
}

static void rest(web_t *w)
{
    struct pollfd fds[CONNS + WEB_SERVED];
    nfds_t n = 0;
    for (int i = 0; i < CONNS + WEB_SERVED; i++) {
        const web_conn_t *c = &w->conns[i];
        if (c->used && !c->idle && c->want && c->fd >= 0) {
            fds[n++] = (struct pollfd){.fd = c->fd, .events = c->want};
        }
    }
    if (n) {
        NET(poll)(fds, n, SLICE_MS);
    } else {
        xSemaphoreTake(w->wake, pdMS_TO_TICKS(SLICE_MS));
    }
}

/* Each job's step, and the wait after them. False when there are none. */
static bool turn(web_t *w)
{
    bool again = false;
    web_lock();
    web_job_t *j = w->jobs;
    web_unlock();
    const bool any = j != NULL;
    while (j) {
        again |= j->kind->step(j, appload_net_now());
        web_lock();
        web_job_t *next = j->next; /* new ones go to the front */
        const bool closed = j->closed;
        web_unlock();
        if (closed && j->kind->finished(j)) {
            job_unlink(w, j);
            job_free(j);
        }
        j = next;
    }
    expire_idle(w);
    if (any && !again) {
        rest(w);
    }
    return any;
}

static void web_task(void *arg)
{
    web_t *w = arg;
    while (!appload_net_closing()) {
        bool any = false;
        if (appload_net_enter()) {
            any = turn(w);
            appload_net_leave();
        }
        if (!any) {
            xSemaphoreTake(w->wake, pdMS_TO_TICKS(1000));
        }
    }
    xSemaphoreGive(w->gone);
#ifdef ESP_PLATFORM
    vTaskSuspend(NULL); /* appload_web_end() deletes it: its stack is not the kernel's to free */
#else
    vTaskDelete(NULL);
#endif
}

static bool task_start(web_t *w)
{
#ifdef ESP_PLATFORM
    /* DMA memory is internal and never the low-power RAM, which is the heap's
     * last resort and many times slower. PSRAM is slower too, but not by that. */
    static const uint32_t CAPS[] = {MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL, MALLOC_CAP_SPIRAM};
    for (size_t i = 0; i < 2; i++) {
        if (xTaskCreatePinnedToCoreWithCaps(
                web_task, "app_web", STACK, w, PRIO, &w->task, tskNO_AFFINITY, CAPS[i] | MALLOC_CAP_8BIT) == pdPASS) {
            return true;
        }
    }
    return false;
#else
    return xTaskCreate(web_task, "app_web", STACK, w, PRIO, &w->task) == pdPASS;
#endif
}

static void web_delete(web_t *w)
{
    if (w->wake) {
        vSemaphoreDelete(w->wake);
    }
    if (w->gone) {
        vSemaphoreDelete(w->gone);
    }
    web_free(w);
}

/* Locked. */
static bool web_ready(void)
{
    if (s_web) {
        return true;
    }
    web_t *w = web_calloc(sizeof *w);
    if (!w) {
        return false;
    }
    for (int i = 0; i < CONNS + WEB_SERVED; i++) {
        w->conns[i].fd = -1;
    }
    w->wake = xSemaphoreCreateBinary();
    w->gone = xSemaphoreCreateBinary();
    s_web = w; /* the task uses it */
    if (!w->wake || !w->gone || !task_start(w)) {
        s_web = NULL;
        web_delete(w);
        return false;
    }
    return true;
}

bool web_job_start(web_job_t *j, const web_kind_t *kind)
{
    if (!appload_net_enter()) {
        return false;
    }
    bool ok = false;
    j->kind = kind;
    j->closed = false;
    j->moved = xSemaphoreCreateBinary();
    web_lock();
    int open = 0;
    for (const web_job_t *o = s_web ? s_web->jobs : NULL; o; o = o->next) {
        open += !o->closed && !o->kind->inner;
    }
    if (open >= OS_REQUEST_OPEN) {
        ESP_LOGW(TAG, "refused: %d are open", open);
    } else if (j->moved && web_ready()) {
        j->next = s_web->jobs;
        s_web->jobs = j;
        ok = true;
        web_wake();
    } else {
        ESP_LOGW(TAG, "refused: no memory");
    }
    web_unlock();
    if (!ok && j->moved) {
        vSemaphoreDelete(j->moved);
        j->moved = NULL;
    }
    appload_net_leave();
    return ok;
}

bool web_job_add(web_job_t *j, const web_kind_t *kind)
{
    j->kind = kind;
    j->closed = false;
    j->moved = xSemaphoreCreateBinary();
    if (!j->moved) {
        return false;
    }
    web_lock();
    j->next = s_web->jobs;
    s_web->jobs = j;
    web_unlock();
    return true;
}

bool web_job_enter(const web_job_t *j, const web_kind_t *kind)
{
    if (!j || !appload_net_enter()) {
        return false;
    }
    web_lock();
    for (const web_job_t *o = s_web ? s_web->jobs : NULL; o; o = o->next) {
        if (o == j && o->kind == kind && !o->closed) {
            return true;
        }
    }
    web_unlock();
    appload_net_leave();
    return false;
}

void web_job_leave(void)
{
    web_unlock();
    appload_net_leave();
}

bool web_job_wait(web_job_t *j, const web_kind_t *kind, int ms)
{
    const uint32_t from = appload_net_now();
    if (!web_job_enter(j, kind)) {
        return false;
    }
    bool ready = kind->ready(j);
    web_unlock();
    while (!ready && !appload_net_on_ui() && !appload_net_closing()) {
        uint32_t slice = 100;
        if (ms >= 0) {
            const uint32_t gone = appload_net_now() - from;
            if (gone >= (uint32_t)ms) {
                break;
            }
            slice = (uint32_t)ms - gone < slice ? (uint32_t)ms - gone : slice;
        }
        const TickType_t ticks = pdMS_TO_TICKS(slice);
        xSemaphoreTake(j->moved, ticks ? ticks : 1);
        web_lock();
        ready = kind->ready(j);
        web_unlock();
    }
    appload_net_leave();
    return ready;
}

void web_job_close(web_job_t *j, const web_kind_t *kind)
{
    if (web_job_enter(j, kind)) {
        j->closed = true;
        web_wake();
        web_job_leave();
    }
}

/* --- the app opens; it has closed ----------------------------------------------------------------------- */

void appload_web_begin(void)
{
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
    }
}

unsigned appload_web_end(bool all_out)
{
    web_t *w = s_web;
    if (!w) {
        return 0;
    }
    unsigned left = 0;
    for (const web_job_t *j = w->jobs; j; j = j->next) {
        left += !j->closed && !j->kind->inner;
    }
    xSemaphoreGive(w->wake);
    /* At once, unless this task is the one that was not out: then it is
     * writing to a slow card, whose lock it must not take to the grave. */
    xSemaphoreTake(w->gone, portMAX_DELAY);
#ifdef ESP_PLATFORM
    vTaskDeleteWithCaps(w->task);
#endif
    if (!all_out) { /* a task of the app's may be inside: the rest stays, and the lock */
        s_web = NULL;
        s_lock = NULL;
        return left;
    }
    while (w->jobs) {
        web_job_t *j = w->jobs;
        w->jobs = j->next;
        job_free(j);
    }
    for (int i = 0; i < CONNS + WEB_SERVED; i++) {
        web_conn_drop(&w->conns[i]);
    }
    s_web = NULL;
    web_delete(w);
    return left;
}
