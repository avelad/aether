/*
 * os_conn.h against openssl's server and one of its own, os_lan.h's ports and
 * announcement, and sdk/lib/mqtt over os_conn.h against mqtt_broker.py.
 */
#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "appload_lan.h"
#include "appload_net.h"
#include "appload_private.h"
#include "appload_web.h"
#include "mqtt.h"
#include "os_conn.h"
#include "os_lan.h"
#include "svc_net.h"
#include "svc_netscan.h"

static int s_failed;

#define CHECK(what, ok)                                   \
    do {                                                  \
        const bool good_ = (ok);                          \
        printf("%s %s\n", good_ ? "ok  " : "FAIL", what); \
        s_failed += !good_;                               \
    } while (0)

/* --- the rest of the firmware ----------------------------------------------------- */

static const char *_Atomic s_manifest = "internet lan server";
static _Atomic char s_ip_end = '5';
static atomic_int s_announced, s_withdrawn;
static netscan_snapshot_t s_scan;
static atomic_uint s_cancelled;

bool appload_running_uses(const char *cap)
{
    return strstr(atomic_load(&s_manifest), cap) != NULL;
}

const char *appload_running_id(void)
{
    return "test";
}

void svc_net_get(net_status_t *out)
{
    *out = (net_status_t){.connected = true};
    snprintf(out->ip, sizeof out->ip, "192.168.1.%c", atomic_load(&s_ip_end));
}

void *appapi_calloc(size_t n, size_t size)
{
    return calloc(n, size);
}

void appapi_free(void *p)
{
    free(p);
}

int getaddrinfo(const char *name, const char *port, const struct addrinfo *hints, struct addrinfo **out)
{
    (void)hints;
    if (!strcmp(name, "nobody.test")) {
        return EAI_NONAME;
    }
    struct {
        struct addrinfo a;
        struct sockaddr_in to;
    } *r = calloc(1, sizeof *r);
    r->to.sin_family = AF_INET;
    r->to.sin_port = htons((uint16_t)(port ? atoi(port) : 0));
    if (inet_pton(AF_INET, name, &r->to.sin_addr) != 1) {
        inet_pton(AF_INET, "127.0.0.1", &r->to.sin_addr);
    }
    r->a = (struct addrinfo){.ai_family = AF_INET, .ai_socktype = SOCK_STREAM, .ai_addrlen = sizeof r->to,
        .ai_addr = (struct sockaddr *)&r->to};
    *out = &r->a;
    return 0;
}

void freeaddrinfo(struct addrinfo *a)
{
    free(a);
}

bool svc_netscan_start(netscan_job_t job, const char *target)
{
    s_scan = (netscan_snapshot_t){.job = job, .busy = true, .total = 254, .progress = 10};
    snprintf(s_scan.target, sizeof s_scan.target, "%s", target ? target : "");
    return true;
}

void svc_netscan_cancel(netscan_job_t job)
{
    atomic_fetch_or(&s_cancelled, 1U << job);
}

void svc_netscan_look(netscan_job_t job, void (*fn)(const netscan_snapshot_t *now, void *ctx), void *ctx)
{
    (void)job;
    fn(&s_scan, ctx);
}

bool svc_netscan_announce(const char *name, const char *type, uint16_t port, char *host, size_t cap)
{
    s_announced += !strcmp(name, "My page") && !strcmp(type, "_http._tcp") && port == 8080;
    snprintf(host, cap, "aether-1234");
    return true;
}

void svc_netscan_withdraw(void)
{
    s_withdrawn++;
}

/* --- os_conn.h ------------------------------------------------------------------------ */

static char *s_ca;
static uint16_t s_tls_port;

static char *slurp(const char *name)
{
    char path[300];
    snprintf(path, sizeof path, "%s/%s", getenv("TLS_DIR"), name);
    FILE *f = fopen(path, "rb");
    char *text = calloc(1, 8192);
    if (f) {
        text[fread(text, 1, 8191, f)] = '\0';
        fclose(f);
    }
    return text;
}

static os_conn_state_t settled(os_conn_t *n)
{
    for (int i = 0; i < 3000 && os_conn_state(n) == OS_CONN_CONNECTING; i++) {
        usleep(2000);
    }
    return os_conn_state(n);
}

