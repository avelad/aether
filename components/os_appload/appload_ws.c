/* os_ws.h: a WebSocket (RFC 6455) as a job of appload_web.c, at either end.
 *
 * Messages wait in two lists, both locked: those to send, already framed, and
 * those that came. No extension is offered, so nothing is compressed. */
#include "os_ws.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "esp_log.h"
#include "esp_random.h"
#include "http_parser.h"
#include "mbedtls/base64.h"

#include "appload_net.h"
#include "appload_private.h"
#include "appload_web.h"
#include "appload_wsframe.h"

static const char *TAG = "os_ws";

#define TIMEOUT_MS 15000
#define PING_S     30
#define LONGEST    (64 * 1024)
#define GOODBYE_MS 2000 /* to send what is left and hear the server's goodbye */
#define NO_CODE    1005

typedef struct frame {
    struct frame *next;
    size_t len, at;
    uint8_t bytes[];
} frame_t;

typedef struct msg {
    struct msg *next;
    char *data;
    size_t len;
    bool text;
} msg_t;

struct os_ws {
    web_job_t job;

    char *url;
    web_url_t at;
    char *headers;
    char *protocols;
    web_tls_t *tls;
    size_t max;
    uint32_t timeout_ms;
    uint32_t ping_ms; /* 0: never */

    /* What the app sees. Locked. */
    os_ws_state_t state;
    int status;
    int code;
    char reason[124];
    char protocol[32];
    frame_t *out, *out_last;
    size_t unsent;
    msg_t *in, *in_last;
    size_t waiting;
    msg_t *taken; /* the one os_ws_next() gave last */

    /* The task's. */
    bool guest;    /* it came to a server of the app's: ours is the server's end */
    bool awaiting; /* web_ws_join() is still to come. Locked. */
    uint8_t *early; /* what came with the request */
    size_t early_n;
    web_conn_t *conn;
    http_parser parser;
    web_heads_t heads;
    bool shaken;   /* it is a WebSocket now */
    char *head;    /* the request */
    size_t head_n, head_at;
    char key[25];
    ws_rx_t rx;
    bool begun;    /* the first frame is partly sent */
    bool heard_bye;
    bool said_bye;
    bool deaf;     /* what still comes is only read so that our goodbye arrives */
    bool shut;     /* deaf, and it has been told that we say no more */
    bool ending;   /* nothing more is read for the app */
    uint32_t end_at;
    uint32_t heard; /* when something last came */
    bool pinged;
    uint32_t pinged_at;
};

/* --- frames to send -------------------------------------------------------------------- */

static frame_t *frame_new(bool guest, uint8_t op, const void *data, size_t len)
{
    frame_t *f = web_alloc(sizeof *f + WS_HEAD_MAX + len);
    if (f) {
        uint8_t key[4];
        esp_fill_random(key, sizeof key);
        f->next = NULL;
        f->at = 0;
        f->len = ws_frame(f->bytes, op, data, len, guest ? NULL : key);
    }
    return f;
}

/* Locked. */
static void queue(os_ws_t *w, frame_t *f)
{
    if (w->out_last) {
        w->out_last->next = f;
    } else {
        w->out = f;
    }
    w->out_last = f;
    w->unsent += f->len;
}

/* Ahead of the messages, but never in the middle of a frame. Locked. */
static void queue_first(os_ws_t *w, frame_t *f)
{
    if (!w->out || (w->begun && w->out == w->out_last)) {
        queue(w, f);
        return;
    }
    frame_t **at = w->begun ? &w->out->next : &w->out;
    f->next = *at;
    *at = f;
    w->unsent += f->len;
}

static void control(os_ws_t *w, uint8_t op, const void *data, size_t len)
{
    frame_t *f = frame_new(w->guest, op, data, len);
    if (f) {
        web_lock();
        if (op == WS_OP_CLOSE) {
            queue(w, f);
        } else {
            queue_first(w, f);
        }
        web_unlock();
    }
}

