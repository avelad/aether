/* mqtt.h. The section numbers are those of the OASIS standard, MQTT 3.1.1. */
#include "mqtt.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_random.h"
#include "esp_timer.h"

#define KEEP_ALIVE_S 60
#define MAX_IN       (64 * 1024)
#define ANSWER_MS    15000 /* for the broker to answer CONNECT, or a ping */
#define RETRY_MS     1000  /* doubled each time, up to */
#define RETRY_MAX_MS 60000
#define WINDOW       16 /* messages sent and not confirmed at a time */
#define KEPT_MAX     64
#define KEPT_BYTES   (256 * 1024)
#define ALPN_MAX     4
#define READS        16 /* in one mqtt_poll() */

enum { CONNECT = 1, CONNACK, PUBLISH, PUBACK, PUBREC, PUBREL, PUBCOMP, SUBSCRIBE, SUBACK, UNSUBSCRIBE, UNSUBACK,
    PINGREQ, PINGRESP, DISCONNECT };

/* A packet to send. */
typedef struct packet {
    struct packet *next;
    size_t len;
    uint8_t bytes[];
} packet_t;

typedef enum { TO_SEND = 0, SENT, TO_RELEASE, RELEASED } stage_t; /* §4.3 */

/* One the app published. */
typedef struct message {
    struct message *next;
    packet_t *p;
    uint16_t id;
    uint8_t qos;
    stage_t stage;
} message_t;

typedef enum { TO_ASK = 0, ASKED, HELD, NOT_WANTED, TO_LEAVE, LEAVING } sub_stage_t;

typedef struct sub {
    struct sub *next;
    uint16_t id; /* of the packet that asked */
    uint8_t qos;
    sub_stage_t stage;
    char filter[];
} sub_t;

struct mqtt {
    mqtt_cfg_t cfg; /* its texts are copies */
    os_tls_cfg_t tls;
    char *alpn[ALPN_MAX + 1];
    os_conn_t *conn;
    mqtt_state_t state;
    os_conn_state_t why;
    uint8_t refusal;
    bool greeted; /* CONNECT is queued */
    bool polling, closing;
    uint32_t since;  /* when this connection began, or the wait for the next */
    uint32_t wait_ms, retry_ms;
    uint32_t sent_at; /* the last byte, */
    uint32_t heard_at; /*  and the last that came */
    uint32_t pinged_at;
    bool pinged;

    message_t *messages; /* in the order they were published */
    size_t kept;         /* bytes in them */
    int count;
    sub_t *subs;
    uint16_t last_id;

    packet_t *control, *control_last; /* go before the messages */
    packet_t *going;                  /* the one that is partly sent; */
    size_t gone;
    bool going_kept; /*   it belongs to a message */

    uint8_t *seen; /* a bit for each id of QoS 2 that is not released */

    /* What comes. */
    uint8_t head[5];
    size_t head_n;
    size_t body_len, body_at;
    uint8_t *body; /* NULL while skipping */
    uint8_t id[2]; /*   of a message that is skipped, */
    size_t id_at;  /*   and where it is */
    uint32_t received, skipped;
};

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

/* --- texts ------------------------------------------------------------------------- */

static char *copy(const char *s)
{
    return s ? strdup(s) : NULL;
}

/* UTF-8 without NUL, up to 65535 bytes (§1.5.3). */
static bool valid_text(const char *s)
{
    const uint8_t *p = (const uint8_t *)s;
    while (*p) {
        int more = 0;
        uint32_t c = *p++;
        if (c >= 0xF0 && c < 0xF5) {
            more = 3;
            c &= 7;
        } else if (c >= 0xE0 && c < 0xF0) {
            more = 2;
            c &= 15;
        } else if (c >= 0xC2 && c < 0xE0) {
            more = 1;
            c &= 31;
        } else if (c >= 0x80) {
            return false;
        }
        const int count = more;
        for (; more; more--) {
            if ((*p & 0xC0) != 0x80) {
                return false;
            }
            c = c << 6 | (*p++ & 63);
        }
        if ((count == 2 && c < 0x800) || (count == 3 && (c < 0x10000 || c > 0x10FFFF)) || (c >= 0xD800 && c < 0xE000)) {
            return false;
        }
    }
    return p - (const uint8_t *)s <= 65535;
}

static bool valid_topic(const char *s)
{
    return s && *s && !s[strcspn(s, "+#")] && valid_text(s);
}