/* Sends back what it reads until the end, slowly at first; then closes. */
static void *echo(void *arg)
{
    const int door = *(int *)arg;
    static uint8_t buf[70000];
    const int fd = accept(door, NULL, NULL);
    usleep(300 * 1000);
    for (ssize_t n; (n = read(fd, buf, sizeof buf)) > 0;) {
        for (ssize_t at = 0, k; at < n; at += k) {
            k = write(fd, buf + at, (size_t)(n - at));
            if (k <= 0) {
                break;
            }
        }
    }
    close(fd);
    return NULL;
}

static int door_at(uint16_t *port)
{
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in at = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    socklen_t n = sizeof at;
    if (bind(fd, (struct sockaddr *)&at, sizeof at) != 0 || listen(fd, 8) != 0 ||
        getsockname(fd, (struct sockaddr *)&at, &n) != 0) {
        abort();
    }
    *port = ntohs(at.sin_port);
    return fd;
}

static void conn_plain(void)
{
    uint16_t port;
    int door = door_at(&port);
    pthread_t t;
    pthread_create(&t, NULL, echo, &door);
    os_conn_cfg_t c = {.size = sizeof c, .host = "127.0.0.1", .port = port};
    os_conn_t *n = os_conn_open(&c);
    static uint8_t out[1000003];
    static uint8_t in[sizeof out + 1];
    for (size_t i = 0; i < sizeof out; i++) {
        out[i] = (uint8_t)(i * 31 % 251);
    }
    CHECK("a megabyte cannot be queued at once", !os_conn_write(n, out, sizeof out) && errno == EWOULDBLOCK);
    CHECK("what is queued while it connects waits", os_conn_write(n, out, OS_CONN_QUEUE) && os_conn_unsent(n) <= OS_CONN_QUEUE);
    size_t sent = OS_CONN_QUEUE;
    size_t got = 0;
    for (int i = 0; i < 20000 && got < sizeof out; i++) {
        const size_t room = OS_CONN_QUEUE - os_conn_unsent(n);
        const size_t len = sizeof out - sent < room ? sizeof out - sent : room;
        if (len && os_conn_write(n, out + sent, len)) {
            sent += len;
        }
        os_conn_wait(n, 5);
        for (int r; (r = os_conn_read(n, in + got, 7777 < sizeof in - got ? 7777 : sizeof in - got)) > 0;) {
            got += (size_t)r;
        }
    }
    CHECK("a megabyte goes and comes back", got == sizeof out && !memcmp(in, out, sizeof out));
    CHECK("nothing more to read", os_conn_read(n, in, 10) == -1 && errno == EWOULDBLOCK && os_conn_state(n) == OS_CONN_OPEN);
    os_conn_write(n, "bye", 3);
    os_conn_close(n);
    pthread_join(t, NULL);
    close(door);
    CHECK("a closed one is nobody's", os_conn_read(n, in, 10) == -1 && errno == EBADF);
}

static void *says_and_goes(void *arg)
{
    const int fd = accept(*(int *)arg, NULL, NULL);
    char all[64];
    size_t n = 0;
    for (ssize_t k; n < sizeof all && (k = read(fd, all + n, sizeof all - n)) > 0;) {
        n += (size_t)k;
        if (n >= 5) {
            break;
        }
    }
    const ssize_t w = write(fd, n == 5 && !memcmp(all, "hello", 5) ? "last words" : "??", 10);
    (void)w;
    close(fd);
    return NULL;
}

