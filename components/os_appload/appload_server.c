/* os_server.h: an HTTP/1.1 server (RFC 9110, 9112) as jobs of appload_web.c.
 *
 * One job listens and one more is each connection, which serves one request
 * after another: it reads a request whole, puts it in the server's list, and
 * waits for the app to answer. What the app reads of it does not change from
 * os_server_next() until its answer, so the task leaves it alone meanwhile, even
 * when the other end has gone. */
#include "os_server.h"

#include <arpa/inet.h>
#include <errno.h>
#include <inttypes.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/poll.h>
#include <sys/stat.h>
#include <unistd.h>

#include "esp_log.h"
#include "esp_random.h"
#include "http_parser.h"

#include "appload_net.h"
#include "appload_private.h"
#include "appload_web.h"
#include "appload_wsframe.h"
#include "os_storage.h"

static const char *TAG = "os_server";

#define PORT       8080
#define BODY_MAX   (64 * 1024)
#define TARGET_MAX 2048
#define QUEUE_MAX  (64 * 1024) /* of an answer in pieces */
#define FILE_READ  (16 * 1024) /* at a time from the card */
#define SILENCE_MS 15000       /* in the middle of a request, or between two */
#define REQUEST_MS 30000       /* for its headers, however slowly they come */
#define STUCK_MS   30000       /* nobody takes the answer */
#define ANSWER_MS  30000
#define PORT_MS    2000 /* for a server just closed to let go of the port */
#define LINGER_MS  1000 /* so that a refusal is read before the connection ends */
#define FAREWELL_MS 2000

typedef struct chunk {
    struct chunk *next;
    size_t len, at;
    char bytes[];
} chunk_t;

typedef enum {
    READING = 0, /* a request, or waiting for one */
    READY,       /* in the server's list */
    GIVEN,       /* to the app */
    STREAMING,   /* the app writes the answer */
    ANSWERING,   /* it is all here: it only has to be sent */
    HANDOVER,    /* it is a WebSocket now */
    CLOSING,     /* sent: the other end reads it */
    GONE,
} stage_t;

struct os_server_call {
    web_job_t job;
    os_server_t *server; /* it outlives its calls */
    web_conn_t *conn;
    char from[16];

    /* Locked. */
    stage_t stage;
    bool given; /* the app has not answered yet: what it reads stays */
    os_server_call_t *next_ready;
    chunk_t *out, *out_last;
    size_t unsent;
    char *file;       /* the answer is this file, */
    char *file_heads; /*   with these headers */
    os_ws_t *ws;

    /* The request: the task's while it is READING, then nobody writes it. */
    http_parser parser;
    char *target;
    size_t target_n;
    char *path;
    const char *query; /* into `target` */
    web_heads_t heads;
    char *body;
    size_t body_n, body_cap;
    FILE *spool;
    char *spool_path;
    int64_t spool_n;
    bool whole;
    int refusal; /* the status to refuse it with */
    atomic_bool keep; /* another request may follow */
    bool old;    /* HTTP/1.0 */
    bool head_only;

    /* The task's. */
    uint8_t *in; /* read and not used: WEB_RX bytes */
    size_t in_n;
    bool eof;
    FILE *fp;
    int64_t fp_left;
    uint32_t moved; /* when something last went or came */
    uint32_t since; /* when this stage of it began */
};

struct os_server {
    web_job_t job;
    uint16_t port;
    char *auth; /* the value the Authorization header must have, or NULL */
    size_t max;
    char *spool_dir;
    int64_t spool_max;
    uint32_t answer_ms;
    bool any_origin;

    /* Locked. */
    os_server_state_t state;
    os_server_call_t *ready;
    uint16_t guests;
    uint32_t calls;

    /* The task's. */
    web_conn_t *door;
    os_server_call_t *in[WEB_SERVED];
    uint32_t end_at;
};

static char *copy(const char *s)
{
    const size_t n = strlen(s) + 1;
    char *p = web_alloc(n);
    return p ? memcpy(p, s, n) : NULL;
}

/* --- what goes out ---------------------------------------------------------------------- */

static chunk_t *chunk_new(size_t len)
{
    chunk_t *c = web_alloc(sizeof *c + len + 1);
    if (c) {
        *c = (chunk_t){.len = len};
    }
    return c;
}

/* Locked. */
static void queue(os_server_call_t *g, chunk_t *c)
{
    if (g->out_last) {
        g->out_last->next = c;
    } else {
        g->out = c;
    }
    g->out_last = c;
    g->unsent += c->len;
}

static void chunks_free(os_server_call_t *g)
{
    while (g->out) {
        chunk_t *c = g->out;
        g->out = c->next;
        web_free(c);
    }
    g->out_last = NULL;
    g->unsent = 0;
}

static const char *reason(int status)
{
    static const struct {
        int status;
        const char *text;
    } REASONS[] = {{101, "Switching Protocols"}, {200, "OK"}, {201, "Created"}, {202, "Accepted"},
        {204, "No Content"}, {206, "Partial Content"}, {301, "Moved Permanently"}, {302, "Found"},
        {303, "See Other"}, {304, "Not Modified"}, {307, "Temporary Redirect"}, {308, "Permanent Redirect"},
        {400, "Bad Request"}, {401, "Unauthorized"}, {403, "Forbidden"}, {404, "Not Found"},
        {405, "Method Not Allowed"}, {408, "Request Timeout"}, {409, "Conflict"}, {413, "Content Too Large"},
        {414, "URI Too Long"}, {415, "Unsupported Media Type"}, {416, "Range Not Satisfiable"},
        {422, "Unprocessable Content"}, {429, "Too Many Requests"}, {431, "Request Header Fields Too Large"},
        {500, "Internal Server Error"}, {501, "Not Implemented"}, {503, "Service Unavailable"},
        {505, "HTTP Version Not Supported"}};
    for (size_t i = 0; i < sizeof REASONS / sizeof REASONS[0]; i++) {
        if (REASONS[i].status == status) {
            return REASONS[i].text;
        }
    }
    return "Status";
}

/* An answer of that status has no body, nor says how long it is (RFC 9110 §8.6). */
static bool bare(int status)
{
    return status < 200 || status == 204 || status == 304;
}

#define IN_PIECES (-1)
#define TILL_END  (-2)

/* The status line and the headers, with room for `body` bytes after them.
 * `lines` are whole ones. */
