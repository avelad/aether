/* os_request.h: a request as a job of appload_web.c.
 *
 * What the app sees (state, status, headers, the buffered body) changes under
 * web_lock(); the rest is the task's alone. The headers and the memory body do
 * not change once the state says they are there, so the app reads them without
 * a copy. */
#include "os_request.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "esp_log.h"
#include "http_parser.h"

#include "appload_net.h"
#include "appload_private.h"
#include "appload_web.h"
#include "os_storage.h"

static const char *TAG = "os_request";

#define RING       (4 * WEB_RX) /* of a body the app reads in pieces */
#define TIMEOUT_MS 15000
#define REDIRECTS  5
#define PATH_MAX_  256
#define SKIP_MAX   (64 * 1024) /* of a redirect's own body: past it, connecting again is quicker */

typedef enum { TO_NOBODY, TO_FILE, TO_MEMORY, TO_APP } sink_t;

struct os_request {
    web_job_t job;

    /* What was asked. */
    char *url;
    web_url_t at;
    char method[24];
    char *headers;
    web_tls_t *tls;
    uint8_t *body;
    char *body_path;
    char *save_path;
    size_t max;
    uint32_t timeout_ms;
    int redirects;
    sink_t want;

    /* What the app sees. Locked. */
    os_request_state_t state;
    int status;
    int64_t length, received, sent;
    uint8_t *ring;
    size_t ring_at, ring_n;
    char *text; /* TO_MEMORY */
    size_t text_n;

    /* The task's. */
    web_conn_t *conn;
    bool fresh;     /* not on a kept connection: one failed under it */
    bool answered;  /* a byte came */
    bool whole;     /* the answer ended */
    bool keep;      /* and the connection may serve another */
    bool deaf;      /* the server takes no more of what is sent */
    uint32_t moved; /* when something last did */
    http_parser parser;
    web_heads_t heads;
    bool heads_done;
    char *follow;     /* where a redirect leads */
    size_t skipped;
    os_request_state_t failed;
    sink_t sink;
    size_t text_cap;
    FILE *out;
    FILE *in;
    int64_t in_size;
    char *head;       /* the request line and headers */
    const uint8_t *tx; /* what is being sent */
    size_t tx_n;
    bool tx_body;     /* it is the body, not the head */
    uint8_t chunk[WEB_TX];
};

static const web_kind_t KIND;

/* --- files ------------------------------------------------------------------------- */

static bool part_name(const char *path, const char *suffix, char out[PATH_MAX_])
{
    const int n = snprintf(out, PATH_MAX_, "%s%s", path, suffix);
    return n > 0 && n < PATH_MAX_;
}

static bool there(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0;
}

static void save_abandon(os_request_t *r)
{
    char part[PATH_MAX_];
    if (r->out) {
        fclose(r->out);
        r->out = NULL;
        if (part_name(r->save_path, ".part", part)) {
            remove(part);
        }
    }
}

static bool save_begin(os_request_t *r)
{
    char part[PATH_MAX_];
    if (!part_name(r->save_path, ".part", part) || !os_storage_ensure_parent(r->save_path)) {
        return false;
    }
    r->out = fopen(part, "wb");
    return r->out != NULL;
}

/* FAT renames onto nothing, so what was there steps aside first. */
static bool save_end(os_request_t *r)
{
    char part[PATH_MAX_];
    char old[PATH_MAX_];
    if (!part_name(r->save_path, ".part", part) || !part_name(r->save_path, ".bak", old)) {
        return false;
    }
    bool ok = fflush(r->out) == 0;
    ok = fsync(fileno(r->out)) == 0 && ok;
    ok = fclose(r->out) == 0 && ok;
    r->out = NULL;
    const bool had = ok && there(r->save_path);
    if (had) {
        remove(old);
        ok = rename(r->save_path, old) == 0;
    }
    if (ok && rename(part, r->save_path) == 0) {
        if (had) {
            remove(old);
        }
        return true;
    }
    if (had && !there(r->save_path)) {
        rename(old, r->save_path);
    }
    remove(part);
    return false;
}

/* --- the end of it ------------------------------------------------------------------- */

static void let_go(os_request_t *r, bool keep)
{
    if (r->conn && keep) {
        web_conn_keep(r->conn);
    } else {
        web_conn_drop(r->conn);
    }
    r->conn = NULL;
}