/* §4.7.1 */
static bool valid_filter(const char *s)
{
    if (!s || !*s || !valid_text(s)) {
        return false;
    }
    for (const char *p = s; *p; p++) {
        const bool first = p == s || p[-1] == '/';
        if ((*p == '+' && (!first || (p[1] && p[1] != '/'))) || (*p == '#' && (!first || p[1]))) {
            return false;
        }
    }
    return true;
}

bool mqtt_matches(const char *f, const char *t)
{
    if (!f || !t || (*t == '$' && *f != '$')) { /* §4.7.2 */
        return false;
    }
    while (*f) {
        if (*f == '#') {
            return true;
        }
        if (*f == '+') {
            t += strcspn(t, "/");
            f++;
        } else if (*f == *t) {
            f++;
            t++;
        } else {
            return !*t && strcmp(f, "/#") == 0; /* "a/#" covers "a" */
        }
        if (!*t && strcmp(f, "/#") == 0) {
            return true;
        }
    }
    return !*t;
}

/* --- packets to send ------------------------------------------------------------------ */

/* With `len` bytes after the fixed header, which `*at` is left behind. */
static packet_t *packet_new(uint8_t first, size_t len, uint8_t **at)
{
    if (len > 268435455) { /* §2.2.3 */
        return NULL;
    }
    packet_t *p = malloc(sizeof *p + 5 + len);
    if (!p) {
        return NULL;
    }
    uint8_t *b = p->bytes;
    *b++ = first;
    size_t rest = len;
    do {
        *b++ = (uint8_t)(rest % 128 | (rest > 127 ? 128 : 0));
        rest /= 128;
    } while (rest);
    p->next = NULL;
    p->len = (size_t)(b - p->bytes) + len;
    *at = b;
    return p;
}

static uint8_t *put_text(uint8_t *at, const char *s)
{
    const size_t n = strlen(s);
    *at++ = (uint8_t)(n >> 8);
    *at++ = (uint8_t)n;
    memcpy(at, s, n);
    return at + n;
}

static bool control(mqtt_t *m, packet_t *p)
{
    if (!p) {
        return false;
    }
    if (m->control_last) {
        m->control_last->next = p;
    } else {
        m->control = p;
    }
    m->control_last = p;
    return true;
}

/* PUBACK and its family, UNSUBACK's question aside: two bytes. */
static bool say(mqtt_t *m, uint8_t type, uint16_t id)
{
    uint8_t *at;
    packet_t *p = packet_new((uint8_t)(type << 4 | (type == PUBREL ? 2 : 0)), 2, &at);
    if (p) {
        at[0] = (uint8_t)(id >> 8);
        at[1] = (uint8_t)id;
    }
    return control(m, p);
}

static bool say_empty(mqtt_t *m, uint8_t type)
{
    uint8_t *at;
    return control(m, packet_new((uint8_t)(type << 4), 0, &at));
}

static bool greet(mqtt_t *m) /* §3.1 */
{
    const mqtt_cfg_t *c = &m->cfg;
    size_t len = 10 + 2 + strlen(c->client_id);
    uint8_t flags = c->persistent ? 0 : 2;
    if (c->will_topic) {
        flags |= (uint8_t)(4 | c->will_qos << 3 | (c->will_retain ? 32 : 0));
        len += 4 + strlen(c->will_topic) + strlen(c->will_data);
    }
    if (c->user) {
        flags |= 128;
        len += 2 + strlen(c->user);
        if (c->password) {
            flags |= 64;
            len += 2 + strlen(c->password);
        }
    }
    uint8_t *at;
    packet_t *p = packet_new(CONNECT << 4, len, &at);
    if (!p) {
        return false;
    }
    at = put_text(at, "MQTT");
    *at++ = 4;
    *at++ = flags;
    *at++ = (uint8_t)(c->keep_alive_s >> 8);
    *at++ = (uint8_t)c->keep_alive_s;
    at = put_text(at, c->client_id);
    if (c->will_topic) {
        at = put_text(at, c->will_topic);
        at = put_text(at, c->will_data);
    }
    if (c->user) {
        at = put_text(at, c->user);
        if (c->password) {
            put_text(at, c->password);
        }
    }
    return control(m, p);
}

static bool id_used(const mqtt_t *m, uint16_t id)
{
    for (const message_t *g = m->messages; g; g = g->next) {
        if (g->id == id) {
            return true;
        }
    }
    for (const sub_t *s = m->subs; s; s = s->next) {
        if (s->id == id) {
            return true;
        }
    }
    return false;
}