static void conn_ends(void)
{
    uint16_t port;
    int door = door_at(&port);
    pthread_t t;
    pthread_create(&t, NULL, says_and_goes, &door);
    os_conn_cfg_t c = {.size = sizeof c, .host = "a.test", .port = port};
    os_conn_t *n = os_conn_open(&c);
    char in[32] = "";
    os_conn_write(n, "hello", 5);
    pthread_join(t, NULL);
    for (int i = 0; i < 1000 && os_conn_state(n) != OS_CONN_CLOSED; i++) {
        usleep(2000);
    }
    CHECK("the other end closed", os_conn_state(n) == OS_CONN_CLOSED && !os_conn_write(n, "x", 1) && errno == ENOTCONN);
    CHECK("what it said is still there", os_conn_read(n, in, 4) == 4 && os_conn_read(n, in + 4, 20) == 6 && !strcmp(in, "last words"));
    CHECK("and then the end", os_conn_read(n, in, 4) == 0 && os_conn_wait(n, 0));
    os_conn_close(n);
    close(door);
    n = os_conn_open(&c);
    CHECK("nobody there", settled(n) == OS_CONN_E_CONNECT && os_conn_read(n, in, 4) == -1 && errno == EIO);
    os_conn_close(n);
    c.host = "nobody.test";
    n = os_conn_open(&c);
    CHECK("no such name", settled(n) == OS_CONN_E_CONNECT);
    os_conn_close(n);
    c.host = "8.8.8.8";
    atomic_store(&s_manifest, "lan server");
    n = os_conn_open(&c);
    CHECK("outside the manifest", settled(n) == OS_CONN_E_DENIED);
    os_conn_close(n);
    atomic_store(&s_manifest, "internet lan server");
    c.port = 0;
    CHECK("no port", !os_conn_open(&c));
}

static void conn_tls(void)
{
    static const char *const ALPN[] = {"nothing", "mqtt", NULL}; /* openssl refuses a list without its own */
    os_tls_cfg_t tls = {.size = sizeof tls, .ca_pem = s_ca, .server_name = "aether.test", .alpn = ALPN};
    os_conn_cfg_t c = {.size = sizeof c, .host = "127.0.0.1", .port = s_tls_port, .secure = true, .tls = &tls};
    os_conn_t *n = os_conn_open(&c);
    char in[32] = "";
    os_conn_write(n, "Olleh\n", 6);
    CHECK("TLS", settled(n) == OS_CONN_OPEN);
    size_t got = 0;
    for (int i = 0; i < 1000 && got < 6; i++) {
        const int r = os_conn_read(n, in + got, sizeof in - 1 - got);
        got += r > 0 ? (size_t)r : 0;
        os_conn_wait(n, 5);
    }
    CHECK("openssl reads it backwards", !strcmp(in, "hellO\n"));
    os_conn_close(n);
    tls.server_name = "other.test";
    n = os_conn_open(&c);
    CHECK("somebody else's certificate", settled(n) == OS_CONN_E_CERT);
    os_conn_close(n);
}

/* --- os_lan.h --------------------------------------------------------------------------- */

static os_lan_state_t ports_done(os_lan_info_t *i)
{
    i->size = sizeof *i;
    for (int k = 0; k < 3000 && os_lan_ports_info(i) == OS_LAN_BUSY; k++) {
        usleep(2000);
    }
    return i->state;
}

static void ports(void)
{
    uint16_t open1;
    uint16_t open2;
    uint16_t shut;
    const int a = door_at(&open1);
    const int b = door_at(&open2);
    close(door_at(&shut));
    os_lan_info_t i;
    uint16_t list[40];
    for (int k = 0; k < 40; k++) {
        list[k] = shut;
    }
    list[0] = open1;
    list[39] = open2;
    CHECK("ports start", os_lan_ports_start("a.test", list, 40));
    CHECK("and end", ports_done(&i) == OS_LAN_DONE && i.count == 2 && i.done == 40 && i.of == 40 && !strcmp(i.ip, "127.0.0.1"));
    CHECK("the two that are open", os_lan_port(0) == OS_LAN_PORT_OPEN && os_lan_port(39) == OS_LAN_PORT_OPEN);
    CHECK("and one that is not", os_lan_port(1) == OS_LAN_PORT_CLOSED && os_lan_port(40) == OS_LAN_PORT_WAITING);
    CHECK("no such name", os_lan_ports_start("nobody.test", list, 1) && ports_done(&i) == OS_LAN_E_NAME);
    atomic_store(&s_manifest, "lan server");
    CHECK("outside the manifest", os_lan_ports_start("8.8.8.8", list, 1) && ports_done(&i) == OS_LAN_E_DENIED);
    atomic_store(&s_manifest, "internet lan server");
    CHECK("too many", !os_lan_ports_start("a.test", list, 0) && !os_lan_ports_start("a.test", list, OS_LAN_PORTS_MAX + 1));
    os_lan_ports_start("a.test", list, 40);
    os_lan_ports_stop();
    CHECK("stopped", os_lan_ports_info(&i) == OS_LAN_IDLE && os_lan_port(0) == OS_LAN_PORT_WAITING);
    close(a);
    close(b);
}