static void say_bye(os_ws_t *w, int code)
{
    if (!w->said_bye) {
        w->said_bye = true;
        const uint8_t bytes[2] = {(uint8_t)(code >> 8), (uint8_t)code};
        control(w, WS_OP_CLOSE, bytes, code == NO_CODE ? 0 : 2);
    }
}

static void frames_free(os_ws_t *w)
{
    while (w->out) {
        frame_t *f = w->out;
        w->out = f->next;
        web_free(f);
    }
    w->out_last = NULL;
    w->unsent = 0;
}

/* --- the end of it ------------------------------------------------------------------------ */

static void hang_up(os_ws_t *w)
{
    web_conn_drop(w->conn);
    w->conn = NULL;
    web_lock();
    frames_free(w);
    web_unlock();
}

/* It is over for the app; the first reason stays. */
static void over(os_ws_t *w, os_ws_state_t state, int code, const uint8_t *reason, size_t n)
{
    web_lock();
    const bool first = w->state < OS_WS_CLOSED;
    if (first) {
        w->state = state;
        w->code = code;
        n = n < sizeof w->reason ? n : sizeof w->reason - 1;
        if (n) {
            memcpy(w->reason, reason, n);
        }
        w->reason[n] = '\0';
    }
    web_unlock();
    if (first) {
        ESP_LOGI(TAG, "%s: %s: HTTP %d, code %d, state %d", appload_running_id(), w->at.host, w->status, code,
            (int)state);
        web_moved(&w->job);
    }
}

static void broken(os_ws_t *w, os_ws_state_t state)
{
    over(w, state, 0, NULL, 0);
    hang_up(w);
}

/* What is queued may still go, and the server's goodbye come. */
static void wind_up(os_ws_t *w, uint32_t now)
{
    if (!w->ending) {
        w->ending = true;
        w->end_at = now + GOODBYE_MS;
    }
}

static os_ws_state_t state_of(web_err_t err)
{
    switch (err) {
    case WEB_E_OFFLINE:
        return OS_WS_E_OFFLINE;
    case WEB_E_DENIED:
        return OS_WS_E_DENIED;
    case WEB_E_CONNECT:
        return OS_WS_E_CONNECT;
    case WEB_E_CERT:
        return OS_WS_E_CERT;
    case WEB_E_MEMORY:
        return OS_WS_E_MEMORY;
    default:
        return OS_WS_E_CUT;
    }
}

/* --- becoming a WebSocket (§4) --------------------------------------------------------------- */

static int on_field(http_parser *p, const char *at, size_t n)
{
    return web_heads_add(&((os_ws_t *)p->data)->heads, false, at, n) ? 0 : 1;
}

static int on_value(http_parser *p, const char *at, size_t n)
{
    return web_heads_add(&((os_ws_t *)p->data)->heads, true, at, n) ? 0 : 1;
}

static int on_heads(http_parser *p)
{
    os_ws_t *w = p->data;
    web_lock();
    w->status = p->status_code;
    web_unlock();
    return web_heads_end(&w->heads) ? 2 : 1; /* 2: what follows is not HTTP */
}

static const http_parser_settings SETTINGS = {
    .on_header_field = on_field, .on_header_value = on_value, .on_headers_complete = on_heads};

/* Whether `word` is in a "a, b" list. */
static bool listed(const char *list, const char *word, bool exact)
{
    const size_t n = strlen(word);
    while (list && *list) {
        list += strspn(list, ", \t");
        const size_t len = strcspn(list, ", \t");
        if (len == n && n && (exact ? strncmp(list, word, n) : strncasecmp(list, word, n)) == 0) {
            return true;
        }
        list += len;
    }
    return false;
}

static bool agreed(os_ws_t *w)
{
    char expected[29];
    const char *accept = web_heads_find(&w->heads, "Sec-WebSocket-Accept", 0);
    const char *protocol = web_heads_find(&w->heads, "Sec-WebSocket-Protocol", 0);
    if (w->status != 101 || !listed(web_heads_find(&w->heads, "Upgrade", 0), "websocket", false) ||
        !listed(web_heads_find(&w->heads, "Connection", 0), "upgrade", false) || !accept ||
        !ws_accept(w->key, expected) || strcmp(accept, expected) != 0 ||
        web_heads_find(&w->heads, "Sec-WebSocket-Extensions", 0)) {
        return false;
    }
    if (protocol) {
        if (!listed(w->protocols, protocol, true) || strlen(protocol) >= sizeof w->protocol) {
            return false;
        }
        web_lock();
        strlcpy(w->protocol, protocol, sizeof w->protocol);
        web_unlock();
    }
    return true;
}

