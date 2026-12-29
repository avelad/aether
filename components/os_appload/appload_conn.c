/* os_conn.h: a connection as a job of appload_web.c. */
#include "os_conn.h"

#include <errno.h>
#include <string.h>
#include <sys/poll.h>

#include "esp_log.h"

#include "appload_net.h"
#include "appload_private.h"
#include "appload_web.h"

static const char *TAG = "os_conn";

#define TIMEOUT_MS 15000
#define ROOM       (16 * 1024) /* of what comes */
#define LAST_MS    2000

struct os_conn {
    web_job_t job;
    web_url_t at;
    web_tls_t *tls;
    uint32_t timeout_ms;

    /* Locked. */
    os_conn_state_t state;
    uint8_t *in; /* a ring of ROOM */
    size_t in_at, in_n;
    uint8_t *out; /* a ring of OS_CONN_QUEUE */
    size_t out_at, out_n;

    /* The task's. */
    web_conn_t *conn;
    uint32_t since;
    size_t again_n; /* a write that would wait is repeated with the same bytes */
    bool up;
    bool eof;
};

static void over(os_conn_t *n, os_conn_state_t state)
{
    web_conn_drop(n->conn);
    n->conn = NULL;
    web_lock();
    const bool first = n->state < OS_CONN_CLOSED;
    if (first) {
        n->state = state;
    }
    web_unlock();
    if (first) {
        ESP_LOGI(TAG, "%s: %s:%u: state %d", appload_running_id(), n->at.host, n->at.port, (int)state);
        web_moved(&n->job);
    }
}

static os_conn_state_t state_of(web_err_t err)
{
    switch (err) {
    case WEB_E_OFFLINE:
        return OS_CONN_E_OFFLINE;
    case WEB_E_DENIED:
        return OS_CONN_E_DENIED;
    case WEB_E_CONNECT:
        return OS_CONN_E_CONNECT;
    case WEB_E_CERT:
        return OS_CONN_E_CERT;
    case WEB_E_MEMORY:
        return OS_CONN_E_MEMORY;
    default:
        return OS_CONN_E_CUT;
    }
}

/* False when the connection broke. */
static bool send_some(os_conn_t *n, bool *again)
{
    for (int i = 0; i < WEB_TURNS; i++) {
        web_lock(); /* the app only adds behind these */
        size_t len = n->out_n < OS_CONN_QUEUE - n->out_at ? n->out_n : OS_CONN_QUEUE - n->out_at;
        const uint8_t *from = n->out + n->out_at;
        web_unlock();
        if (!len) {
            return true;
        }
        len = len < WEB_TX ? len : WEB_TX;
        len = n->again_n ? n->again_n : len;
        const int sent = web_conn_write(n->conn, from, len);
        if (sent <= 0) {
            n->again_n = len;
            return sent < 0 && errno == EWOULDBLOCK;
        }
        n->again_n = 0;
        web_lock();
        n->out_at = (n->out_at + (size_t)sent) % OS_CONN_QUEUE;
        n->out_n -= (size_t)sent;
        web_unlock();
    }
    *again = true;
    return true;
}

/* 1, 0 at the end of what they send, -1 when the connection broke. */
static int receive_some(os_conn_t *n, bool *again)
{
    for (int i = 0; i < WEB_TURNS; i++) {
        web_lock();
        const size_t end = (n->in_at + n->in_n) % ROOM;
        size_t len = ROOM - n->in_n;
        web_unlock();
        len = len < ROOM - end ? len : ROOM - end;
        if (!len) {
            return 1; /* until the app reads */
        }
        const int got = web_conn_read(n->conn, n->in + end, len);
        if (got <= 0) {
            return got == 0 || errno != EWOULDBLOCK ? got : 1;
        }
        web_lock();
        n->in_n += (size_t)got;
        web_unlock();
        web_moved(&n->job);
    }
    *again = true;
    return 1;
}

static bool step(web_job_t *j, uint32_t now)
{
    os_conn_t *n = (os_conn_t *)j;
    web_lock();
    const bool closed = j->closed;
    const bool ended = n->state >= OS_CONN_CLOSED;
    const bool unsent = n->out_n != 0;
    web_unlock();
    if (closed && n->conn && (!unsent || (n->eof && now - n->since > LAST_MS))) {
        over(n, OS_CONN_CLOSED);
    }
    if (closed && n->conn && !n->eof) {
        n->eof = true; /* nothing more is read */
        n->since = now;
    }
    if (!n->conn && !ended && !closed) {
        n->conn = web_conn_take(&n->at, n->tls, true);
        n->since = now;
    }
    if (!n->conn) {
        return false;
    }
    n->conn->want = 0;
    const int up = web_conn_up(n->conn, n->tls);
    if (up < 0) {
        over(n, state_of(n->conn->err));
        return false;
    }
    if (!up) {
        const bool again = n->conn->again;
        if (now - n->since > n->timeout_ms) {
            over(n, web_offline() ? OS_CONN_E_OFFLINE : OS_CONN_E_CONNECT);
        }
        return again;
    }
    if (!n->up) {
        n->up = true;
        web_lock();
        n->state = OS_CONN_OPEN;
        web_unlock();
        web_moved(j);
    }
    bool again = false;
    if (!send_some(n, &again)) {
        over(n, OS_CONN_E_CUT);
        return false;
    }
    if (!n->eof) {
        const int r = receive_some(n, &again);
        if (r <= 0) {
            over(n, r == 0 ? OS_CONN_CLOSED : OS_CONN_E_CUT);
            return false;
        }
    }
    return again;
}