static void announce(void)
{
    CHECK("bad types", !os_lan_announce("x", "http._tcp", 1) && !os_lan_announce("x", "_http._xyz", 1) &&
                           !os_lan_announce("x", "_a.b._tcp", 1) && !os_lan_announce("x", "_waytoolongforatype._tcp", 1) &&
                           !os_lan_announce("", "_http._tcp", 1) && !os_lan_announce("x", "_http._tcp", 0));
    CHECK("announced", os_lan_announce("My page", "_http._tcp", 8080));
    for (int k = 0; k < 500 && !*os_lan_announced(); k++) {
        usleep(2000);
    }
    CHECK("with its name", !strcmp(os_lan_announced(), "aether-1234.local") && s_announced == 1);
    atomic_store(&s_ip_end, '6');
    for (int k = 0; k < 1000 && s_announced < 2; k++) {
        usleep(2000);
    }
    CHECK("again when the address changes", s_announced == 2);
    os_lan_withdraw();
    for (int k = 0; k < 500 && !s_withdrawn; k++) {
        usleep(2000);
    }
    CHECK("withdrawn", s_withdrawn == 1 && !*os_lan_announced());
    atomic_store(&s_manifest, "internet lan");
    CHECK("not without \"server\"", !os_lan_announce("My page", "_http._tcp", 8080));
    atomic_store(&s_manifest, "internet lan server");
}

static void scans(void)
{
    os_lan_info_t i = {.size = sizeof i};
    os_lan_device_t d = {.size = sizeof d};
    os_lan_hop_t h = {.size = sizeof h};
    CHECK("nothing before it asks", os_lan_info(OS_LAN_DEVICES, &i) == OS_LAN_IDLE && !os_lan_device(0, &d));
    CHECK("devices", os_lan_start(OS_LAN_DEVICES, NULL) && os_lan_info(OS_LAN_DEVICES, &i) == OS_LAN_BUSY && i.done == 10 && i.of == 254);
    s_scan.busy = false;
    s_scan.host_count = 1;
    netscan_host_t *n = &s_scan.hosts[0];
    snprintf(n->ip, sizeof n->ip, "192.168.1.9");
    snprintf(n->friendly, sizeof n->friendly, "Kitchen");
    n->has_mac = n->is_gateway = true;
    n->mac[5] = 7;
    d.size = offsetof(os_lan_device_t, maker);
    snprintf(d.maker, sizeof d.maker, "untouched");
    CHECK("one, as an older app sees it", os_lan_device(0, &d) && !strcmp(d.name, "Kitchen") && !strcmp(d.maker, "untouched"));
    d.size = sizeof d;
    CHECK("one, whole", os_lan_device(0, &d) && d.gateway && d.mac[5] == 7 && d.rtt_ms == -1 && !*d.maker && d.size == sizeof d);
    CHECK("no more", !os_lan_device(1, &d) && !os_lan_device(-1, &d));
    atomic_store(&s_manifest, "lan");
    CHECK("a route outside needs \"internet\"", !os_lan_start(OS_LAN_ROUTE, "8.8.8.8") && !os_lan_start(OS_LAN_ROUTE, "example.org"));
    CHECK("not at home", os_lan_start(OS_LAN_ROUTE, "192.168.1.1") && os_lan_start(OS_LAN_ROUTE, "nas.local"));
    atomic_store(&s_manifest, "internet lan server");
    s_scan.hop_count = 2;
    snprintf(s_scan.hops[1].ip, sizeof s_scan.hops[1].ip, "10.0.0.1");
    s_scan.hops[1].rtt_ms = 12;
    CHECK("a silent hop", os_lan_hop(0, &h) && !*h.ip && h.rtt_ms == -1);
    CHECK("and one that answers", os_lan_hop(1, &h) && !strcmp(h.ip, "10.0.0.1") && h.rtt_ms == 12 && !os_lan_hop(2, &h));
    s_scan.busy = false;
    s_scan.error = NETSCAN_ERROR_RESOLVE;
    CHECK("no such name", os_lan_info(OS_LAN_ROUTE, NULL) == OS_LAN_E_NAME);
    s_scan.error = NETSCAN_ERROR_NONE;
}