/* Bytes of the answer: how many it took, or -1 when it is not one. */
static int shake(os_ws_t *w, const uint8_t *in, size_t n)
{
    const size_t used = http_parser_execute(&w->parser, &SETTINGS, (const char *)in, n);
    if (HTTP_PARSER_ERRNO(&w->parser) != HPE_OK) {
        return -1;
    }
    if (!w->parser.upgrade) {
        return (int)used;
    }
    if (!agreed(w)) {
        return -1;
    }
    w->shaken = true;
    web_lock();
    w->state = OS_WS_OPEN;
    web_unlock();
    web_moved(&w->job);
    return (int)used;
}

static bool compose(os_ws_t *w)
{
    uint8_t nonce[16];
    size_t n = 0;
    char host[WEB_HOST_MAX + 24] = "";
    esp_fill_random(nonce, sizeof nonce);
    if (mbedtls_base64_encode((uint8_t *)w->key, sizeof w->key, &n, nonce, sizeof nonce) != 0) {
        return false;
    }
    if (!web_headers_have(w->headers, "Host")) {
        web_host_line(&w->at, host, sizeof host);
    }
    static const char FORM[] = "GET %s%s HTTP/1.1\r\n%s%s%sConnection: Upgrade\r\nUpgrade: websocket\r\n"
                               "Sec-WebSocket-Version: 13\r\nSec-WebSocket-Key: %s\r\n%s%s%s\r\n";
    const char *slash = w->at.path[0] == '/' ? "" : "/";
    const char *agent = web_headers_have(w->headers, "User-Agent") ? "" : "User-Agent: aether/1.0\r\n";
    const char *name = w->protocols ? "Sec-WebSocket-Protocol: " : "";
    const char *protocols = w->protocols ? w->protocols : "";
    const char *end = w->protocols ? "\r\n" : "";
    const size_t cap = sizeof FORM + strlen(w->at.path) + strlen(host) + strlen(agent) + strlen(w->headers) +
                       sizeof w->key + strlen(name) + strlen(protocols) + 2;
    w->head = web_alloc(cap);
    if (!w->head) {
        return false;
    }
    w->head_n = (size_t)snprintf(
        w->head, cap, FORM, slash, w->at.path, host, agent, w->headers, w->key, name, protocols, end);
    http_parser_init(&w->parser, HTTP_RESPONSE);
    w->parser.data = w;
    return true;
}

/* --- frames that come --------------------------------------------------------------------------- */

static bool take_message(os_ws_t *w)
{
    msg_t *m = web_alloc(sizeof *m);
    if (!m) {
        return false;
    }
    *m = (msg_t){.data = w->rx.msg, .len = w->rx.len, .text = w->rx.text};
    w->rx.msg = NULL;
    web_lock();
    if (w->in_last) {
        w->in_last->next = m;
    } else {
        w->in = m;
    }
    w->in_last = m;
    w->waiting += m->len;
    web_unlock();
    web_moved(&w->job);
    return true;
}

static void protocol_error(os_ws_t *w, int code, uint32_t now)
{
    os_ws_state_t state = OS_WS_E_PROTOCOL;
    if (code == 1009) {
        state = OS_WS_E_TOO_BIG;
    } else if (code == 1011) {
        state = OS_WS_E_MEMORY;
    }
    over(w, state, code, NULL, 0);
    say_bye(w, code);
    w->heard_bye = true;
    w->deaf = true;
    wind_up(w, now);
}