static bool finished(const web_job_t *j)
{
    return ((const os_conn_t *)j)->conn == NULL;
}

static bool ready(const web_job_t *j)
{
    const os_conn_t *n = (const os_conn_t *)j;
    return n->in_n || n->state >= OS_CONN_CLOSED;
}

static void conn_free(web_job_t *j)
{
    os_conn_t *n = (os_conn_t *)j;
    web_conn_drop(n->conn);
    web_free(n->tls);
    web_free(n->in);
    web_free(n->out);
    web_free(n);
}

static const web_kind_t KIND = {.step = step, .finished = finished, .ready = ready, .free = conn_free};

/* --- the API ------------------------------------------------------------------------ */

os_conn_t *os_conn_open(const os_conn_cfg_t *cfg)
{
    if (!cfg || cfg->size < sizeof cfg->size) {
        return NULL;
    }
    os_conn_cfg_t c = {0};
    memcpy(&c, cfg, cfg->size < sizeof c ? cfg->size : sizeof c);
    if (!c.host || !*c.host || strlen(c.host) >= WEB_HOST_MAX || !c.port) {
        ESP_LOGW(TAG, "refused: no host, one too long, or no port");
        return NULL;
    }
    os_conn_t *n = web_calloc(sizeof *n);
    if (!n) {
        return NULL;
    }
    strlcpy(n->at.host, c.host, sizeof n->at.host);
    n->at.port = c.port;
    n->at.secure = c.secure;
    n->timeout_ms = c.timeout_ms > 0 ? (uint32_t)c.timeout_ms : TIMEOUT_MS;
    n->in = web_alloc(ROOM);
    n->out = web_alloc(OS_CONN_QUEUE);
    if (!n->in || !n->out || !web_tls_copy(c.tls, true, &n->tls) || !web_job_start(&n->job, &KIND)) {
        conn_free(&n->job);
        return NULL;
    }
    return n;
}

os_conn_state_t os_conn_state(os_conn_t *n)
{
    os_conn_state_t state = OS_CONN_E_MEMORY;
    if (web_job_enter((web_job_t *)n, &KIND)) {
        state = n->state;
        web_job_leave();
    }
    return state;
}

size_t os_conn_unsent(os_conn_t *n)
{
    size_t unsent = 0;
    if (web_job_enter((web_job_t *)n, &KIND)) {
        unsent = n->out_n;
        web_job_leave();
    }
    return unsent;
}

int os_conn_read(os_conn_t *n, void *buf, size_t len)
{
    if (!buf || !web_job_enter((web_job_t *)n, &KIND)) {
        errno = EBADF;
        return -1;
    }
    const size_t take = len < n->in_n ? len : n->in_n;
    const size_t first = take < ROOM - n->in_at ? take : ROOM - n->in_at;
    memcpy(buf, n->in + n->in_at, first);
    memcpy((uint8_t *)buf + first, n->in, take - first);
    if (n->in_n == ROOM && take) {
        web_wake(); /* the other end was being held back */
    }
    n->in_at = (n->in_at + take) % ROOM;
    n->in_n -= take;
    const os_conn_state_t state = n->state;
    web_job_leave();
    if (take || state == OS_CONN_CLOSED) {
        return (int)take;
    }
    errno = state > OS_CONN_CLOSED ? EIO : EWOULDBLOCK;
    return -1;
}

bool os_conn_write(os_conn_t *n, const void *data, size_t len)
{
    if ((len && !data) || !web_job_enter((web_job_t *)n, &KIND)) {
        errno = EBADF;
        return false;
    }
    int why = 0;
    if (n->state >= OS_CONN_CLOSED) {
        why = ENOTCONN;
    } else if (len > OS_CONN_QUEUE - n->out_n) {
        why = EWOULDBLOCK;
    } else if (len) {
        const size_t end = (n->out_at + n->out_n) % OS_CONN_QUEUE;
        const size_t first = len < OS_CONN_QUEUE - end ? len : OS_CONN_QUEUE - end;
        memcpy(n->out + end, data, first);
        memcpy(n->out, (const uint8_t *)data + first, len - first);
        n->out_n += len;
        web_wake();
    }
    web_job_leave();
    errno = why;
    return !why;
}

bool os_conn_wait(os_conn_t *n, int ms)
{
    return web_job_wait((web_job_t *)n, &KIND, ms);
}

void os_conn_close(os_conn_t *n)
{
    web_job_close((web_job_t *)n, &KIND);
}