/* --- mqtt.h -------------------------------------------------------------------------------- */

typedef struct {
    int n;
    char all[400]; /* "topic=data;..." of the short ones */
    size_t longest;
    bool ok, retained;
    mqtt_t *close;
} heard_t;

static void heard(const mqtt_msg_t *m, void *ctx)
{
    heard_t *h = ctx;
    h->n++;
    h->ok = m->data[m->len] == '\0';
    h->retained = m->retained;
    h->longest = m->len > h->longest ? m->len : h->longest;
    if (m->len < 40) {
        const size_t at = strlen(h->all);
        snprintf(h->all + at, sizeof h->all - at, "%s=%s;", m->topic, m->data);
    }
    if (h->close) {
        mqtt_close(h->close);
        h->close = NULL;
    }
}

static uint16_t s_broker;

static mqtt_t *client(const char *id, heard_t *h, bool persistent)
{
    memset(h, 0, sizeof *h);
    return mqtt_open(&(mqtt_cfg_t){.host = "127.0.0.1", .port = s_broker, .client_id = id, .persistent = persistent,
        .on_message = heard, .ctx = h, .keep_alive_s = 2, .max = 100000});
}

static mqtt_t *s_also; /* another that lives meanwhile */

#define UNTIL(m, ms, cond)                                    \
    do {                                                      \
        for (int k_ = 0; k_ < (ms) / 2 && !(cond); k_++) {    \
            mqtt_poll(m);                                     \
            mqtt_poll(s_also);                                \
            usleep(2000);                                     \
        }                                                     \
    } while (0)

static int pending(const mqtt_t *m)
{
    mqtt_info_t i;
    mqtt_info(m, &i);
    return i.pending;
}

static void mqtt_words(void)
{
    /* The standard's own examples, §4.7.1. */
    static const struct {
        const char *f, *t;
        bool yes;
    } M[] = {{"sport/tennis/player1/#", "sport/tennis/player1", true}, {"sport/tennis/player1/#", "sport/tennis/player1/ranking", true},
        {"sport/tennis/player1/#", "sport/tennis/player1/score/wimbledon", true}, {"sport/#", "sport", true},
        {"#", "a/b", true}, {"sport/tennis/+", "sport/tennis/player1", true},
        {"sport/tennis/+", "sport/tennis/player1/ranking", false}, {"sport/+", "sport", false}, {"sport/+", "sport/", true},
        {"+/+", "/finance", true}, {"/+", "/finance", true}, {"+", "/finance", false}, {"#", "$SYS/x", false},
        {"+/monitor/Clients", "$SYS/monitor/Clients", false}, {"$SYS/#", "$SYS/x", true}, {"a/+/c", "a/b/c", true},
        {"a/+/#", "a/b", true}, {"a/b", "a/bc", false}, {"a/bc", "a/b", false}, {"a/#", "ab", false}};
    bool ok = true;
    for (size_t i = 0; i < sizeof M / sizeof M[0]; i++) {
        if (mqtt_matches(M[i].f, M[i].t) != M[i].yes) {
            printf("     %s %s\n", M[i].f, M[i].t);
            ok = false;
        }
    }
    CHECK("the standard's examples of filters", ok);
    CHECK("no host, or persistent without a name", !mqtt_open(&(mqtt_cfg_t){0}) && !mqtt_open(&(mqtt_cfg_t){.host = "a", .persistent = true}));
}