static void take_close(os_ws_t *w, uint32_t now)
{
    const uint8_t *c = w->rx.control;
    const size_t n = w->rx.control_len;
    const int code = n >= 2 ? c[0] << 8 | c[1] : NO_CODE;
    if (n == 1 || (n >= 2 && !ws_code_ok(code))) {
        protocol_error(w, 1002, now);
        return;
    }
    if (n > 2 && !ws_utf8(c + 2, n - 2)) {
        protocol_error(w, 1007, now);
        return;
    }
    w->heard_bye = true;
    over(w, OS_WS_CLOSED, code, c + 2, n > 2 ? n - 2 : 0);
    say_bye(w, code);
    wind_up(w, now);
}

static void take(os_ws_t *w, const uint8_t *in, size_t n, uint32_t now)
{
    while (n && !w->heard_bye) {
        size_t used = 0;
        const ws_feed_t got = ws_feed(&w->rx, in, n, &used);
        in += used;
        n -= used;
        if (got == WS_FEED_BAD) {
            protocol_error(w, w->rx.code, now);
        } else if (got == WS_FEED_MESSAGE) {
            if (!take_message(w)) {
                protocol_error(w, 1011, now);
            }
        } else if (got == WS_FEED_CONTROL && w->rx.op == WS_OP_CLOSE) {
            take_close(w, now);
        } else if (got == WS_FEED_CONTROL && w->rx.op == WS_OP_PING && !w->said_bye) {
            control(w, WS_OP_PONG, w->rx.control, w->rx.control_len);
        }
    }
}

/* --- the conversation ------------------------------------------------------------------------------ */

/* False when the connection broke. */
static bool send_some(os_ws_t *w, bool *again)
{
    for (int i = 0; i < WEB_TURNS; i++) {
        const uint8_t *from;
        size_t n;
        const bool head = w->head_at < w->head_n;
        web_lock(); /* only this task takes frames out, so the first one stays */
        frame_t *f = w->shaken ? w->out : NULL;
        w->begun |= f != NULL;
        web_unlock();
        if (head) {
            from = (const uint8_t *)w->head + w->head_at;
            n = w->head_n - w->head_at;
        } else if (f) {
            from = f->bytes + f->at;
            n = f->len - f->at;
        } else {
            return true;
        }
        const int sent = web_conn_write(w->conn, from, n < WEB_TX ? n : WEB_TX);
        if (sent <= 0) {
            return sent < 0 && errno == EWOULDBLOCK;
        }
        if (head) {
            w->head_at += (size_t)sent;
            continue;
        }
        web_lock();
        f->at += (size_t)sent;
        w->unsent -= (size_t)sent;
        const bool whole = f->at == f->len;
        if (whole) {
            w->out = f->next;
            w->out_last = w->out ? w->out_last : NULL;
            w->begun = false;
        }
        web_unlock();
        if (whole) {
            web_free(f);
        }
    }
    *again = true;
    return true;
}

static bool held_back(os_ws_t *w)
{
    web_lock();
    const bool full = w->waiting >= w->max;
    web_unlock();
    return full && !w->ending;
}

/* A connection closed with something unread is cut, and the other end may never
 * see why: it is read until they close, or a moment. */
static void drain(os_ws_t *w)
{
    web_lock();
    const bool sent = !w->out;
    web_unlock();
    if (sent && !w->shut) {
        w->shut = true;
        NET(shutdown)(w->conn->fd, SHUT_WR);
    }
    for (int i = 0; i < WEB_TURNS && w->deaf; i++) {
        const int got = web_conn_read(w->conn, web_rx(), WEB_RX);
        if (got <= 0) {
            w->deaf = got < 0 && errno == EWOULDBLOCK;
            break;
        }
    }
}

/* False when the connection is over. */
static bool receive_some(os_ws_t *w, uint32_t now, bool *again)
{
    if (w->deaf) {
        drain(w);
        return true;
    }
    if (w->early) {
        take(w, w->early, w->early_n, now);
        web_free(w->early);
        w->early = NULL;
    }
    for (int i = 0; i < WEB_TURNS && !w->heard_bye; i++) {
        if (held_back(w)) {
            w->heard = now; /* it is the app that does not listen */
            return true;
        }
        uint8_t *rx = web_rx();
        const int got = web_conn_read(w->conn, rx, WEB_RX);
        if (got <= 0) {
            return got < 0 && errno == EWOULDBLOCK;
        }
        w->heard = now;
        w->pinged = false;
        int used = 0;
        if (!w->shaken) {
            used = shake(w, rx, (size_t)got);
            if (used < 0) {
                broken(w, OS_WS_E_REFUSED);
                return true;
            }
        }
        if (w->shaken) {
            take(w, rx + used, (size_t)(got - used), now);
        }
    }
    *again |= !w->heard_bye;
    return true;
}