static bool over(const os_request_t *r)
{
    return r->state >= OS_REQUEST_DONE;
}

static void end(os_request_t *r, os_request_state_t state)
{
    if (r->out && state == OS_REQUEST_DONE && !save_end(r)) {
        state = OS_REQUEST_E_FILE;
    }
    save_abandon(r);
    if (r->in) {
        fclose(r->in);
        r->in = NULL;
    }
    let_go(r, state == OS_REQUEST_DONE && r->keep);
    ESP_LOGI(TAG, "%s: %s %s://%s: HTTP %d, %lld bytes, state %d", appload_running_id(), r->method,
        r->at.secure ? "https" : "http", r->at.host, r->status, (long long)r->received, (int)state);
    web_lock();
    r->state = state;
    web_unlock();
    web_moved(&r->job);
}

static os_request_state_t state_of(web_err_t err)
{
    switch (err) {
    case WEB_E_OFFLINE:
        return OS_REQUEST_E_OFFLINE;
    case WEB_E_DENIED:
        return OS_REQUEST_E_DENIED;
    case WEB_E_CONNECT:
        return OS_REQUEST_E_CONNECT;
    case WEB_E_CERT:
        return OS_REQUEST_E_CERT;
    case WEB_E_MEMORY:
        return OS_REQUEST_E_MEMORY;
    default:
        return OS_REQUEST_E_CUT;
    }
}

/* --- what comes: http_parser's callbacks ------------------------------------------------ */

static int fail(os_request_t *r, os_request_state_t why)
{
    r->failed = why;
    return 1; /* stops the parser */
}

static int on_begin(http_parser *p)
{
    os_request_t *r = p->data;
    web_heads_clear(&r->heads);
    r->heads_done = false;
    return 0;
}

static int on_field(http_parser *p, const char *at, size_t n)
{
    os_request_t *r = p->data;
    return r->heads_done || web_heads_add(&r->heads, false, at, n) ? 0 : 1; /* a trailer is let go */
}

static int on_value(http_parser *p, const char *at, size_t n)
{
    os_request_t *r = p->data;
    return r->heads_done || web_heads_add(&r->heads, true, at, n) ? 0 : 1;
}

/* A redirect that is followed: its URL goes to r->follow. 0, or fail(). */
static int redirect(os_request_t *r, int status)
{
    const char *to = web_heads_find(&r->heads, "Location", 0);
    const bool moves = status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
    if (!moves || !to || r->redirects < 0) {
        return 0;
    }
    if (r->redirects == 0) {
        return fail(r, OS_REQUEST_E_REDIRECT);
    }
    r->redirects--;
    r->follow = web_alloc(OS_REQUEST_URL_MAX);
    if (!r->follow) {
        return fail(r, OS_REQUEST_E_MEMORY);
    }
    return web_url_join(r->url, to, r->follow, OS_REQUEST_URL_MAX) ? 0 : fail(r, OS_REQUEST_E_REDIRECT);
}

/* Where this answer's body goes. 0, or fail(). */
static int choose_sink(os_request_t *r, int status, int64_t length)
{
    r->sink = r->want;
    if (r->sink == TO_FILE) {
        if (status < 200 || status > 299) {
            r->sink = TO_NOBODY; /* an error's page is not the file */
        } else if (!save_begin(r)) {
            return fail(r, OS_REQUEST_E_FILE);
        }
    } else if (r->sink == TO_MEMORY) {
        if (length > (int64_t)r->max) {
            return fail(r, OS_REQUEST_E_TOO_BIG);
        }
        r->text_cap = length >= 0 ? (size_t)length + 1 : 0;
        if (r->text_cap) {
            r->text = web_alloc(r->text_cap);
            if (!r->text) {
                return fail(r, OS_REQUEST_E_MEMORY);
            }
        }
    }
    return 0;
}