static void mqtt_talk(void)
{
    heard_t h;
    heard_t h2;
    mqtt_t *m = client("one", &h, false);
    mqtt_t *w = client(NULL, &h2, false);
    s_also = w;
    CHECK("bad filters", !mqtt_subscribe(m, "a/#/b", 0) && !mqtt_subscribe(m, "a+", 0) && !mqtt_subscribe(m, "", 0) && !mqtt_subscribe(m, "a#", 0));
    CHECK("asked before there is a connection", mqtt_subscribe(w, "t/#", 2) && mqtt_subscribed(w, "t/#") == 0);
    CHECK("QoS 0 needs one", !mqtt_publish(m, "t/a", "x", 1, 0, false));
    CHECK("bad topics", !mqtt_publish(m, "t/+", "x", 1, 1, false) && !mqtt_publish(m, "\xff", "x", 1, 1, false));
    UNTIL(m, 5000, mqtt_subscribed(w, "t/#") == 1 && mqtt_info(m, NULL) == MQTT_ONLINE);
    CHECK("online, and the broker agrees", mqtt_subscribed(w, "t/#") == 1);
    for (uint8_t q = 0; q < 3; q++) {
        char data[2] = {(char)('0' + q), 0};
        mqtt_publish(m, "t/q", data, 1, q, false);
    }
    CHECK("two are to be confirmed", pending(m) == 2);
    UNTIL(m, 3000, h2.n == 3 && !pending(m));
    CHECK("the three kinds, in order", !strcmp(h2.all, "t/q=0;t/q=1;t/q=2;") && !pending(m));
    char *big = malloc(200000);
    memset(big, 'b', 200000);
    CHECK("99999 bytes", mqtt_publish(m, "t/big", big, 99999, 1, false));
    UNTIL(m, 5000, h2.n == 4);
    CHECK("arrive whole", h2.longest == 99999 && h2.ok);
    mqtt_publish(m, "t/bigger", big, 100001, 2, false);
    UNTIL(m, 5000, !pending(m));
    mqtt_publish(m, "t/huge", big, 200000, 1, false);
    mqtt_publish(m, "t/z", "after", 5, 1, false);
    UNTIL(m, 5000, h2.n == 5);
    mqtt_info_t i;
    mqtt_info(w, &i);
    CHECK("longer ones are skipped, and it goes on", i.skipped == 2 && strstr(h2.all, "t/z=after;"));
    CHECK("too much to keep", !mqtt_publish(m, "t/a", big, 300000, 1, false));
    free(big);
    int queued = 0;
    while (queued < 100 && mqtt_publish(m, "t/many", "m", 1, (uint8_t)(1 + queued % 2), false)) {
        queued++;
    }
    CHECK("64 wait at most", queued == 64);
    UNTIL(m, 5000, h2.n == 69 && !pending(m));
    CHECK("and all arrive once", h2.n == 69 && !pending(m));
    CHECK("the broker refuses a filter", mqtt_subscribe(w, "no/x", 0));
    UNTIL(m, 2000, mqtt_subscribed(w, "no/x") == -1);
    CHECK("and that is told", mqtt_subscribed(w, "no/x") == -1);
    mqtt_publish(m, "t/kept", "old", 3, 1, true);
    UNTIL(m, 2000, h2.n == 70);
    CHECK("one that is kept comes as new first", !h2.retained);
    mqtt_subscribe(w, "t/kept", 0);
    UNTIL(m, 2000, h2.n == 71);
    CHECK("and as kept to who comes later", h2.retained);
    CHECK("no longer interested", mqtt_unsubscribe(w, "t/#") && mqtt_unsubscribe(w, "t/kept"));
    UNTIL(m, 1000, false);
    mqtt_publish(m, "t/q", "?", 1, 1, false);
    UNTIL(m, 5000, false); /* over two keep-alives with nothing to say */
    mqtt_info(w, &i);
    CHECK("nothing comes any more", h2.n == 71);
    CHECK("and both are still online", i.state == MQTT_ONLINE && mqtt_info(m, NULL) == MQTT_ONLINE && i.conn == OS_CONN_CONNECTING);
    s_also = NULL;
    mqtt_close(m);
    mqtt_close(w);
}