static uint16_t new_id(mqtt_t *m)
{
    do {
        m->last_id++;
    } while (!m->last_id || id_used(m, m->last_id));
    return m->last_id;
}

/* SUBSCRIBE or UNSUBSCRIBE (§3.8, §3.10). */
static bool ask(mqtt_t *m, sub_t *s, bool leave)
{
    uint8_t *at;
    packet_t *p = packet_new(
        (uint8_t)((leave ? UNSUBSCRIBE : SUBSCRIBE) << 4 | 2), 4 + strlen(s->filter) + (leave ? 0 : 1), &at);
    if (!p) {
        return false;
    }
    s->id = 0;
    s->id = new_id(m);
    s->stage = leave ? LEAVING : ASKED;
    *at++ = (uint8_t)(s->id >> 8);
    *at++ = (uint8_t)s->id;
    at = put_text(at, s->filter);
    if (!leave) {
        *at = s->qos;
    }
    return control(m, p);
}

static void ask_all(mqtt_t *m)
{
    for (sub_t *s = m->subs; s; s = s->next) {
        if (s->stage == TO_ASK || s->stage == TO_LEAVE) {
            ask(m, s, s->stage == TO_LEAVE);
        }
    }
}

/* --- the app's messages ------------------------------------------------------------------- */

static void message_drop(mqtt_t *m, message_t *g)
{
    for (message_t **pp = &m->messages; *pp; pp = &(*pp)->next) {
        if (*pp == g) {
            *pp = g->next;
            m->kept -= g->p->len;
            m->count--;
            if (m->going == g->p) {
                m->going = NULL;
            }
            free(g->p);
            free(g);
            return;
        }
    }
}

static message_t *message_of(mqtt_t *m, uint16_t id)
{
    message_t *g = m->messages;
    while (g && (g->id != id || !g->qos)) {
        g = g->next;
    }
    return g;
}

bool mqtt_publish(mqtt_t *m, const char *topic, const void *data, size_t len, uint8_t qos, bool retain)
{
    if (!m || m->closing || !valid_topic(topic) || qos > 2 || (len && !data) || len > KEPT_BYTES ||
        (!qos && m->state != MQTT_ONLINE)) {
        return false;
    }
    const size_t head = 2 + strlen(topic) + (qos ? 2 : 0);
    if (m->count >= KEPT_MAX || m->kept + head + len > KEPT_BYTES) {
        return false;
    }
    message_t *g = calloc(1, sizeof *g);
    uint8_t *at;
    packet_t *p = packet_new((uint8_t)(PUBLISH << 4 | qos << 1 | (retain ? 1 : 0)), head + len, &at);
    if (!g || !p) {
        free(g);
        free(p);
        return false;
    }
    g->p = p;
    g->qos = qos;
    at = put_text(at, topic);
    if (qos) {
        g->id = new_id(m);
        *at++ = (uint8_t)(g->id >> 8);
        *at++ = (uint8_t)g->id;
    }
    if (len) {
        memcpy(at, data, len);
    }
    message_t **pp = &m->messages;
    while (*pp) {
        pp = &(*pp)->next;
    }
    *pp = g;
    m->kept += p->len;
    m->count++;
    return true;
}

/* --- sending -------------------------------------------------------------------------------- */

/* The next message whose turn it is, within the window. */
static message_t *message_next(mqtt_t *m)
{
    int waiting = 0;
    message_t *next = NULL;
    for (message_t *g = m->messages; g; g = g->next) {
        if (g->stage == TO_SEND) {
            next = next ? next : g;
        } else {
            waiting++;
        }
    }
    return next && (!next->qos || waiting < WINDOW) ? next : NULL;
}

static bool choose(mqtt_t *m)
{
    m->gone = 0;
    m->going_kept = false;
    m->going = m->control;
    if (m->going) {
        m->control = m->going->next;
        m->control_last = m->control ? m->control_last : NULL;
        return true;
    }
    message_t *g = m->state == MQTT_ONLINE ? message_next(m) : NULL;
    if (g) {
        g->stage = SENT; /* an answer may come before its last byte is queued */
        m->going = g->p;
        m->going_kept = true;
    }
    return g != NULL;
}

/* What was sent whole: the message stays until it is confirmed. */
static void sent(mqtt_t *m)
{
    packet_t *p = m->going;
    m->going = NULL;
    if (!m->going_kept) {
        free(p);
        return;
    }
    for (message_t *g = m->messages; g; g = g->next) {
        if (g->p == p) {
            if (!g->qos) {
                message_drop(m, g);
            }
            return;
        }
    }
}