static int on_heads(http_parser *p)
{
    os_request_t *r = p->data;
    const int status = p->status_code;
    if (!web_heads_end(&r->heads)) {
        return fail(r, OS_REQUEST_E_MEMORY);
    }
    if (status == 101) {
        return fail(r, OS_REQUEST_E_CUT); /* nobody asked for another protocol */
    }
    if (status < 200) {
        return 0; /* "wait": the answer comes after it */
    }
    r->heads_done = true;
    const bool head = strcmp(r->method, "HEAD") == 0;
    if (redirect(r, status) != 0) {
        return 1;
    }
    if (r->follow) {
        r->sink = TO_NOBODY;
        return head;
    }
    const bool none = p->content_length == UINT64_MAX;
    const int64_t length = none ? -1 : (int64_t)p->content_length;
    if (!head && choose_sink(r, status, length) != 0) {
        return 1;
    }
    web_lock();
    r->status = status;
    r->length = length;
    r->state = OS_REQUEST_ANSWERING;
    web_unlock();
    web_moved(&r->job);
    return head; /* 1: a HEAD's answer has no body, whatever it says */
}

static bool to_memory(os_request_t *r, const char *at, size_t n)
{
    if (r->text_n + n > r->max) {
        r->failed = OS_REQUEST_E_TOO_BIG;
        return false;
    }
    if (r->text_n + n + 1 > r->text_cap) {
        size_t cap = r->text_cap ? r->text_cap * 2 : 4096;
        while (cap < r->text_n + n + 1) {
            cap *= 2;
        }
        char *bigger = web_alloc(cap);
        if (!bigger) {
            r->failed = OS_REQUEST_E_MEMORY;
            return false;
        }
        if (r->text) {
            memcpy(bigger, r->text, r->text_n);
            web_free(r->text);
        }
        r->text = bigger; /* the app does not look before the end */
        r->text_cap = cap;
    }
    memcpy(r->text + r->text_n, at, n);
    r->text_n += n;
    return true;
}

/* Locked. There is room: talk() reads no more than fits. */
static void to_ring(os_request_t *r, const char *at, size_t n)
{
    const size_t end = (r->ring_at + r->ring_n) % RING;
    const size_t first = n < RING - end ? n : RING - end;
    memcpy(r->ring + end, at, first);
    memcpy(r->ring, at + first, n - first);
    r->ring_n += n;
}

static int on_body(http_parser *p, const char *at, size_t n)
{
    os_request_t *r = p->data;
    if (r->sink == TO_NOBODY) {
        r->skipped += n;
        return 0;
    }
    if (r->sink == TO_FILE && fwrite(at, 1, n, r->out) != n) {
        return fail(r, OS_REQUEST_E_FILE);
    }
    if (r->sink == TO_MEMORY && !to_memory(r, at, n)) {
        return 1;
    }
    web_lock();
    if (r->sink == TO_APP) {
        to_ring(r, at, n);
    }
    r->received += (int64_t)n;
    web_unlock();
    if (r->sink == TO_APP) {
        web_moved(&r->job);
    }
    return 0;
}

static int on_whole(http_parser *p)
{
    os_request_t *r = p->data;
    if (p->status_code < 200) {
        return 0;
    }
    r->whole = true;
    r->keep = http_should_keep_alive(p) != 0;
    http_parser_pause(p, 1); /* nothing should follow */
    return 0;
}

static const http_parser_settings SETTINGS = {
    .on_message_begin = on_begin,
    .on_header_field = on_field,
    .on_header_value = on_value,
    .on_headers_complete = on_heads,
    .on_body = on_body,
    .on_message_complete = on_whole,
};

/* `n` 0 is the end of the connection. False when the answer cannot go on. */
static bool parse(os_request_t *r, const uint8_t *in, size_t n)
{
    const size_t used = http_parser_execute(&r->parser, &SETTINGS, (const char *)in, n);
    if (r->failed) {
        return false;
    }
    if (r->whole) {
        r->keep = r->keep && used == n && n;
        return true;
    }
    const enum http_errno e = HTTP_PARSER_ERRNO(&r->parser);
    if (e == HPE_OK && n) {
        return true;
    }
    ESP_LOGW(TAG, "%s: %s", r->at.host, n ? http_errno_description(e) : "the answer was cut short");
    r->failed = OS_REQUEST_E_CUT;
    return false;
}

/* --- what goes ------------------------------------------------------------------------------ */