static chunk_t *compose(int status, const char *lines, const char *more, int64_t length, bool keep, size_t body)
{
    char framing[48] = "";
    if (length == IN_PIECES) {
        strlcpy(framing, "Transfer-Encoding: chunked\r\n", sizeof framing);
    } else if (length >= 0 && !bare(status)) {
        snprintf(framing, sizeof framing, "Content-Length: %" PRId64 "\r\n", length);
    }
    static const char FORM[] = "HTTP/1.1 %d %s\r\n%s%s%sConnection: %s\r\n\r\n";
    const char *text = reason(status);
    const size_t cap = sizeof FORM + 8 + strlen(text) + strlen(lines) + strlen(more) + strlen(framing) + 16;
    chunk_t *c = chunk_new(cap + body);
    if (c) {
        c->len = (size_t)snprintf(
            c->bytes, cap, FORM, status, text, lines, more, framing, keep ? "keep-alive" : "close");
    }
    return c;
}

/* --- the end of a connection ------------------------------------------------------------- */

static void request_clear(os_server_call_t *g)
{
    void *const blocks[] = {g->target, g->path, g->body, g->file, g->file_heads};
    for (size_t i = 0; i < sizeof blocks / sizeof blocks[0]; i++) {
        web_free(blocks[i]);
    }
    g->target = g->path = g->body = g->file = g->file_heads = NULL;
    g->query = NULL;
    g->target_n = g->body_n = g->body_cap = 0;
    web_heads_clear(&g->heads);
    if (g->spool) {
        fclose(g->spool);
        g->spool = NULL;
    }
    if (g->spool_path) {
        unlink(g->spool_path); /* unless the app has moved it */
        web_free(g->spool_path);
        g->spool_path = NULL;
    }
    g->spool_n = 0;
    if (g->fp) {
        fclose(g->fp);
        g->fp = NULL;
    }
    g->whole = false;
    g->refusal = 0;
}

/* Locked. */
static void unlist(os_server_call_t *g)
{
    for (os_server_call_t **pp = &g->server->ready; *pp; pp = &(*pp)->next_ready) {
        if (*pp == g) {
            *pp = g->next_ready;
            break;
        }
    }
}

static void hang_up(os_server_call_t *g)
{
    web_conn_drop(g->conn);
    g->conn = NULL;
    web_lock();
    if (g->stage == READY) {
        unlist(g);
    }
    g->stage = GONE;
    chunks_free(g);
    web_unlock();
}

/* The job ends once the app does not hold it. */
static void bury(os_server_call_t *g)
{
    os_server_t *s = g->server;
    web_lock();
    const bool over = !g->given || s->job.closed;
    if (over) {
        g->job.closed = true;
        s->guests--;
    }
    web_unlock();
    for (int i = 0; over && i < WEB_SERVED; i++) {
        if (s->in[i] == g) {
            s->in[i] = NULL;
        }
    }
}

/* `now` is the turn's, as everywhere: a later one would make this the longest wait. */
static void begin_request(os_server_call_t *g, uint32_t now)
{
    request_clear(g);
    http_parser_init(&g->parser, HTTP_REQUEST);
    g->parser.data = g;
    g->since = g->moved = now;
    web_lock();
    g->stage = READING;
    web_unlock();
}

/* The firmware's own answer. The connection ends with it: what was left of the
 * request is not read. */
static void refuse(os_server_call_t *g, int status)
{
    char text[48];
    const int n = snprintf(text, sizeof text, "%d %s\n", status, reason(status));
    chunk_t *c = compose(status, "Content-Type: text/plain\r\n",
        status == 401 ? "WWW-Authenticate: Basic realm=\"aether\", charset=\"UTF-8\"\r\n" : "", n, false, (size_t)n);
    if (!c) {
        hang_up(g);
        return;
    }
    if (!g->head_only) {
        memcpy(c->bytes + c->len, text, (size_t)n);
        c->len += (size_t)n;
    }
    ESP_LOGI(TAG, "%s: refused %s with %d", appload_running_id(), g->from, status);
    web_lock();
    if (g->stage == READY) {
        unlist(g);
    }
    g->keep = false;
    g->stage = ANSWERING;
    queue(g, c);
    web_unlock();
}

/* --- a request that comes ------------------------------------------------------------------- */

static int refused(os_server_call_t *g, int status)
{
    g->refusal = status;
    return 1;
}

static int on_url(http_parser *p, const char *at, size_t n)
{
    os_server_call_t *g = p->data;
    if (g->target_n + n >= TARGET_MAX) {
        return refused(g, 414);
    }
    if (!g->target) {
        g->target = web_alloc(TARGET_MAX);
        if (!g->target) {
            return refused(g, 503);
        }
    }
    memcpy(g->target + g->target_n, at, n);
    g->target_n += n;
    g->target[g->target_n] = '\0';
    return 0;
}

static int on_field(http_parser *p, const char *at, size_t n)
{
    os_server_call_t *g = p->data;
    return web_heads_add(&g->heads, false, at, n) ? 0 : refused(g, 431);
}

static int on_value(http_parser *p, const char *at, size_t n)
{
    os_server_call_t *g = p->data;
    return web_heads_add(&g->heads, true, at, n) ? 0 : refused(g, 431);
}

/* In the same time whatever is wrong with it. */
static bool same_secret(const char *a, const char *b)
{
    const size_t n = strlen(b);
    uint8_t diff = strlen(a) != n;
    for (size_t i = 0; i < n && a[i]; i++) {
        diff |= (uint8_t)(a[i] ^ b[i]);
    }
    return diff == 0;
}

/* Whether this may be an order from a page of another site: a browser says
 * whose page asks. Reading is harmless, as that page is not shown the answer;
 * a WebSocket is not, as it is. */
static bool foreign(const os_server_call_t *g)
{
    const char *origin = web_heads_find(&g->heads, "Origin", 0);
    const bool reads = g->parser.method == HTTP_GET || g->parser.method == HTTP_HEAD || g->parser.method == HTTP_OPTIONS;
    if (!origin || g->server->any_origin || (reads && !web_heads_find(&g->heads, "Upgrade", 0))) {
        return false;
    }
    const char *host = web_heads_find(&g->heads, "Host", 0);
    const char *at = strstr(origin, "://");
    return !host || !at || strcasecmp(at + 3, host) != 0;
}