static void push(mqtt_t *m, uint32_t now)
{
    while (m->going || choose(m)) {
        const size_t room = OS_CONN_QUEUE - os_conn_unsent(m->conn);
        const size_t left = m->going->len - m->gone;
        const size_t n = left < room ? left : room;
        if (!n || !os_conn_write(m->conn, m->going->bytes + m->gone, n)) {
            return;
        }
        m->sent_at = now;
        m->gone += n;
        if (m->gone == m->going->len) {
            sent(m);
        }
    }
}

/* --- the connection ---------------------------------------------------------------------------- */

static void control_clear(mqtt_t *m)
{
    if (m->going && !m->going_kept) {
        free(m->going);
    }
    m->going = NULL;
    while (m->control) {
        packet_t *p = m->control;
        m->control = p->next;
        free(p);
    }
    m->control_last = NULL;
}

static void body_clear(mqtt_t *m)
{
    free(m->body);
    m->body = NULL;
    m->head_n = m->body_len = m->body_at = 0;
}

/* What was on its way is so again on the next connection (§4.4). */
static void rewind_all(mqtt_t *m)
{
    message_t *next;
    for (message_t *g = m->messages; g; g = next) {
        next = g->next;
        if (g->stage == SENT && !g->qos) {
            message_drop(m, g);
        } else if (g->stage == SENT) {
            g->stage = TO_SEND;
            g->p->bytes[0] |= 8; /* DUP */
        } else if (g->stage == RELEASED) {
            g->stage = TO_RELEASE;
        }
    }
    for (sub_t *s = m->subs; s; s = s->next) {
        if (s->stage == ASKED) {
            s->stage = TO_ASK;
        } else if (s->stage == LEAVING) {
            s->stage = TO_LEAVE;
        }
    }
}

static void cut(mqtt_t *m, mqtt_state_t state, uint32_t now)
{
    os_conn_close(m->conn);
    m->conn = NULL;
    control_clear(m);
    body_clear(m);
    rewind_all(m);
    m->state = state;
    m->since = now;
    m->retry_ms = m->retry_ms ? m->retry_ms * 2 : RETRY_MS;
    m->retry_ms = m->retry_ms < RETRY_MAX_MS ? m->retry_ms : RETRY_MAX_MS;
    /* Not all at once when it is the broker that came back. */
    m->wait_ms = m->retry_ms / 2 + esp_random() % (m->retry_ms / 2 + 1);
}

static void dial(mqtt_t *m, uint32_t now)
{
    const mqtt_cfg_t *c = &m->cfg;
    os_conn_cfg_t to = {.size = sizeof to, .host = c->host, .port = c->port, .secure = c->secure, .tls = c->tls,
        .timeout_ms = ANSWER_MS};
    m->conn = os_conn_open(&to);
    if (!m->conn) {
        m->why = OS_CONN_E_MEMORY;
        cut(m, MQTT_WAITING, now);
        return;
    }
    m->state = MQTT_CONNECTING;
    m->since = now;
    m->greeted = m->pinged = false;
}

/* --- what comes ------------------------------------------------------------------------------------- */

static void sub_drop(mqtt_t *m, sub_t *s)
{
    for (sub_t **pp = &m->subs; *pp; pp = &(*pp)->next) {
        if (*pp == s) {
            *pp = s->next;
            free(s);
            return;
        }
    }
}

/* False when the broker is not to be talked to any more. */
static bool on_connack(mqtt_t *m, const uint8_t *b, size_t n, uint32_t now) /* §3.2 */
{
    if (n != 2 || m->state != MQTT_CONNECTING) {
        return false;
    }
    if (b[1]) {
        m->refusal = b[1];
        cut(m, b[1] == 3 ? MQTT_WAITING : MQTT_REFUSED, now); /* 3: it cannot now */
        return true;
    }
    const bool remembered = b[0] & 1;
    m->state = MQTT_ONLINE;
    m->refusal = 0;
    m->retry_ms = 0;
    if (!remembered) {
        free(m->seen);
        m->seen = NULL;
    }
    sub_t *next;
    for (sub_t *s = m->subs; s; s = next) {
        next = s->next;
        if (!remembered && s->stage == TO_LEAVE) {
            sub_drop(m, s);
        } else if (!remembered) {
            s->stage = TO_ASK;
        }
    }
    ask_all(m);
    for (message_t *g = m->messages; g; g = g->next) {
        if (g->stage == TO_RELEASE) {
            g->stage = RELEASED;
            say(m, PUBREL, g->id);
        }
    }
    return true;
}