/* The head, and the body from its beginning. */
static os_request_state_t compose(os_request_t *r)
{
    char host[WEB_HOST_MAX + 24] = "";
    char length[48] = "";
    if (!web_headers_have(r->headers, "Host")) {
        web_host_line(&r->at, host, sizeof host);
    }
    if (r->body_path && !r->in) {
        r->in = fopen(r->body_path, "rb");
        if (!r->in || fseek(r->in, 0, SEEK_END) != 0) {
            return OS_REQUEST_E_FILE;
        }
        r->in_size = ftell(r->in);
        if (r->in_size < 0) {
            return OS_REQUEST_E_FILE;
        }
    }
    if (r->in && fseek(r->in, 0, SEEK_SET) != 0) {
        return OS_REQUEST_E_FILE;
    }
    const bool usual = !strcmp(r->method, "GET") || !strcmp(r->method, "HEAD") || !strcmp(r->method, "DELETE") ||
                       !strcmp(r->method, "OPTIONS");
    if (r->in_size || !usual) {
        snprintf(length, sizeof length, "Content-Length: %lld\r\n", (long long)r->in_size);
    }
    const char *agent = web_headers_have(r->headers, "User-Agent") ? "" : "User-Agent: aether/1.0\r\n";
    const char *accept = web_headers_have(r->headers, "Accept") ? "" : "Accept: */*\r\n";
    const char *slash = r->at.path[0] == '/' ? "" : "/";
    static const char FORM[] = "%s %s%s HTTP/1.1\r\n%s%s%s%s%s\r\n";
    const size_t cap = sizeof FORM + strlen(r->method) + strlen(r->at.path) + strlen(host) + strlen(agent) +
                       strlen(accept) + strlen(r->headers) + strlen(length);
    web_free(r->head);
    r->head = web_alloc(cap);
    if (!r->head) {
        return OS_REQUEST_E_MEMORY;
    }
    r->tx_n = (size_t)snprintf(
        r->head, cap, FORM, r->method, slash, r->at.path, host, agent, accept, r->headers, length);
    r->tx = (const uint8_t *)r->head;
    r->tx_body = false;
    web_lock();
    r->sent = 0;
    web_unlock();
    return OS_REQUEST_BUSY;
}

/* The next bytes to send are at r->tx; false when a file fails. */
static bool more_to_send(os_request_t *r)
{
    if (r->tx_n || r->sent >= r->in_size) {
        return true;
    }
    r->tx_body = true;
    if (r->body) {
        r->tx = r->body;
        r->tx_n = (size_t)r->in_size;
        return true;
    }
    const int64_t left = r->in_size - r->sent;
    r->tx_n = left < (int64_t)sizeof r->chunk ? (size_t)left : sizeof r->chunk;
    r->tx = r->chunk;
    return fread(r->chunk, 1, r->tx_n, r->in) == r->tx_n;
}

/* False when the request has failed. */
static bool send_some(os_request_t *r, uint32_t now, bool *again)
{
    for (int i = 0; i < WEB_TURNS && !r->deaf; i++) {
        if (!more_to_send(r)) {
            r->failed = OS_REQUEST_E_FILE;
            return false;
        }
        if (!r->tx_n) {
            return true;
        }
        const int n = web_conn_write(r->conn, r->tx, r->tx_n < WEB_TX ? r->tx_n : WEB_TX);
        if (n <= 0) {
            /* It may have answered before it stopped listening: 413, 401... */
            r->deaf = n == 0 || errno != EWOULDBLOCK;
            return true;
        }
        r->tx += n;
        r->tx_n -= (size_t)n;
        r->moved = now;
        if (r->tx_body) {
            web_lock();
            r->sent += n;
            web_unlock();
        }
    }
    *again |= !r->deaf && (r->tx_n || r->sent < r->in_size);
    return true;
}

/* --- the conversation ------------------------------------------------------------------------- */

static size_t room(os_request_t *r)
{
    if (r->want != TO_APP || !r->heads_done || r->sink != TO_APP) {
        return WEB_RX; /* the ring is empty and larger */
    }
    web_lock();
    const size_t n = RING - r->ring_n;
    web_unlock();
    return n < WEB_RX ? n : WEB_RX;
}

static bool idempotent(const os_request_t *r)
{
    return strcmp(r->method, "POST") != 0 && strcmp(r->method, "PATCH") != 0;
}