static bool has_length(const http_parser *p)
{
    return p->content_length != 0 && p->content_length != UINT64_MAX;
}

static int64_t body_limit(const os_server_t *s)
{
    return s->spool_dir && s->spool_max > (int64_t)s->max ? s->spool_max : (int64_t)s->max;
}

static int on_heads(http_parser *p)
{
    os_server_call_t *g = p->data;
    const os_server_t *s = g->server;
    if (!web_heads_end(&g->heads)) {
        return refused(g, 431);
    }
    g->old = p->http_major == 1 && p->http_minor == 0;
    g->keep = http_should_keep_alive(p) != 0;
    g->head_only = p->method == HTTP_HEAD;
    if (p->http_major != 1) {
        return refused(g, 505);
    }
    if (p->method == HTTP_CONNECT) {
        return refused(g, 501);
    }
    if ((!g->old && !web_heads_find(&g->heads, "Host", 0)) || web_heads_find(&g->heads, "Host", 1)) {
        return refused(g, 400);
    }
    const char *auth = web_heads_find(&g->heads, "Authorization", 0);
    if (s->auth && !same_secret(auth ? auth : "", s->auth)) {
        return refused(g, 401);
    }
    if (foreign(g)) {
        return refused(g, 403);
    }
    if (has_length(p) && p->content_length > (uint64_t)body_limit(s)) {
        return refused(g, 413);
    }
    const char *expect = web_heads_find(&g->heads, "Expect", 0);
    if (expect && !g->old && strcasecmp(expect, "100-continue") == 0) {
        static const char GO_ON[] = "HTTP/1.1 100 Continue\r\n\r\n";
        chunk_t *c = chunk_new(sizeof GO_ON - 1);
        if (c) {
            memcpy(c->bytes, GO_ON, sizeof GO_ON - 1);
            web_lock();
            queue(g, c);
            web_unlock();
        }
    }
    return 0;
}

static bool spool_open(os_server_call_t *g)
{
    const os_server_t *s = g->server;
    const size_t cap = strlen(s->spool_dir) + 20;
    g->spool_path = web_alloc(cap);
    if (!g->spool_path) {
        return false;
    }
    snprintf(g->spool_path, cap, "%s/up%08" PRIx32 ".tmp", s->spool_dir, esp_random());
    if (os_storage_ensure_parent(g->spool_path)) {
        g->spool = fopen(g->spool_path, "wb");
    }
    if (g->spool && g->body_n) {
        g->spool_n = (int64_t)fwrite(g->body, 1, g->body_n, g->spool);
        if (g->spool_n != (int64_t)g->body_n) {
            return false;
        }
    }
    web_free(g->body);
    g->body = NULL;
    g->body_cap = 0;
    return g->spool != NULL;
}

static bool body_room(os_server_call_t *g, size_t need)
{
    if (need < g->body_cap) {
        return true;
    }
    size_t cap = g->body_cap ? g->body_cap * 2 : 1024;
    cap = cap > need + 1 ? cap : need + 1;
    char *bigger = web_alloc(cap);
    if (!bigger) {
        return false;
    }
    if (g->body) {
        memcpy(bigger, g->body, g->body_n);
        web_free(g->body);
    }
    g->body = bigger;
    g->body_cap = cap;
    return true;
}

static int on_body(http_parser *p, const char *at, size_t n)
{
    os_server_call_t *g = p->data;
    const os_server_t *s = g->server;
    const bool large = g->body_n + n > s->max || (has_length(p) && p->content_length + n > s->max);
    if (!g->spool && large) {
        if (body_limit(s) <= (int64_t)s->max) {
            return refused(g, 413);
        }
        if (!spool_open(g)) {
            return refused(g, 503);
        }
    }
    if (g->spool) {
        if (g->spool_n + (int64_t)n > body_limit(s)) {
            return refused(g, 413);
        }
        g->spool_n += (int64_t)n;
        return fwrite(at, 1, n, g->spool) == n ? 0 : refused(g, 503);
    }
    if (!body_room(g, g->body_n + n)) {
        return refused(g, 503);
    }
    memcpy(g->body + g->body_n, at, n);
    g->body_n += n;
    return 0;
}

static int on_whole(http_parser *p)
{
    os_server_call_t *g = p->data;
    g->whole = true;
    http_parser_pause(p, 1); /* what follows is another request */
    return 0;
}

static const http_parser_settings SETTINGS = {.on_url = on_url, .on_header_field = on_field,
    .on_header_value = on_value, .on_headers_complete = on_heads, .on_body = on_body, .on_message_complete = on_whole};