/* A connection nobody speaks on is asked whether it is alive. */
static void watch(os_ws_t *w, uint32_t now)
{
    if (!w->shaken) {
        if (now - w->heard > w->timeout_ms) {
            broken(w, web_offline() ? OS_WS_E_OFFLINE : OS_WS_E_CONNECT);
        }
        return;
    }
    if (!w->ping_ms || w->ending) {
        return;
    }
    if (w->pinged && now - w->pinged_at > w->ping_ms) {
        broken(w, web_offline() ? OS_WS_E_OFFLINE : OS_WS_E_CUT);
    } else if (!w->pinged && now - w->heard > w->ping_ms) {
        w->pinged = true;
        w->pinged_at = now;
        control(w, WS_OP_PING, NULL, 0);
    }
}

/* Whether nothing is left to say or to hear. */
static bool wound_up(os_ws_t *w, uint32_t now)
{
    web_lock();
    const bool sent = !w->out;
    web_unlock();
    return w->ending && ((sent && w->heard_bye && !w->deaf) || (int32_t)(now - w->end_at) >= 0);
}

static bool talk(os_ws_t *w, uint32_t now)
{
    bool again = false;
    if (!send_some(w, &again) || !receive_some(w, now, &again)) {
        broken(w, w->shaken ? OS_WS_E_CUT : OS_WS_E_REFUSED);
        return false;
    }
    if (!w->conn) {
        return false;
    }
    if (wound_up(w, now)) {
        hang_up(w);
        return false;
    }
    return again;
}

/* The app let it go: the goodbye, if there is somebody to say it to. */
static void leave(os_ws_t *w, uint32_t now)
{
    if (w->ending || !w->conn) {
        return;
    }
    if (!w->shaken) {
        web_lock();
        const bool nothing = !w->out;
        web_unlock();
        if (nothing || (w->end_at && (int32_t)(now - w->end_at) >= 0)) {
            hang_up(w);
        } else if (!w->end_at) {
            w->end_at = now + GOODBYE_MS;
        }
        return;
    }
    say_bye(w, 1000);
    wind_up(w, now);
}

static bool step(web_job_t *j, uint32_t now)
{
    os_ws_t *w = (os_ws_t *)j;
    web_lock();
    const bool closed = j->closed;
    const bool ended = w->state >= OS_WS_CLOSED;
    const bool awaiting = w->awaiting;
    web_unlock();
    if (awaiting) {
        return false;
    }
    if (!w->conn && !ended && !closed) {
        w->conn = web_conn_take(&w->at, w->tls, true);
        if (!w->conn) {
            return false; /* its turn will come */
        }
        w->heard = now;
        if (!compose(w)) {
            broken(w, OS_WS_E_MEMORY);
        }
    }
    if (closed) {
        leave(w, now);
    }
    if (!w->conn) {
        return false;
    }
    w->conn->want = 0;
    const int up = web_conn_up(w->conn, w->tls);
    if (up < 0) {
        broken(w, state_of(w->conn->err));
        return false;
    }
    const bool again = up > 0 ? talk(w, now) : w->conn->again;
    if (w->conn) {
        watch(w, now);
    }
    return again;
}

/* --- as a job ------------------------------------------------------------------------------------------ */

static bool finished(const web_job_t *j)
{
    const os_ws_t *w = (const os_ws_t *)j;
    web_lock();
    const bool awaiting = w->awaiting;
    web_unlock();
    return w->conn == NULL && !awaiting;
}

static bool ready(const web_job_t *j)
{
    const os_ws_t *w = (const os_ws_t *)j;
    return w->in || w->state >= OS_WS_CLOSED;
}