static void mqtt_wrong(void)
{
    heard_t h;
    heard_t h2;
    mqtt_info_t i;
    mqtt_cfg_t c = {.host = "127.0.0.1", .port = s_broker, .client_id = "locked", .user = "me", .password = "no"};
    mqtt_t *m = mqtt_open(&c);
    UNTIL(m, 3000, mqtt_info(m, &i) == MQTT_REFUSED);
    CHECK("a wrong password is final", i.state == MQTT_REFUSED && i.refusal == 4);
    mqtt_close(m);
    c.password = "pásame";
    m = mqtt_open(&c);
    UNTIL(m, 3000, mqtt_info(m, NULL) == MQTT_ONLINE);
    CHECK("the right one", mqtt_info(m, NULL) == MQTT_ONLINE);
    mqtt_close(m);
    m = client("busy", &h, false);
    UNTIL(m, 3000, mqtt_info(m, &i) == MQTT_WAITING);
    CHECK("a busy broker", i.state == MQTT_WAITING && i.retry_ms > 0 && i.retry_ms <= 1000);
    UNTIL(m, 3000, mqtt_info(m, NULL) == MQTT_ONLINE);
    CHECK("is asked again", mqtt_info(m, NULL) == MQTT_ONLINE);
    mqtt_close(m);
    m = client("garbage", &h, false);
    UNTIL(m, 4000, mqtt_info(m, NULL) == MQTT_ONLINE);
    mqtt_info(m, &i);
    CHECK("one that does not speak MQTT, then does", i.state == MQTT_ONLINE && i.conn != OS_CONN_CONNECTING);
    mqtt_close(m);
    atomic_store(&s_manifest, "lan");
    m = mqtt_open(&(mqtt_cfg_t){.host = "8.8.8.8"});
    UNTIL(m, 3000, mqtt_info(m, NULL) == MQTT_DENIED);
    CHECK("outside the manifest", mqtt_info(m, NULL) == MQTT_DENIED);
    mqtt_close(m);
    atomic_store(&s_manifest, "internet lan server");
    /* A will: "victim" is cut by a second connection with its name. */
    m = client("watcher", &h, false);
    mqtt_subscribe(m, "will/#", 1);
    UNTIL(m, 3000, mqtt_subscribed(m, "will/#") == 1);
    c = (mqtt_cfg_t){.host = "127.0.0.1", .port = s_broker, .client_id = "victim", .will_topic = "will/victim", .will_data = "lost", .will_qos = 1};
    mqtt_t *v = mqtt_open(&c);
    s_also = v;
    UNTIL(m, 3000, mqtt_info(v, NULL) == MQTT_ONLINE);
    mqtt_t *thief = client("victim", &h2, false);
    UNTIL(thief, 3000, mqtt_info(thief, NULL) == MQTT_ONLINE);
    UNTIL(m, 3000, h.n);
    CHECK("a will", !strcmp(h.all, "will/victim=lost;"));
    s_also = NULL;
    mqtt_close(v);
    mqtt_close(thief);
    v = mqtt_open(&c);
    s_also = m;
    UNTIL(v, 3000, mqtt_info(v, NULL) == MQTT_ONLINE);
    mqtt_close(v);
    s_also = NULL;
    UNTIL(m, 500, false);
    CHECK("not when it says goodbye", h.n == 1);
    h.close = m;
    mqtt_publish(m, "will/me", "x", 1, 0, false);
    for (int k = 0; k < 1000 && h.close; k++) {
        mqtt_poll(m);
        usleep(2000);
    }
    CHECK("closed from its own callback", h.n == 2 && !h.close);
}