static bool seen_bit(mqtt_t *m, uint16_t id, bool set, bool *was)
{
    if (!m->seen) {
        m->seen = calloc(1, 65536 / 8);
        if (!m->seen) {
            return false;
        }
    }
    const uint8_t bit = (uint8_t)(1U << (id & 7));
    *was = m->seen[id >> 3] & bit;
    m->seen[id >> 3] = (uint8_t)(set ? m->seen[id >> 3] | bit : m->seen[id >> 3] & ~bit);
    return true;
}

static bool on_publish(mqtt_t *m, uint8_t first, uint8_t *b, size_t n) /* §3.3 */
{
    const uint8_t qos = first >> 1 & 3;
    const size_t t = n >= 2 ? (size_t)b[0] << 8 | b[1] : 0;
    const size_t head = 2 + t + (qos ? 2 : 0);
    if (qos == 3 || !t || head > n) {
        return false;
    }
    const uint16_t id = qos ? (uint16_t)(b[2 + t] << 8 | b[3 + t]) : 0;
    if (qos && !id) {
        return false;
    }
    bool was = false;
    if (qos == 2 && !seen_bit(m, id, true, &was)) {
        return false;
    }
    if (!was) {
        /* The topic moves back a byte, for its NUL. */
        memmove(b + 1, b + 2, t);
        b[1 + t] = '\0';
        const mqtt_msg_t msg = {.topic = (const char *)b + 1, .data = (const char *)b + head, .len = n - head,
            .qos = qos, .retained = first & 1, .again = first & 8};
        if (strlen(msg.topic) != t) {
            return false;
        }
        m->received++;
        if (m->cfg.on_message) {
            m->cfg.on_message(&msg, m->cfg.ctx);
        }
    }
    return !qos || say(m, qos == 1 ? PUBACK : PUBREC, id);
}

static void on_suback(mqtt_t *m, uint16_t id, uint8_t code)
{
    for (sub_t *s = m->subs; s; s = s->next) {
        if (s->id == id && s->stage == ASKED) {
            s->stage = code & 0x80 ? NOT_WANTED : HELD;
            s->id = 0;
            return;
        }
    }
}

static void on_unsuback(mqtt_t *m, uint16_t id)
{
    for (sub_t *s = m->subs; s; s = s->next) {
        if (s->id == id && s->stage == LEAVING) {
            sub_drop(m, s);
            return;
        }
    }
}

/* The three answers to what the app published (§4.3). One to something that is
 * not known is from before: it is answered all the same. */
static bool on_confirm(mqtt_t *m, uint8_t type, uint16_t id)
{
    message_t *g = message_of(m, id);
    if (type == PUBREC) {
        if (g && g->qos == 2) {
            g->stage = RELEASED;
        }
        return say(m, PUBREL, id);
    }
    if (g && ((type == PUBACK && g->qos == 1 && g->stage == SENT) || (type == PUBCOMP && g->stage == RELEASED))) {
        message_drop(m, g);
    }
    return true;
}

static bool on_packet(mqtt_t *m, uint32_t now)
{
    const uint8_t first = m->head[0];
    const uint8_t type = first >> 4;
    uint8_t *b = m->body;
    const size_t n = m->body_len;
    if (type == CONNACK) {
        return on_connack(m, b, n, now);
    }
    if (m->state != MQTT_ONLINE) {
        return false;
    }
    if (type == PUBLISH) {
        return on_publish(m, first, b, n);
    }
    if (type == PINGRESP) {
        m->pinged = false;
        return n == 0;
    }
    if (n < 2) {
        return false;
    }
    const uint16_t id = (uint16_t)(b[0] << 8 | b[1]);
    bool was;
    switch (type) {
    case PUBACK:
    case PUBREC:
    case PUBCOMP:
        return on_confirm(m, type, id);
    case PUBREL:
        return (!m->seen || seen_bit(m, id, false, &was)) && say(m, PUBCOMP, id);
    case SUBACK:
        if (n == 3) {
            on_suback(m, id, b[2]);
        }
        return n == 3;
    case UNSUBACK:
        on_unsuback(m, id);
        return true;
    default:
        return false;
    }
}

/* One that is too long goes by: only what identifies it is kept, to confirm it,
 * or the broker would send it again for ever. */