static void msg_free(msg_t *m)
{
    if (m) {
        web_free(m->data);
        web_free(m);
    }
}

static void ws_free(web_job_t *j)
{
    os_ws_t *w = (os_ws_t *)j;
    if (w->conn) {
        /* The app has closed. One try: the goodbye is a courtesy. */
        if (w->shaken && !w->said_bye && !w->begun) {
            static const uint8_t AWAY[2] = {1001 >> 8, 1001 & 0xff};
            frame_t *f = frame_new(w->guest, WS_OP_CLOSE, AWAY, sizeof AWAY);
            if (f) {
                web_conn_write(w->conn, f->bytes, f->len);
                web_free(f);
            }
        }
        web_conn_drop(w->conn);
    }
    frames_free(w);
    while (w->in) {
        msg_t *m = w->in;
        w->in = m->next;
        msg_free(m);
    }
    msg_free(w->taken);
    ws_rx_free(&w->rx);
    web_heads_clear(&w->heads);
    void *const blocks[] = {w->url, w->headers, w->protocols, w->tls, w->head, w->early};
    for (size_t i = 0; i < sizeof blocks / sizeof blocks[0]; i++) {
        web_free(blocks[i]);
    }
    web_free(w);
}

static const web_kind_t KIND = {.step = step, .finished = finished, .ready = ready, .free = ws_free};

/* --- the API ---------------------------------------------------------------------------------------------- */

static char *copy(const char *s)
{
    const size_t n = strlen(s) + 1;
    char *p = web_alloc(n);
    return p ? memcpy(p, s, n) : NULL;
}

/* "a, b": names of RFC 9110's token characters. */
static bool valid_protocols(const char *s)
{
    for (const char *p = s; *p; p++) {
        if (*p < ' ' || *p > '~' || strchr("\"()/:;<=>?@[\\]{}", *p)) {
            return false;
        }
    }
    return *s != '\0';
}

static bool fill(os_ws_t *w, const os_ws_cfg_t *c)
{
    w->url = copy(c->url);
    if (!w->url || !web_url_parse(w->url, "ws", "wss", &w->at)) {
        return false;
    }
    w->headers = web_headers_copy(c->headers, c->user, c->password);
    if (!w->headers || !web_tls_copy(c->tls, false, &w->tls)) {
        return false;
    }
    if (c->protocols) {
        w->protocols = valid_protocols(c->protocols) ? copy(c->protocols) : NULL;
        if (!w->protocols) {
            return false;
        }
    }
    w->max = c->max ? c->max : LONGEST;
    w->rx.max = w->max;
    w->timeout_ms = c->timeout_ms > 0 ? (uint32_t)c->timeout_ms : TIMEOUT_MS;
    if (c->ping_s >= 0) {
        w->ping_ms = (uint32_t)(c->ping_s ? c->ping_s : PING_S) * 1000u;
    }
    return true;
}

os_ws_t *os_ws_open(const os_ws_cfg_t *cfg)
{
    if (!cfg || cfg->size < sizeof cfg->size) {
        return NULL;
    }
    os_ws_cfg_t c = {0};
    memcpy(&c, cfg, cfg->size < sizeof c ? cfg->size : sizeof c);
    if (!c.url || strlen(c.url) >= OS_REQUEST_URL_MAX || c.max > OS_WS_MAX) {
        ESP_LOGW(TAG, "refused: no URL, one too long, or `max` above OS_WS_MAX");
        return NULL;
    }
    os_ws_t *w = web_calloc(sizeof *w);
    if (w && !(fill(w, &c) && web_job_start(&w->job, &KIND))) {
        ws_free(&w->job);
        w = NULL;
    }
    return w;
}

/* --- the server's end (appload_server.c) --------------------------------------------------------- */