/* The broker cuts the connection at each point where something is on its way. */
static void mqtt_lossy(void)
{
    heard_t h;
    heard_t h2;
    heard_t h3;
    mqtt_t *w = client("listener", &h2, false);
    mqtt_subscribe(w, "l/#", 2);
    s_also = w;
    mqtt_t *m = client("lossy", &h, true);
    UNTIL(m, 3000, mqtt_subscribed(w, "l/#") == 1);
    mqtt_publish(m, "l/1", "a", 1, 1, false);
    mqtt_publish(m, "l/2/late", "b", 1, 2, false);
    UNTIL(m, 25000, h2.n >= 2 && !pending(m));
    CHECK("lost before and after they came: once each", !pending(m) && !strcmp(h2.all, "l/1=a;l/2/late=b;"));
    mqtt_close(m);
    s_also = NULL;
    m = client("lossy2", &h3, true);
    mqtt_subscribe(m, "l/#", 2);
    UNTIL(m, 3000, mqtt_subscribed(m, "l/#") == 1);
    mqtt_publish(w, "l/x", "c", 1, 2, false);
    s_also = w;
    UNTIL(m, 6000, h3.n && mqtt_info(m, NULL) != MQTT_ONLINE);
    mqtt_publish(w, "l/y", "d", 1, 1, false); /* while it is away */
    UNTIL(m, 8000, h3.n >= 2);
    UNTIL(m, 300, false);
    CHECK("a session is kept, and QoS 2 does not repeat", !strcmp(h3.all, "l/x=c;l/y=d;"));
    s_also = NULL;
    mqtt_close(m);
    mqtt_close(w);
}

/* A broker that stops answering: noticed by the ping, 1 + 15 s. */
static void *mqtt_mute(void *arg)
{
    heard_t h;
    mqtt_t *m = client("mute", &h, false);
    bool online = false;
    mqtt_info_t i = {0};
    for (int k = 0; k < 12000; k++) {
        mqtt_poll(m);
        mqtt_info(m, &i);
        online |= i.state == MQTT_ONLINE;
        if (online && i.conn != OS_CONN_CONNECTING && i.state == MQTT_ONLINE) {
            break;
        }
        usleep(2000);
    }
    *(bool *)arg = online && i.conn == OS_CONN_E_CUT && i.state == MQTT_ONLINE;
    mqtt_close(m);
    return NULL;
}

static void *app(void *arg)
{
    (void)arg;
    s_ca = slurp("ca.pem");
    s_tls_port = (uint16_t)atoi(getenv("TLS_PORT"));
    char *text = slurp("broker.port");
    s_broker = (uint16_t)atoi(text);
    free(text);
    bool back = false;
    pthread_t t;
    pthread_create(&t, NULL, mqtt_mute, &back);
    conn_plain();
    conn_ends();
    conn_tls();
    ports();
    announce();
    scans();
    mqtt_words();
    mqtt_talk();
    mqtt_wrong();
    mqtt_lossy();
    pthread_join(t, NULL);
    CHECK("a broker that went silent is dialled again", back);
    char *err = slurp("broker.err");
    CHECK("the broker has no complaints", !*err);
    printf("%s", err);
    free(err);
    free(s_ca);
    /* Left behind on purpose. */
    os_lan_announce("My page", "_http._tcp", 8080);
    for (int k = 0; k < 500 && !*os_lan_announced(); k++) {
        usleep(2000);
    }
    static uint16_t many[OS_LAN_PORTS_MAX];
    for (int k = 0; k < OS_LAN_PORTS_MAX; k++) {
        many[k] = (uint16_t)(k + 1);
    }
    os_lan_ports_start("a.test", many, OS_LAN_PORTS_MAX);
    CHECK("a connection is left open", settled(os_conn_open(&(os_conn_cfg_t){.size = sizeof(os_conn_cfg_t), .host = "127.0.0.1", .port = s_broker})) == OS_CONN_OPEN);
    return NULL;
}

int main(void)
{
    pthread_t t;
    appload_net_begin();
    appload_tls_begin();
    appload_web_begin();
    pthread_create(&t, NULL, app, NULL);
    pthread_join(t, NULL);
    const int before = s_withdrawn;
    const bool out = appload_net_quiesce();
    CHECK("the task is out", out);
    CHECK("three were left", appload_web_end(out) == 3);
    appload_lan_end();
    CHECK("nor TLS", appload_tls_end(out) == 0);
    CHECK("no socket was left", appload_net_end() == 0);
    CHECK("the announcement is withdrawn", s_withdrawn == before + 1);
    CHECK("and the scans cancelled", s_cancelled == (1U << NETSCAN_SCAN | 1U << NETSCAN_ROUTE));
    printf(s_failed ? "appload_lan: %d failed\n" : "appload_lan: ok\n", s_failed);
    return s_failed != 0;
}