static void skip(mqtt_t *m, const uint8_t *in, size_t n)
{
    for (size_t i = 0; i < n && m->body_at + i < m->id_at + 2; i++) {
        const size_t at = m->body_at + i;
        if (at < 2) {
            m->id_at = at ? m->id_at + in[i] : 2 + ((size_t)in[i] << 8);
        } else if (at >= m->id_at) {
            m->id[at - m->id_at] = in[i];
        }
    }
}

static bool skipped(mqtt_t *m)
{
    const uint8_t qos = m->head[0] >> 1 & 3;
    const uint16_t id = (uint16_t)(m->id[0] << 8 | m->id[1]);
    bool was;
    m->skipped++;
    if (qos == 2 && !seen_bit(m, id, true, &was)) {
        return false;
    }
    return !qos || say(m, qos == 1 ? PUBACK : PUBREC, id);
}

/* The fixed header is whole: room for the rest. */
static bool start_body(mqtt_t *m)
{
    size_t len = 0;
    for (size_t i = 1; i < m->head_n; i++) {
        len |= (size_t)(m->head[i] & 127) << 7 * (i - 1);
    }
    m->body_len = len;
    m->body_at = 0;
    m->id_at = 2;
    m->id[0] = m->id[1] = 0;
    const bool message = m->head[0] >> 4 == PUBLISH;
    if (len > (message ? m->cfg.max + 65535 + 4 : 256)) {
        return message; /* skipped */
    }
    m->body = malloc(len + 1);
    return m->body != NULL;
}

/* How long the message itself is, once its topic's length is here. */
static bool too_long(const mqtt_t *m)
{
    const uint8_t *b = m->body;
    const size_t head = 2 + ((size_t)b[0] << 8 | b[1]) + (m->head[0] >> 1 & 3 ? 2 : 0);
    return m->body_len > head && m->body_len - head > m->cfg.max;
}

static bool finish(mqtt_t *m, uint32_t now)
{
    bool ok;
    if (m->body && m->head[0] >> 4 == PUBLISH && m->body_len >= 2 && too_long(m)) {
        const size_t len = m->body_len;
        m->body_at = 0;
        skip(m, m->body, len);
        ok = skipped(m);
    } else if (!m->body) {
        ok = skipped(m);
    } else {
        m->body[m->body_len] = '\0';
        ok = on_packet(m, now);
    }
    body_clear(m);
    return ok;
}

/* False when what came is not MQTT, or there is no memory for it. */
static bool feed(mqtt_t *m, const uint8_t *in, size_t n, uint32_t now)
{
    while (n && m->conn && !m->closing) {
        const bool head = m->head_n < 2 || (m->head[m->head_n - 1] & 128);
        if (head) {
            if (m->head_n == sizeof m->head) {
                return false;
            }
            m->head[m->head_n++] = *in++;
            n--;
            if (m->head_n < 2 || (m->head[m->head_n - 1] & 128)) {
                continue;
            }
            if (!start_body(m)) {
                return false;
            }
        }
        const size_t left = m->body_len - m->body_at;
        const size_t take = n < left ? n : left;
        if (m->body) {
            memcpy(m->body + m->body_at, in, take);
        } else {
            skip(m, in, take);
        }
        m->body_at += take;
        in += take;
        n -= take;
        if (m->body_at == m->body_len && !finish(m, now)) {
            return false;
        }
    }
    return true;
}

/* False when the connection is over. */
static bool receive(mqtt_t *m, uint32_t now)
{
    uint8_t in[1024];
    for (int i = 0; i < READS && m->conn && !m->closing; i++) {
        const int got = os_conn_read(m->conn, in, sizeof in);
        if (got <= 0) {
            return got < 0 && errno == EWOULDBLOCK;
        }
        m->pinged = false; /* it is alive */
        m->heard_at = now;
        if (!feed(m, in, (size_t)got, now)) {
            return false;
        }
    }
    return true;
}

/* False when nobody answers. */
static bool keep_alive(mqtt_t *m, uint32_t now) /* §3.1.2.10 */
{
    if (m->state != MQTT_ONLINE) {
        return now - m->since < ANSWER_MS;
    }
    if (m->pinged) {
        return now - m->pinged_at < ANSWER_MS;
    }
    /* Asked too when this one only sends, or it would not notice a broker that is
     * gone. */
    const uint32_t quiet = now - m->sent_at > now - m->heard_at ? now - m->sent_at : now - m->heard_at;
    if (quiet >= m->cfg.keep_alive_s * 500U) {
        m->pinged = say_empty(m, PINGREQ);
        m->pinged_at = m->sent_at = now;
    }
    return true;
}