static int hex(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    c |= 0x20;
    return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

/* %XX, and "+" in a form's values. The length it needs; -1 when it is not valid. */
static int decode(const char *in, size_t n, bool form, char *out, size_t cap)
{
    size_t made = 0;
    for (size_t i = 0; i < n; i++) {
        char c = in[i];
        if (c == '%') {
            const int hi = i + 2 < n ? hex(in[i + 1]) : -1;
            const int lo = hi >= 0 ? hex(in[i + 2]) : -1;
            if (lo < 0 || !(hi | lo)) {
                return -1;
            }
            c = (char)(hi << 4 | lo);
            i += 2;
        } else if (c == '+' && form) {
            c = ' ';
        }
        if (made + 1 < cap) {
            out[made] = c;
        }
        made++;
    }
    if (cap) {
        out[made < cap ? made : cap - 1] = '\0';
    }
    return (int)made;
}

/* The path and the query out of the target, which may be a whole URL. */
static bool split_target(os_server_call_t *g)
{
    char *at = g->target;
    if (!at) {
        return false;
    }
    if (*at != '/' && strcmp(at, "*") != 0) {
        at = strstr(at, "://");
        at = at ? strpbrk(at + 3, "/?") : NULL;
        if (!at) {
            return false;
        }
    }
    char *query = strchr(at, '?');
    const size_t n = query ? (size_t)(query - at) : strlen(at);
    g->query = query ? query + 1 : "";
    g->path = web_alloc(n + 2);
    if (!g->path) {
        return false;
    }
    if (!n) {
        memcpy(g->path, "/", 2);
        return true;
    }
    return decode(at, n, false, g->path, n + 1) >= 0;
}

/* The request is here: the app's turn. */
static void hand(os_server_call_t *g, uint32_t now)
{
    if (g->spool) {
        const bool ok = fclose(g->spool) == 0;
        g->spool = NULL;
        if (!ok) {
            refuse(g, 503);
            return;
        }
    }
    if (!split_target(g) || (!g->body && !g->spool_path && !body_room(g, 0))) {
        refuse(g, 400);
        return;
    }
    if (g->body) {
        g->body[g->body_n] = '\0';
    }
    g->since = now;
    os_server_t *s = g->server;
    web_lock();
    g->stage = READY;
    g->next_ready = NULL;
    os_server_call_t **pp = &s->ready;
    while (*pp) {
        pp = &(*pp)->next_ready;
    }
    *pp = g;
    s->calls++;
    web_unlock();
    web_moved(&s->job);
}

/* Uses what was read, up to the end of a request. */
static void feed(os_server_call_t *g, uint32_t now)
{
    const size_t used = http_parser_execute(&g->parser, &SETTINGS, (const char *)g->in, g->in_n);
    const enum http_errno e = HTTP_PARSER_ERRNO(&g->parser);
    if (g->refusal || (e != HPE_OK && e != HPE_PAUSED)) {
        refuse(g, g->refusal ? g->refusal : 400);
        return;
    }
    g->in_n -= used;
    memmove(g->in, g->in + used, g->in_n);
    if (g->whole) {
        hand(g, now);
    }
}

/* Reads what there is room for. False when the connection broke. */
static bool fill(os_server_call_t *g, uint32_t now, bool *again)
{
    if (g->eof || g->in_n == WEB_RX) {
        return true;
    }
    const int got = web_conn_read(g->conn, g->in + g->in_n, WEB_RX - g->in_n);
    if (got < 0) {
        return errno == EWOULDBLOCK;
    }
    g->eof = got == 0;
    if (got > 0) {
        g->in_n += (size_t)got;
        g->moved = now;
        *again = true;
    }
    return true;
}

/* --- the answer that goes ----------------------------------------------------------------------- */

static const char *type_of(const char *path)
{
    static const struct {
        const char *end, *type;
    } TYPES[] = {{"html", "text/html; charset=utf-8"}, {"htm", "text/html; charset=utf-8"},
        {"css", "text/css; charset=utf-8"}, {"js", "text/javascript; charset=utf-8"},
        {"json", "application/json"}, {"txt", "text/plain; charset=utf-8"}, {"csv", "text/csv; charset=utf-8"},
        {"svg", "image/svg+xml"}, {"png", "image/png"}, {"jpg", "image/jpeg"}, {"jpeg", "image/jpeg"},
        {"gif", "image/gif"}, {"webp", "image/webp"}, {"ico", "image/x-icon"}, {"mp3", "audio/mpeg"},
        {"wav", "audio/wav"}, {"mp4", "video/mp4"}, {"pdf", "application/pdf"}, {"wasm", "application/wasm"},
        {"gpx", "application/gpx+xml"}};
    const char *dot = strrchr(path, '.');
    for (size_t i = 0; dot && i < sizeof TYPES / sizeof TYPES[0]; i++) {
        if (strcasecmp(dot + 1, TYPES[i].end) == 0) {
            return TYPES[i].type;
        }
    }
    return "application/octet-stream";
}

/* One range (RFC 9110 §14): 1 with *from and *n; 0 when all of it is to be
 * sent; -1 when there is no such part. */
static int part_of(const os_server_call_t *g, int64_t size, int64_t *from, int64_t *n)
{
    const char *r = web_heads_find(&g->heads, "Range", 0);
    long long a = 0;
    long long b = 0;
    int used = 0;
    if (!r || g->parser.method != HTTP_GET || web_heads_find(&g->heads, "If-Range", 0)) {
        return 0;
    }
    if (sscanf(r, "bytes=-%lld%n", &b, &used) == 1 && used && !r[used]) {
        a = b < size ? size - b : 0;
        if (b <= 0 || !size) {
            return -1;
        }
        b = size - 1;
    } else if (sscanf(r, "bytes=%lld-%lld%n", &a, &b, &used) == 2 && used && !r[used] && a >= 0) {
        if (b < a) {
            return 0;
        }
    } else {
        used = 0;
        if (sscanf(r, "bytes=%lld-%n", &a, &used) != 1 || !used || r[used] || a < 0) {
            return 0;
        }
        b = size - 1;
    }
    if (a >= size) {
        return -1;
    }
    *from = a;
    *n = (b < size ? b : size - 1) - a + 1;
    return 1;
}

/* The app answered with a file. False when there is no memory. */
static bool open_file(os_server_call_t *g)
{
    struct stat st;
    char more[160] = "";
    int status = 200;
    int64_t size = 0;
    int64_t from = 0;
    int64_t n = 0;
    if (stat(g->file, &st) == 0 && S_ISREG(st.st_mode)) {
        g->fp = fopen(g->file, "rb");
        size = n = (int64_t)st.st_size;
    }
    if (!g->fp) {
        status = 404;
    } else {
        const int part = part_of(g, size, &from, &n);
        int at = 0;
        if (part > 0) {
            status = 206;
            at = snprintf(more, sizeof more, "Content-Range: bytes %" PRId64 "-%" PRId64 "/%" PRId64 "\r\n", from,
                from + n - 1, size);
        } else if (part < 0) {
            status = 416;
            n = 0;
            at = snprintf(more, sizeof more, "Content-Range: bytes */%" PRId64 "\r\n", size);
        }
        at += snprintf(more + at, sizeof more - (size_t)at, "Accept-Ranges: bytes\r\n");
        if (!web_headers_have(g->file_heads, "Content-Type")) {
            snprintf(more + at, sizeof more - (size_t)at, "Content-Type: %s\r\n", type_of(g->file));
        }
        if (from && fseek(g->fp, (long)from, SEEK_SET) != 0) {
            return false;
        }
    }
    chunk_t *c = compose(status, status == 404 ? "" : g->file_heads, more, n, g->keep, 0);
    if (!c) {
        return false;
    }
    if (g->fp && (g->head_only || !n)) {
        fclose(g->fp);
        g->fp = NULL;
    }
    g->fp_left = n;
    web_free(g->file);
    g->file = NULL;
    web_lock();
    queue(g, c);
    web_unlock();
    return true;
}

/* The next piece of the file. False when it cannot be read: what was promised
 * will not come, so the connection must end. */
static bool read_file(os_server_call_t *g)
{
    const size_t n = g->fp_left < (int64_t)FILE_READ ? (size_t)g->fp_left : FILE_READ;
    chunk_t *c = chunk_new(n);
    if (!c || fread(c->bytes, 1, n, g->fp) != n) {
        web_free(c);
        return false;
    }
    g->fp_left -= (int64_t)n;
    if (!g->fp_left) {
        fclose(g->fp);
        g->fp = NULL;
    }
    web_lock();
    queue(g, c);
    web_unlock();
    return true;
}

/* False when the connection broke; *empty when nothing waits to go. */
static bool send_some(os_server_call_t *g, uint32_t now, bool *again, bool *empty)
{
    *empty = false;
    for (int i = 0; i < WEB_TURNS; i++) {
        web_lock(); /* only this task takes them out, so the first one stays */
        chunk_t *c = g->out;
        web_unlock();
        if (!c) {
            if (!g->fp) {
                *empty = true;
                return true;
            }
            if (!read_file(g)) {
                return false;
            }
            continue;
        }
        const size_t n = c->len - c->at;
        const int sent = n ? web_conn_write(g->conn, c->bytes + c->at, n < WEB_TX ? n : WEB_TX) : 0;
        if (n && sent <= 0) {
            return sent < 0 && errno == EWOULDBLOCK;
        }
        g->moved = now;
        web_lock();
        c->at += (size_t)sent;
        g->unsent -= (size_t)sent;
        const bool whole = c->at == c->len;
        if (whole) {
            g->out = c->next;
            g->out_last = g->out ? g->out_last : NULL;
        }
        web_unlock();
        if (whole) {
            web_free(c);
        }
    }
    *again = true;
    return true;
}

/* The answer has gone whole. */
static void answered(os_server_call_t *g, uint32_t now)
{
    web_lock();
    const bool held = g->given;
    web_unlock();
    if (held || (g->eof && !g->in_n)) {
        g->keep = false;
    }
    if (g->keep) {
        begin_request(g, now);
        return;
    }
    /* Ended with something unread, the other end would lose the answer: it is
     * told that there is no more, and given a moment. */
    NET(shutdown)(g->conn->fd, SHUT_WR);
    g->since = now;
    web_lock();
    g->stage = CLOSING;
    web_unlock();
}

/* --- a connection's turn ---------------------------------------------------------------------------- */

static void read_turn(os_server_call_t *g, uint32_t now, bool *again)
{
    if (!g->in_n && !fill(g, now, again)) {
        hang_up(g);
        return;
    }
    if (g->in_n) {
        *again = true;
        feed(g, now);
        return;
    }
    if (g->eof) {
        hang_up(g);
        return;
    }
    const bool begun = g->target != NULL;
    const bool heads = !g->body && !g->spool; /* those that send a letter at a time hold a place */
    if (now - g->moved > SILENCE_MS || (begun && heads && now - g->since > REQUEST_MS)) {
        if (begun) {
            refuse(g, 408);
        } else {
            hang_up(g);
        }
    }
}

/* The app has it, or is about to. */
static void wait_turn(os_server_call_t *g, stage_t stage, uint32_t now, bool *again)
{
    if (!fill(g, now, again) || (stage == STREAMING && g->eof)) {
        hang_up(g);
        return;
    }
    if (stage != STREAMING && now - g->since > g->server->answer_ms) {
        refuse(g, 503);
    }
}

static void linger_turn(os_server_call_t *g, uint32_t now, bool *again)
{
    g->in_n = 0;
    if (!fill(g, now, again) || g->eof || now - g->since > LINGER_MS) {
        hang_up(g);
    }
}

/* Whether the server that it came to has closed, and its time is up. */
static bool evicted(const os_server_call_t *g, stage_t stage, uint32_t now)
{
    const os_server_t *s = g->server;
    web_lock();
    const bool closed = s->job.closed;
    web_unlock();
    return closed && (stage != ANSWERING || (s->end_at && (int32_t)(now - s->end_at) >= 0));
}

static bool guest_step(web_job_t *j, uint32_t now)
{
    os_server_call_t *g = (os_server_call_t *)j;
    web_lock();
    stage_t stage = g->stage;
    const bool closed = j->closed;
    web_unlock();
    if (closed) {
        return false;
    }
    if (stage == HANDOVER) {
        web_ws_join(g->ws, g->conn, g->in, g->in_n);
        g->conn = NULL;
        hang_up(g);
    } else if (stage != GONE && evicted(g, stage, now)) {
        hang_up(g);
    }
    if (!g->conn) {
        bury(g);
        return false;
    }
    bool again = false;
    bool empty = false;
    g->conn->want = 0;
    if (stage == ANSWERING && g->file && !open_file(g)) {
        hang_up(g);
        return true;
    }
    if (!send_some(g, now, &again, &empty)) {
        hang_up(g);
        return true;
    }
    if (!empty && now - g->moved > STUCK_MS) {
        hang_up(g);
        return true;
    }
    if (stage == READING) {
        read_turn(g, now, &again);
    } else if (stage == READY || stage == GIVEN || stage == STREAMING) {
        wait_turn(g, stage, now, &again);
    } else if (stage == ANSWERING && empty) {
        answered(g, now);
        again = true;
    } else if (stage == CLOSING) {
        linger_turn(g, now, &again);
    }
    return again || !g->conn;
}

static bool guest_finished(const web_job_t *j)
{
    return ((const os_server_call_t *)j)->conn == NULL;
}

static bool guest_ready(const web_job_t *j)
{
    (void)j;
    return true;
}

static void guest_free(web_job_t *j)
{
    os_server_call_t *g = (os_server_call_t *)j;
    web_conn_drop(g->conn);
    chunks_free(g);
    request_clear(g);
    web_free(g->in);
    web_free(g);
}

static const web_kind_t GUEST = {
    .step = guest_step, .finished = guest_finished, .ready = guest_ready, .free = guest_free, .inner = true};

/* --- the one that listens ------------------------------------------------------------------------------ */

static void set_state(os_server_t *s, os_server_state_t state)
{
    web_lock();
    s->state = state;
    web_unlock();
    web_moved(&s->job);
}

static void open_door(os_server_t *s, uint32_t now)
{
    if (!web_conn_room()) {
        set_state(s, OS_SERVER_E_MEMORY);
        return;
    }
    uint16_t port = s->port;
    const int fd = appload_net_door(&port);
    if (fd >= 0) {
        s->door = web_conn_adopt(fd);
        web_lock();
        s->port = port;
        web_unlock();
        ESP_LOGI(TAG, "%s: listening on port %u", appload_running_id(), port);
        set_state(s, OS_SERVER_LISTENING);
        return;
    }
    if (errno == EADDRINUSE) {
        s->end_at = s->end_at ? s->end_at : now + PORT_MS;
        if ((int32_t)(now - s->end_at) >= 0) {
            ESP_LOGW(TAG, "port %u is in use", port);
            set_state(s, OS_SERVER_E_PORT);
        }
    } else if (errno == EACCES) {
        set_state(s, appload_running_uses("server") ? OS_SERVER_STOPPED : OS_SERVER_E_DENIED);
    } else {
        ESP_LOGW(TAG, "port %u: errno %d", port, errno);
        set_state(s, OS_SERVER_E_MEMORY);
    }
}

/* Where to put one more, or -1. A guest whose connection has ended keeps its
 * place until its own turn, so a free connection is not enough. */
static int place_for_one(const os_server_t *s)
{
    int place = 0;
    while (place < WEB_SERVED && s->in[place]) {
        place++;
    }
    return place < WEB_SERVED && web_conn_room() ? place : -1;
}

static void welcome(os_server_t *s, int place, int fd, const struct sockaddr_in *from, uint32_t now)
{
    os_server_call_t *g = web_calloc(sizeof *g);
    if (g) {
        g->in = web_alloc(WEB_RX);
        g->server = s;
        inet_ntop(AF_INET, &from->sin_addr, g->from, sizeof g->from);
    }
    if (!g || !g->in || !web_job_add(&g->job, &GUEST)) {
        appload_net_hang_up(fd);
        if (g) {
            web_free(g->in);
            web_free(g);
        }
        return;
    }
    g->conn = web_conn_adopt(fd);
    s->in[place] = g;
    begin_request(g, now);
    web_lock();
    s->guests++;
    web_unlock();
}

/* Somebody waits outside and there is no place: the one who has said nothing
 * for longest leaves. Browsers keep several connections open in case. */
static void make_place(os_server_t *s, uint32_t now)
{
    os_server_call_t *idle = NULL;
    web_lock();
    for (int i = 0; i < WEB_SERVED; i++) {
        os_server_call_t *g = s->in[i];
        if (g && g->conn && g->stage == READING && !g->target && !g->in_n &&
            (!idle || now - g->moved > now - idle->moved)) {
            idle = g;
        }
    }
    web_unlock();
    if (idle && now - idle->moved > 200) {
        hang_up(idle);
    }
}

static bool server_step(web_job_t *j, uint32_t now)
{
    os_server_t *s = (os_server_t *)j;
    web_lock();
    const bool closed = j->closed;
    const os_server_state_t state = s->state;
    web_unlock();
    if (closed) {
        if (s->door) {
            web_conn_drop(s->door);
            s->door = NULL;
            s->end_at = now + FAREWELL_MS;
        }
        return false;
    }
    if (state == OS_SERVER_STARTING) {
        open_door(s, now);
        return true;
    }
    if (!s->door) {
        return false;
    }
    s->door->want = 0;
    bool any = false;
    for (int place; (place = place_for_one(s)) >= 0;) {
        struct sockaddr_in from;
        const int fd = appload_net_let_in(s->door->fd, &from);
        if (fd >= 0) {
            welcome(s, place, fd, &from, now);
            any = true;
            continue;
        }
        if (errno == EBADF) {
            web_conn_drop(s->door);
            s->door = NULL;
            set_state(s, OS_SERVER_STOPPED);
        } else if (errno == EWOULDBLOCK || errno == EAGAIN) {
            s->door->want = POLLIN;
        }
        return any;
    }
    if (appload_net_knocks(s->door->fd)) {
        make_place(s, now);
    }
    return any;
}

static bool server_finished(const web_job_t *j)
{
    const os_server_t *s = (const os_server_t *)j;
    return !s->door && !s->guests; /* only this task changes them */
}

static bool server_ready(const web_job_t *j)
{
    const os_server_t *s = (const os_server_t *)j;
    return s->ready || s->state > OS_SERVER_LISTENING;
}

static void server_free(web_job_t *j)
{
    os_server_t *s = (os_server_t *)j;
    web_conn_drop(s->door);
    web_free(s->auth);
    web_free(s->spool_dir);
    web_free(s);
}

static const web_kind_t SERVER = {
    .step = server_step, .finished = server_finished, .ready = server_ready, .free = server_free};

/* --- the API: the server ------------------------------------------------------------------------------------- */

static bool set_up(os_server_t *s, const os_server_cfg_t *c)
{
    if (c->user) {
        /* "Authorization: Basic ...\r\n", whose value is what must come. */
        char *line = web_headers_copy(NULL, c->user, c->password);
        if (!line) {
            return false;
        }
        line[strlen(line) - 2] = '\0';
        s->auth = copy(strchr(line, ' ') + 1);
        web_free(line);
        if (!s->auth) {
            return false;
        }
    }
    if (c->spool_dir) {
        s->spool_dir = copy(c->spool_dir);
        if (!s->spool_dir) {
            return false;
        }
    }
    s->port = c->port ? c->port : PORT;
    s->max = c->max ? c->max : BODY_MAX;
    s->spool_max = c->spool_max;
    s->answer_ms = c->answer_ms > 0 ? (uint32_t)c->answer_ms : ANSWER_MS;
    s->any_origin = c->any_origin;
    return true;
}

os_server_t *os_server_open(const os_server_cfg_t *cfg)
{
    if (!cfg || cfg->size < sizeof cfg->size) {
        return NULL;
    }
    os_server_cfg_t c = {0};
    memcpy(&c, cfg, cfg->size < sizeof c ? cfg->size : sizeof c);
    if (c.max > OS_SERVER_BODY_MAX) {
        ESP_LOGW(TAG, "refused: `max` above OS_SERVER_BODY_MAX");
        return NULL;
    }
    os_server_t *s = web_calloc(sizeof *s);
    if (s && !(set_up(s, &c) && web_job_start(&s->job, &SERVER))) {
        server_free(&s->job);
        s = NULL;
    }
    return s;
}

os_server_state_t os_server_info(os_server_t *s, os_server_info_t *out)
{
    os_server_info_t now = {.state = OS_SERVER_E_MEMORY};
    if (web_job_enter((web_job_t *)s, &SERVER)) {
        now.state = s->state;
        now.port = s->port;
        now.guests = s->guests;
        now.calls = s->calls;
        web_job_leave();
    }
    if (out && out->size >= sizeof out->size) {
        now.size = out->size;
        memcpy(out, &now, out->size < sizeof now ? out->size : sizeof now);
    }
    return now.state;
}

os_server_call_t *os_server_next(os_server_t *s)
{
    if (!web_job_enter((web_job_t *)s, &SERVER)) {
        return NULL;
    }
    os_server_call_t *g = s->ready;
    if (g) {
        s->ready = g->next_ready;
        g->stage = GIVEN;
        g->given = true;
    }
    web_job_leave();
    return g;
}

bool os_server_wait(os_server_t *s, int ms)
{
    return web_job_wait((web_job_t *)s, &SERVER, ms);
}

void os_server_close(os_server_t *s)
{
    web_job_close((web_job_t *)s, &SERVER);
}

/* --- the API: the question ---------------------------------------------------------------------------------------- */

/* Whether the app has it: what it reads then does not change. */
static bool mine(os_server_call_t *q)
{
    if (!web_job_enter((web_job_t *)q, &GUEST)) {
        return false;
    }
    const bool given = q->given;
    web_job_leave();
    return given;
}

const char *os_server_method(os_server_call_t *q)
{
    return mine(q) ? http_method_str((enum http_method)q->parser.method) : NULL;
}

const char *os_server_path(os_server_call_t *q)
{
    return mine(q) ? q->path : NULL;
}

const char *os_server_from(os_server_call_t *q)
{
    return mine(q) ? q->from : NULL;
}

const char *os_server_header(os_server_call_t *q, const char *name, int index)
{
    return name && mine(q) ? web_heads_find(&q->heads, name, index) : NULL;
}

const char *os_server_body(os_server_call_t *q, size_t *len)
{
    const bool ok = mine(q) && q->body;
    if (len) {
        *len = ok ? q->body_n : 0;
    }
    return ok ? q->body : NULL;
}

const char *os_server_body_path(os_server_call_t *q)
{
    return mine(q) ? q->spool_path : NULL;
}

/* In "a=1&b=2". */
static int value_in(const char *text, const char *name, char *out, size_t cap)
{
    char key[128];
    while (text && *text) {
        const size_t len = strcspn(text, "&");
        const size_t k = strcspn(text, "=&");
        const int n = decode(text, k, true, key, sizeof key);
        if (n >= 0 && (size_t)n < sizeof key && strcmp(key, name) == 0) {
            const char *v = text + k + (k < len);
            return decode(v, len - (size_t)(v - text), true, out, cap);
        }
        text += len + (text[len] == '&');
    }
    return -1;
}

int os_server_value(os_server_call_t *q, const char *name, char *out, size_t cap)
{
    if (!name || (cap && !out) || !mine(q)) {
        return -1;
    }
    static const char FORM[] = "application/x-www-form-urlencoded";
    int n = value_in(q->query, name, out, cap);
    const char *type = web_heads_find(&q->heads, "Content-Type", 0);
    if (n < 0 && q->body && type && strncasecmp(type, FORM, sizeof FORM - 1) == 0) {
        n = value_in(q->body, name, out, cap);
    }
    if (n < 0 && cap) {
        out[0] = '\0';
    }
    return n;
}

/* --- the API: the answer ---------------------------------------------------------------------------------------------- */

/* The call ends for the app: what it had read may go. With `next`, and `c` to
 * send, unless nobody waits for it any more; `c` is taken either way. */
static bool settle(os_server_call_t *q, stage_t next, chunk_t *c, char *file, char *file_heads)
{
    bool ok = false;
    if (web_job_enter((web_job_t *)q, &GUEST)) {
        ok = q->given && q->stage == GIVEN && (c || file);
        if (ok) {
            if (c) {
                queue(q, c);
            }
            q->file = file;
            q->file_heads = file_heads;
            q->stage = next;
        } else if (q->given && q->stage == GIVEN) {
            q->stage = ANSWERING; /* no memory: it ends without an answer */
            q->keep = false;
        }
        q->given = ok && next == STREAMING;
        web_wake();
        web_job_leave();
    }
    if (!ok) {
        web_free(c);
        web_free(file);
        web_free(file_heads);
    }
    return ok;
}

/* The app's headers, or its mistake as an answer: the call must not hang. */
static char *lines_of(const char *const *headers, int *status)
{
    char *lines = web_headers_copy(headers, NULL, NULL);
    if (!lines || *status < 200 || *status > 599) {
        web_free(lines);
        *status = 500;
        lines = web_headers_copy(NULL, NULL, NULL);
    }
    return lines;
}

bool os_server_reply(os_server_call_t *q, int status, const char *const *headers, const void *body, size_t len)
{
    if (!mine(q)) {
        return false;
    }
    char *lines = lines_of(headers, &status);
    if (len > OS_SERVER_BODY_MAX || (len && !body)) {
        ESP_LOGW(TAG, "an answer from memory is OS_SERVER_BODY_MAX bytes at most");
        status = 500;
        len = 0;
    }
    if (bare(status)) {
        len = 0;
    }
    const size_t carried = q->head_only ? 0 : len;
    chunk_t *c = lines ? compose(status, lines, "", (int64_t)len, q->keep, carried) : NULL;
    web_free(lines);
    if (c && carried) {
        memcpy(c->bytes + c->len, body, carried);
        c->len += carried;
    }
    return settle(q, ANSWERING, c, NULL, NULL);
}

bool os_server_reply_file(os_server_call_t *q, const char *path, const char *const *headers)
{
    if (!mine(q)) {
        return false;
    }
    int status = 200;
    char *lines = lines_of(headers, &status);
    char *file = path && lines && status == 200 ? copy(path) : NULL;
    if (!file) {
        web_free(lines);
        return os_server_reply(q, 500, NULL, NULL, 0);
    }
    return settle(q, ANSWERING, NULL, file, lines);
}

/* No name that begins with a dot, "." and ".." among them, and nothing a file
 * system may read otherwise. */
static bool plain_path(const char *path)
{
    if (path[0] != '/') {
        return false;
    }
    for (const char *p = path; *p; p++) {
        if ((*p == '/' && p[1] == '.') || *p == '\\' || *p == ':' || (unsigned char)*p < ' ') {
            return false;
        }
    }
    return true;
}

bool os_server_reply_from(os_server_call_t *q, const char *dir)
{
    const char *path = os_server_path(q);
    if (!path) {
        return false;
    }
    if (q->parser.method != HTTP_GET && q->parser.method != HTTP_HEAD) {
        static const char *const ALLOW[] = {"Allow: GET, HEAD", NULL};
        return os_server_reply(q, 405, ALLOW, NULL, 0);
    }
    if (!dir || !plain_path(path)) {
        return os_server_reply(q, 404, NULL, NULL, 0);
    }
    const size_t cap = strlen(dir) + strlen(path) + sizeof "index.html";
    char *file = web_alloc(cap);
    if (!file) {
        return os_server_reply(q, 503, NULL, NULL, 0);
    }
    snprintf(file, cap, "%s%s%s", dir, path, path[strlen(path) - 1] == '/' ? "index.html" : "");
    const bool ok = os_server_reply_file(q, file, NULL);
    web_free(file);
    return ok;
}

bool os_server_begin(os_server_call_t *q, int status, const char *const *headers)
{
    if (!mine(q)) {
        return false;
    }
    char *lines = lines_of(headers, &status);
    if (q->old) {
        q->keep = false; /* it ends where the connection does */
    }
    chunk_t *c = lines ? compose(status, lines, "", q->old ? TILL_END : IN_PIECES, q->keep, 0) : NULL;
    web_free(lines);
    return settle(q, STREAMING, c, NULL, NULL);
}

bool os_server_write(os_server_call_t *q, const void *data, size_t len)
{
    errno = ECONNRESET;
    if (!mine(q)) {
        return false;
    }
    if (len > QUEUE_MAX) {
        errno = EMSGSIZE;
        return false;
    }
    chunk_t *c = NULL;
    if (len && !q->head_only) {
        c = chunk_new(len + 16);
        if (!c) {
            errno = ENOMEM;
            return false;
        }
        const int n = q->old ? 0 : snprintf(c->bytes, 16, "%zx\r\n", len);
        memcpy(c->bytes + n, data, len);
        memcpy(c->bytes + (size_t)n + len, "\r\n", 2);
        c->len = (size_t)n + len + (q->old ? 0 : 2);
    }
    bool ok = false;
    int why = ECONNRESET;
    if (web_job_enter((web_job_t *)q, &GUEST)) {
        if (q->stage == STREAMING) {
            ok = !c || !q->unsent || q->unsent + c->len <= QUEUE_MAX;
            why = EWOULDBLOCK;
        }
        if (ok && c) {
            queue(q, c);
            web_wake();
        }
        web_job_leave();
    }
    if (!ok) {
        web_free(c);
        errno = why;
    }
    return ok;
}

void os_server_end(os_server_call_t *q)
{
    static const char LAST[] = "0\r\n\r\n";
    if (!mine(q)) {
        return;
    }
    const bool framed = !q->old && !q->head_only;
    chunk_t *c = framed ? chunk_new(sizeof LAST - 1) : NULL;
    if (c) {
        memcpy(c->bytes, LAST, sizeof LAST - 1);
    }
    if (web_job_enter((web_job_t *)q, &GUEST)) {
        if (q->stage == STREAMING) {
            q->stage = ANSWERING;
            if (c) {
                queue(q, c);
                c = NULL;
            } else if (framed) {
                q->keep = false;
            }
        } else if (q->stage == GIVEN) { /* without os_server_begin(): there is no answer */
            q->stage = ANSWERING;
            q->keep = false;
        }
        q->given = false;
        web_wake();
        web_job_leave();
    }
    web_free(c);
}

/* Whether `word` is in a header that is a list, "a, b". */
static bool lists(os_server_call_t *q, const char *name, const char *word, bool exact)
{
    const size_t n = strlen(word);
    const char *at;
    for (int i = 0; (at = web_heads_find(&q->heads, name, i)); i++) {
        while (*at) {
            at += strspn(at, ", \t");
            const size_t len = strcspn(at, ", \t");
            if (n && len == n && (exact ? strncmp(at, word, n) : strncasecmp(at, word, n)) == 0) {
                return true;
            }
            at += len;
        }
    }
    return false;
}

os_ws_t *os_server_ws(os_server_call_t *q, const char *protocol, size_t max)
{
    char accept[29];
    if (!mine(q) || max > OS_WS_MAX) {
        return NULL;
    }
    const char *key = web_heads_find(&q->heads, "Sec-WebSocket-Key", 0);
    if (q->parser.method != HTTP_GET || q->old || !key || strlen(key) != 24 ||
        !lists(q, "Upgrade", "websocket", false) || !lists(q, "Connection", "upgrade", false) ||
        !lists(q, "Sec-WebSocket-Version", "13", true) ||
        (protocol && !lists(q, "Sec-WebSocket-Protocol", protocol, true)) || !ws_accept(key, accept)) {
        return NULL;
    }
    static const char FORM[] = "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                               "Sec-WebSocket-Accept: %s\r\n%s%s%s\r\n";
    const size_t cap = sizeof FORM + sizeof accept + 32 + (protocol ? strlen(protocol) : 0);
    char *head = web_alloc(cap);
    if (head) {
        snprintf(head, cap, FORM, accept, protocol ? "Sec-WebSocket-Protocol: " : "", protocol ? protocol : "",
            protocol ? "\r\n" : "");
    }
    os_ws_t *w = web_ws_guest(head, q->from, protocol, max);
    if (!w) {
        return NULL;
    }
    bool ok = false;
    if (web_job_enter((web_job_t *)q, &GUEST)) {
        ok = q->stage == GIVEN;
        if (ok) {
            q->ws = w;
            q->stage = HANDOVER;
        }
        q->given = false;
        web_wake();
        web_job_leave();
    }
    if (!ok) {
        web_ws_join(w, NULL, NULL, 0); /* they have gone meanwhile: it says so */
    }
    return w;
}