/* False when the request has failed. */
static bool receive_some(os_request_t *r, uint32_t now, bool *again)
{
    for (int i = 0; i < WEB_TURNS; i++) {
        const size_t n = room(r);
        if (!n) {
            r->moved = now; /* it is the app that keeps silent */
            return true;
        }
        const int got = web_conn_read(r->conn, web_rx(), n);
        if (got < 0 && errno == EWOULDBLOCK) {
            return true;
        }
        r->answered |= got > 0;
        if (got < 0) {
            r->failed = OS_REQUEST_E_CUT;
            return false;
        }
        r->moved = now;
        if (!parse(r, web_rx(), (size_t)got)) {
            return false;
        }
        if (r->whole || r->skipped > SKIP_MAX) {
            return true;
        }
    }
    *again = true;
    return true;
}

static void begin_again(os_request_t *r, uint32_t now)
{
    http_parser_init(&r->parser, HTTP_RESPONSE);
    r->parser.data = r;
    web_heads_clear(&r->heads);
    r->heads_done = r->answered = r->whole = r->keep = r->deaf = false;
    r->skipped = 0;
    r->failed = OS_REQUEST_BUSY;
    r->moved = now;
}

/* The next request of a redirect. */
static os_request_state_t follow(os_request_t *r)
{
    const int status = r->parser.status_code;
    char *url = r->follow;
    r->follow = NULL;
    web_url_t to;
    if (!web_url_parse(url, "http", "https", &to) || (r->at.secure && !to.secure)) {
        web_free(url);
        return OS_REQUEST_E_REDIRECT;
    }
    if (!web_same_origin(&r->at, &to)) {
        web_headers_strip(r->headers);
        web_free(r->tls); /* a pin or a key is for the server it was given for */
        r->tls = NULL;
    }
    web_free(r->url);
    r->url = url;
    r->at = to;
    const bool post = strcmp(r->method, "POST") == 0;
    if ((status == 303 && strcmp(r->method, "HEAD") != 0) || ((status == 301 || status == 302) && post)) {
        strlcpy(r->method, "GET", sizeof r->method);
        web_free(r->body);
        web_free(r->body_path);
        r->body = NULL;
        r->body_path = NULL;
        r->in_size = 0;
        if (r->in) {
            fclose(r->in);
            r->in = NULL;
        }
    }
    r->fresh = false;
    return OS_REQUEST_BUSY;
}

/* A kept connection that the server had let go of. */
static bool try_fresh(os_request_t *r)
{
    if (r->failed != OS_REQUEST_E_CUT || !r->conn->reused || r->answered || !idempotent(r)) {
        return false;
    }
    r->fresh = true;
    let_go(r, false);
    return true;
}

static bool talk(os_request_t *r, uint32_t now)
{
    bool again = false;
    if (!send_some(r, now, &again) || !receive_some(r, now, &again)) {
        if (try_fresh(r)) {
            return true;
        }
        end(r, r->failed);
        return false;
    }
    if (r->follow && (r->whole || r->skipped > SKIP_MAX)) {
        let_go(r, r->whole && r->keep && !r->deaf && !r->tx_n && r->sent >= r->in_size);
        const os_request_state_t s = follow(r);
        if (s != OS_REQUEST_BUSY) {
            end(r, s);
        }
        return s == OS_REQUEST_BUSY;
    }
    if (r->whole) {
        r->keep = r->keep && !r->deaf && !r->tx_n && r->sent >= r->in_size;
        if (r->text) {
            r->text[r->text_n] = '\0';
        }
        end(r, OS_REQUEST_DONE);
        return false;
    }
    return again;
}

static bool step(web_job_t *j, uint32_t now)
{
    os_request_t *r = (os_request_t *)j;
    web_lock();
    const bool idle = over(r) || j->closed;
    web_unlock();
    if (idle) {
        return false;
    }
    if (!r->conn) {
        r->conn = web_conn_take(&r->at, r->tls, r->fresh);
        if (!r->conn) {
            return false; /* its turn will come */
        }
        begin_again(r, now);
        const os_request_state_t s = compose(r);
        if (s != OS_REQUEST_BUSY) {
            end(r, s);
            return false;
        }
    }
    r->conn->want = 0;
    const int up = web_conn_up(r->conn, r->tls);
    bool again = false;
    if (up < 0) {
        end(r, state_of(r->conn->err));
        return false;
    }
    if (up > 0) {
        again = talk(r, now);
    } else {
        again = r->conn->again;
    }
    if (r->conn && now - r->moved > r->timeout_ms) {
        end(r, web_offline() ? OS_REQUEST_E_OFFLINE : OS_REQUEST_E_TIMEOUT);
    }
    return again;
}