static void talk(mqtt_t *m, uint32_t now)
{
    const os_conn_state_t c = os_conn_state(m->conn);
    if (c == OS_CONN_CONNECTING) {
        return;
    }
    if (c == OS_CONN_E_DENIED) {
        m->why = c;
        cut(m, MQTT_DENIED, now);
        return;
    }
    bool ok = true;
    if (!m->greeted && c == OS_CONN_OPEN) {
        m->greeted = greet(m);
        m->since = m->sent_at = m->heard_at = now;
        ok = m->greeted;
    }
    ok = ok && receive(m, now);
    if (!m->conn || m->closing) {
        return; /* the broker refused it, or the app has closed it */
    }
    if (!ok || !keep_alive(m, now)) {
        m->why = c == OS_CONN_OPEN ? OS_CONN_E_CUT : c;
        cut(m, MQTT_WAITING, now);
        return;
    }
    push(m, now);
}

/* --- the API ----------------------------------------------------------------------------------------- */

static void mqtt_free(mqtt_t *m)
{
    os_conn_close(m->conn);
    control_clear(m);
    body_clear(m);
    while (m->messages) {
        message_drop(m, m->messages);
    }
    while (m->subs) {
        sub_drop(m, m->subs);
    }
    free(m->seen);
    const void *const texts[] = {m->cfg.host, m->cfg.client_id, m->cfg.user, m->cfg.password, m->cfg.will_topic,
        m->cfg.will_data, m->tls.ca_pem, m->tls.pin, m->tls.cert_pem, m->tls.key_pem, m->tls.server_name};
    for (size_t i = 0; i < sizeof texts / sizeof texts[0]; i++) {
        free((void *)texts[i]);
    }
    for (int i = 0; i < ALPN_MAX; i++) {
        free(m->alpn[i]);
    }
    free(m);
}

static bool tls_copy(mqtt_t *m, const os_tls_cfg_t *from)
{
    os_tls_cfg_t c = {0};
    memcpy(&c, from, from->size < sizeof c ? from->size : sizeof c);
    m->tls = (os_tls_cfg_t){.size = sizeof m->tls, .timeout_ms = c.timeout_ms};
    m->tls.server_name = copy(c.server_name);
    m->tls.ca_pem = copy(c.ca_pem);
    m->tls.cert_pem = copy(c.cert_pem);
    m->tls.key_pem = copy(c.key_pem);
    if (c.pin) {
        uint8_t *pin = malloc(32);
        m->tls.pin = pin ? memcpy(pin, c.pin, 32) : NULL;
    }
    for (int i = 0; c.alpn && c.alpn[i]; i++) {
        m->alpn[i] = i < ALPN_MAX ? copy(c.alpn[i]) : NULL;
        if (!m->alpn[i]) {
            return false;
        }
        m->tls.alpn = (const char *const *)m->alpn;
    }
    return !c.server_name == !m->tls.server_name && !c.ca_pem == !m->tls.ca_pem && !c.cert_pem == !m->tls.cert_pem &&
           !c.key_pem == !m->tls.key_pem && !c.pin == !m->tls.pin;
}

mqtt_t *mqtt_open(const mqtt_cfg_t *cfg)
{
    if (!cfg || !cfg->host || (cfg->persistent && !cfg->client_id) || (cfg->password && !cfg->user) ||
        cfg->will_qos > 2 || (cfg->will_topic && !valid_topic(cfg->will_topic))) {
        return NULL;
    }
    const char *const texts[] = {cfg->client_id, cfg->user, cfg->password, cfg->will_data};
    for (size_t i = 0; i < sizeof texts / sizeof texts[0]; i++) {
        if (texts[i] && !valid_text(texts[i])) {
            return NULL;
        }
    }
    mqtt_t *m = calloc(1, sizeof *m);
    if (!m) {
        return NULL;
    }
    char id[24];
    snprintf(id, sizeof id, "aether-%08lx%04lx", (unsigned long)esp_random(), (unsigned long)(esp_random() & 0xffff));
    mqtt_cfg_t *c = &m->cfg;
    *c = *cfg;
    c->tls = NULL;
    c->host = copy(cfg->host);
    c->client_id = copy(cfg->client_id ? cfg->client_id : id);
    c->user = copy(cfg->user);
    c->password = copy(cfg->password);
    c->will_topic = copy(cfg->will_topic);
    c->will_data = copy(cfg->will_data ? cfg->will_data : "");
    bool ok = c->host && c->client_id && c->will_data && !cfg->user == !c->user && !cfg->password == !c->password &&
              !cfg->will_topic == !c->will_topic;
    const uint16_t usual = cfg->secure ? 8883 : 1883;
    c->port = cfg->port ? cfg->port : usual;
    c->keep_alive_s = cfg->keep_alive_s ? cfg->keep_alive_s : KEEP_ALIVE_S;
    c->max = cfg->max ? cfg->max : MAX_IN;
    if (cfg->tls && ok) {
        ok = tls_copy(m, cfg->tls);
        c->tls = &m->tls;
    }
    if (!ok) {
        mqtt_free(m);
        return NULL;
    }
    dial(m, now_ms());
    return m;
}