os_ws_t *web_ws_guest(char *head, const char *from, const char *protocol, size_t max)
{
    os_ws_t *w = head ? web_calloc(sizeof *w) : NULL;
    if (!w) {
        web_free(head);
        return NULL;
    }
    w->guest = w->awaiting = w->shaken = true;
    w->state = OS_WS_OPEN;
    w->status = 101;
    w->head = head;
    w->head_n = strlen(head);
    w->max = max ? max : LONGEST;
    w->rx.max = w->max;
    w->rx.server = true;
    w->ping_ms = PING_S * 1000;
    strlcpy(w->at.host, from, sizeof w->at.host);
    strlcpy(w->protocol, protocol ? protocol : "", sizeof w->protocol);
    if (!web_job_start(&w->job, &KIND)) {
        ws_free(&w->job);
        w = NULL;
    }
    return w;
}

void web_ws_join(os_ws_t *w, web_conn_t *c, const uint8_t *early, size_t n)
{
    w->conn = c;
    w->heard = appload_net_now();
    if (c && n) {
        w->early = web_alloc(n);
        if (w->early) {
            memcpy(w->early, early, n);
            w->early_n = n;
        }
    }
    if (!c || (n && !w->early)) {
        broken(w, c ? OS_WS_E_MEMORY : OS_WS_E_CUT);
    }
    web_lock();
    w->awaiting = false; /* last: it may be freed from here on */
    web_unlock();
}

os_ws_state_t os_ws_info(os_ws_t *w, os_ws_info_t *out)
{
    os_ws_info_t now = {.state = OS_WS_E_MEMORY};
    if (web_job_enter((web_job_t *)w, &KIND)) {
        now.state = w->state;
        now.status = w->status;
        now.code = w->code;
        now.unsent = w->unsent;
        memcpy(now.reason, w->reason, sizeof now.reason);
        memcpy(now.protocol, w->protocol, sizeof now.protocol);
        web_job_leave();
    }
    if (out && out->size >= sizeof out->size) {
        now.size = out->size;
        memcpy(out, &now, out->size < sizeof now ? out->size : sizeof now);
    }
    return now.state;
}

static bool send_message(os_ws_t *w, uint8_t op, const void *data, size_t len)
{
    if (len > OS_WS_MAX || (len && !data)) {
        return false;
    }
    /* Framed before the lock is taken: a megabyte takes its time. */
    bool guest = false;
    if (!web_job_enter((web_job_t *)w, &KIND)) {
        return false;
    }
    guest = w->guest;
    web_job_leave();
    frame_t *f = frame_new(guest, op, data, len);
    bool ok = false;
    if (f && web_job_enter((web_job_t *)w, &KIND)) {
        ok = w->state < OS_WS_CLOSED && w->unsent + f->len <= OS_WS_MAX + WS_HEAD_MAX;
        if (ok) {
            queue(w, f);
            web_wake();
        }
        web_job_leave();
    }
    if (!ok) {
        web_free(f);
    }
    return ok;
}

bool os_ws_send(os_ws_t *w, const void *data, size_t len)
{
    return send_message(w, WS_OP_BINARY, data, len);
}

bool os_ws_send_text(os_ws_t *w, const char *text)
{
    const size_t n = text ? strlen(text) : 0;
    if (!text || !ws_utf8((const uint8_t *)text, n)) {
        return false;
    }
    return send_message(w, WS_OP_TEXT, text, n);
}

bool os_ws_next(os_ws_t *w, os_ws_msg_t *out)
{
    if (!out || out->size < sizeof out->size || !web_job_enter((web_job_t *)w, &KIND)) {
        return false;
    }
    msg_t *last = w->taken;
    msg_t *m = w->in;
    w->taken = m;
    os_ws_msg_t now = {.size = out->size};
    if (m) {
        w->in = m->next;
        w->in_last = w->in ? w->in_last : NULL;
        if (w->waiting >= w->max) {
            web_wake(); /* the server was being held back */
        }
        w->waiting -= m->len;
        now.data = m->data;
        now.len = m->len;
        now.text = m->text;
    }
    web_job_leave();
    msg_free(last);
    memcpy(out, &now, out->size < sizeof now ? out->size : sizeof now);
    return m != NULL;
}

bool os_ws_wait(os_ws_t *w, int ms)
{
    return web_job_wait((web_job_t *)w, &KIND, ms);
}

void os_ws_close(os_ws_t *w)
{
    web_job_close((web_job_t *)w, &KIND);
}