/* --- as a job ------------------------------------------------------------------------------------ */

static bool finished(const web_job_t *j)
{
    (void)j;
    return true;
}

static bool ready(const web_job_t *j)
{
    const os_request_t *r = (const os_request_t *)j;
    return over(r) || r->ring_n;
}

static void request_free(web_job_t *j)
{
    os_request_t *r = (os_request_t *)j;
    if (r->conn) {
        let_go(r, false);
    }
    save_abandon(r);
    if (r->in) {
        fclose(r->in);
    }
    web_heads_clear(&r->heads);
    void *const blocks[] = {
        r->url, r->headers, r->tls, r->body, r->body_path, r->save_path, r->ring, r->text, r->follow, r->head};
    for (size_t i = 0; i < sizeof blocks / sizeof blocks[0]; i++) {
        web_free(blocks[i]);
    }
    web_free(r);
}

static const web_kind_t KIND = {.step = step, .finished = finished, .ready = ready, .free = request_free};

/* --- the API ----------------------------------------------------------------------------------------- */

static char *copy(const char *s)
{
    const size_t n = strlen(s) + 1;
    char *p = web_alloc(n);
    return p ? memcpy(p, s, n) : NULL;
}

static bool refused(const char *why)
{
    ESP_LOGW(TAG, "refused: %s", why);
    return false;
}

static bool valid(const os_request_cfg_t *c)
{
    if (!c->url || strlen(c->url) >= OS_REQUEST_URL_MAX) {
        return refused("no URL, or one too long");
    }
    if ((c->body && c->body_path) || (!c->body && c->body_len)) {
        return refused("one body, from memory or from a file");
    }
    if (c->max > OS_REQUEST_MAX || c->body_len > OS_REQUEST_MAX) {
        return refused("more memory than OS_REQUEST_MAX");
    }
    if (c->save_path && c->max) {
        return refused("the answer goes to a file or to memory");
    }
    /* A CONNECT is not a request, and lower case is another method. */
    const size_t n = c->method ? strlen(c->method) : 0;
    if (c->method && (!n || n >= sizeof((os_request_t *)0)->method || strcmp(c->method, "CONNECT") == 0 ||
                         strspn(c->method, "ABCDEFGHIJKLMNOPQRSTUVWXYZ-") != n)) {
        return refused("the method is not valid");
    }
    return true;
}

static bool fill(os_request_t *r, const os_request_cfg_t *c)
{
    r->url = copy(c->url);
    if (!r->url || !web_url_parse(r->url, "http", "https", &r->at)) {
        return false;
    }
    r->headers = web_headers_copy(c->headers, c->user, c->password);
    if (!r->headers || !web_tls_copy(c->tls, false, &r->tls)) {
        return false;
    }
    const bool sends = c->body || c->body_path;
    const char *usual = sends ? "POST" : "GET";
    strlcpy(r->method, c->method ? c->method : usual, sizeof r->method);
    if (c->body) {
        r->body = web_alloc(c->body_len ? c->body_len : 1);
        if (!r->body) {
            return false;
        }
        memcpy(r->body, c->body, c->body_len);
        r->in_size = (int64_t)c->body_len;
    }
    if (c->body_path) {
        r->body_path = copy(c->body_path);
        if (!r->body_path) {
            return false;
        }
    }
    r->want = TO_APP;
    if (c->save_path) {
        r->want = TO_FILE;
        r->save_path = copy(c->save_path);
    } else if (c->max) {
        r->want = TO_MEMORY;
        r->max = c->max;
    } else {
        r->ring = web_alloc(RING);
    }
    r->timeout_ms = c->timeout_ms > 0 ? (uint32_t)c->timeout_ms : TIMEOUT_MS;
    r->redirects = c->redirects ? c->redirects : REDIRECTS;
    r->length = -1;
    return r->want == TO_MEMORY || (r->want == TO_FILE ? r->save_path != NULL : r->ring != NULL);
}