void mqtt_poll(mqtt_t *m)
{
    if (!m || m->polling) {
        return;
    }
    const uint32_t now = now_ms();
    m->polling = true;
    if (m->conn) {
        talk(m, now);
    } else if (m->state == MQTT_WAITING && now - m->since >= m->wait_ms) {
        dial(m, now);
    }
    m->polling = false;
    if (m->closing) {
        mqtt_close(m);
    }
}

mqtt_state_t mqtt_info(const mqtt_t *m, mqtt_info_t *out)
{
    mqtt_info_t i = {.state = MQTT_WAITING};
    if (m) {
        i = (mqtt_info_t){.state = m->state, .conn = m->why, .refusal = m->refusal, .received = m->received,
            .skipped = m->skipped, .unsent = m->conn ? os_conn_unsent(m->conn) : 0};
        const uint32_t waited = now_ms() - m->since;
        if (m->state == MQTT_WAITING && waited < m->wait_ms) {
            i.retry_ms = m->wait_ms - waited;
        }
        for (const message_t *g = m->messages; g; g = g->next) {
            i.pending += g->qos != 0;
            i.unsent += g->stage == TO_SEND ? g->p->len : 0;
        }
    }
    if (out) {
        *out = i;
    }
    return i.state;
}

static sub_t *sub_of(const mqtt_t *m, const char *filter)
{
    sub_t *s = m && filter ? m->subs : NULL;
    while (s && strcmp(s->filter, filter) != 0) {
        s = s->next;
    }
    return s;
}

bool mqtt_subscribe(mqtt_t *m, const char *filter, uint8_t qos)
{
    if (!m || m->closing || qos > 2 || !valid_filter(filter)) {
        return false;
    }
    sub_t *s = sub_of(m, filter);
    if (!s) {
        const size_t n = strlen(filter) + 1;
        s = calloc(1, sizeof *s + n);
        if (!s) {
            return false;
        }
        memcpy(s->filter, filter, n);
        sub_t **pp = &m->subs;
        while (*pp) {
            pp = &(*pp)->next;
        }
        *pp = s;
    }
    s->qos = qos;
    s->stage = TO_ASK;
    if (m->state == MQTT_ONLINE) {
        ask(m, s, false);
    }
    return true;
}

bool mqtt_unsubscribe(mqtt_t *m, const char *filter)
{
    sub_t *s = sub_of(m, filter);
    if (!s || m->closing || s->stage == TO_LEAVE || s->stage == LEAVING) {
        return false;
    }
    s->stage = TO_LEAVE;
    if (m->state == MQTT_ONLINE) {
        ask(m, s, true);
    }
    return true;
}

int mqtt_subscribed(const mqtt_t *m, const char *filter)
{
    const sub_t *s = sub_of(m, filter);
    if (!s || s->stage >= NOT_WANTED) {
        return -1;
    }
    return s->stage == HELD && m->state == MQTT_ONLINE;
}

void mqtt_close(mqtt_t *m)
{
    if (!m) {
        return;
    }
    if (m->polling) {
        m->closing = true; /* mqtt_poll() does it on its way out */
        return;
    }
    if (m->state == MQTT_ONLINE && !m->going && say_empty(m, DISCONNECT)) {
        /* What has not begun to go does not go: it would be cut. */
        while (m->control) {
            packet_t *p = m->control;
            os_conn_write(m->conn, p->bytes, p->len);
            m->control = p->next;
            free(p);
        }
        m->control_last = NULL;
    }
    mqtt_free(m);
}