os_request_t *os_request_open(const os_request_cfg_t *cfg)
{
    if (!cfg || cfg->size < sizeof cfg->size) {
        return NULL;
    }
    os_request_cfg_t c = {0};
    memcpy(&c, cfg, cfg->size < sizeof c ? cfg->size : sizeof c);
    os_request_t *r = valid(&c) ? web_calloc(sizeof *r) : NULL;
    if (r && !(fill(r, &c) && web_job_start(&r->job, &KIND))) {
        request_free(&r->job);
        r = NULL;
    }
    return r;
}

os_request_state_t os_request_info(os_request_t *r, os_request_info_t *out)
{
    os_request_info_t now = {.state = OS_REQUEST_E_MEMORY, .length = -1};
    if (web_job_enter((web_job_t *)r, &KIND)) {
        now.state = r->state;
        now.status = r->status;
        now.length = r->length;
        now.received = r->received;
        now.sent = r->sent;
        web_job_leave();
    }
    if (out && out->size >= sizeof out->size) {
        now.size = out->size;
        memcpy(out, &now, out->size < sizeof now ? out->size : sizeof now);
    }
    return now.state;
}

const char *os_request_header(os_request_t *r, const char *name, int index)
{
    const char *value = NULL;
    if (name && web_job_enter((web_job_t *)r, &KIND)) {
        if (r->status) { /* the headers are whole, and stay */
            value = web_heads_find(&r->heads, name, index);
        }
        web_job_leave();
    }
    return value;
}

const char *os_request_url(os_request_t *r)
{
    const char *url = NULL;
    if (web_job_enter((web_job_t *)r, &KIND)) {
        url = r->status ? r->url : NULL;
        web_job_leave();
    }
    return url;
}

const char *os_request_body(os_request_t *r, size_t *len)
{
    const char *text = NULL;
    size_t n = 0;
    if (web_job_enter((web_job_t *)r, &KIND)) {
        if (r->state == OS_REQUEST_DONE && r->want == TO_MEMORY) {
            text = r->text ? r->text : "";
            n = r->text_n;
        }
        web_job_leave();
    }
    if (len) {
        *len = n;
    }
    return text;
}

int os_request_read(os_request_t *r, void *buf, size_t n)
{
    if (!buf || !web_job_enter((web_job_t *)r, &KIND)) {
        errno = appload_net_closing() ? ECONNABORTED : EINVAL;
        return -1;
    }
    int got = -1;
    const size_t take = r->ring_n < n ? r->ring_n : n;
    if (take) {
        if (r->ring_n == RING) {
            web_wake(); /* the server was being held back */
        }
        const size_t first = take < RING - r->ring_at ? take : RING - r->ring_at;
        memcpy(buf, r->ring + r->ring_at, first);
        memcpy((uint8_t *)buf + first, r->ring, take - first);
        r->ring_at = (r->ring_at + take) % RING;
        r->ring_n -= take;
        got = (int)take;
    } else if (r->state == OS_REQUEST_DONE) {
        got = 0;
    }
    const bool failed = r->state > OS_REQUEST_DONE;
    web_job_leave();
    if (got < 0) {
        errno = failed ? EIO : EWOULDBLOCK;
    }
    return got;
}

bool os_request_wait(os_request_t *r, int ms)
{
    return web_job_wait((web_job_t *)r, &KIND, ms);
}

void os_request_close(os_request_t *r)
{
    web_job_close((web_job_t *)r, &KIND);
}

size_t os_request_escape(const char *text, char *out, size_t cap)
{
    static const char HEX[] = "0123456789ABCDEF";
    size_t n = 0;
    size_t end = 0; /* of the last character that fits whole */
    for (const unsigned char *p = (const unsigned char *)text; *p; p++) {
        const bool plain = (*p >= '0' && *p <= '9') || (*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') ||
                           strchr("-._~", *p) != NULL;
        const char coded[3] = {plain ? (char)*p : '%', HEX[*p >> 4], HEX[*p & 15]};
        const size_t len = plain ? 1 : 3;
        if (end == n && n + len < cap) {
            memcpy(out + n, coded, len);
            end = n + len;
        }
        n += len;
    }
    if (cap) {
        out[end] = '\0';
    }
    return n;
}
