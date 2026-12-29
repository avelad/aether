/*
 * The sockets, the TLS and the ping an app from the card is given
 * (appload_net.c, appload_tls.c, appload_ping.c), as threads on this machine.
 *
 * What the device cannot survive is a task deleted inside a network call, so
 * most of this is about getting out: whatever a call waits for, it must be back
 * soon after the app starts to close. The peer is the host's own stack, and for
 * TLS an `openssl s_server` started by run_appload_net.sh, whose certificates
 * and fingerprint come from openssl too.
 */
#include <arpa/inet.h>
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <sys/time.h>
#include <unistd.h>

#include "appload_net.h"
#include "appload_private.h"
#include "os_net.h"
#include "os_tls.h"
#include "svc_net.h"

int appapi_socket(int, int, int);
int appapi_close(int);
int appapi_connect(int, const struct sockaddr *, socklen_t);
int appapi_bind(int, const struct sockaddr *, socklen_t);
int appapi_listen(int, int);
int appapi_accept(int, struct sockaddr *, socklen_t *);
ssize_t appapi_recv(int, void *, size_t, int);
ssize_t appapi_read(int, void *, size_t);
ssize_t appapi_send(int, const void *, size_t, int);
ssize_t appapi_sendto(int, const void *, size_t, int, const struct sockaddr *, socklen_t);
int appapi_setsockopt(int, int, int, const void *, socklen_t);
int appapi_getsockopt(int, int, int, void *, socklen_t *);
int appapi_getsockname(int, struct sockaddr *, socklen_t *);
int appapi_fcntl(int, int, ...);
int appapi_ioctl(int, unsigned long, ...);
int appapi_poll(struct pollfd *, nfds_t, int);
int appapi_select(int, fd_set *, fd_set *, fd_set *, struct timeval *);
int appapi_getaddrinfo(const char *, const char *, const struct addrinfo *, struct addrinfo **);
void appapi_freeaddrinfo(struct addrinfo *);

static int s_failed;

#define CHECK(what, ok)                                    \
    do {                                                   \
        const bool good_ = (ok);                           \
        printf("%s %s\n", good_ ? "ok  " : "FAIL", what);  \
        s_failed += !good_;                                \
    } while (0)

/* --- the rest of the firmware ---------------------------------------------------- */

static const char *_Atomic s_manifest = "internet lan server";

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
    /* A network that uses public addresses for itself: RFC 5737's. */
    *out = (net_status_t){.connected = true, .backend = NET_BACKEND_WIFI, .ip = "203.0.113.7",
        .netmask = "255.255.255.0", .gw = "203.0.113.1", .ssid = "home", .rssi = -51};
}

static atomic_int s_blocks;

void *appapi_calloc(size_t n, size_t size)
{
    atomic_fetch_add(&s_blocks, 1);
    return calloc(n, size);
}

void appapi_free(void *p)
{
    if (p) {
        atomic_fetch_sub(&s_blocks, 1);
    }
    free(p);
}

/* A resolver that takes its time over one name; the rest is this machine. */
static atomic_int s_slow_done;

int getaddrinfo(const char *name, const char *port, const struct addrinfo *hints, struct addrinfo **out)
{
    (void)hints;
    if (name && !strcmp(name, "slow.test")) {
        usleep(1500 * 1000);
        atomic_fetch_add(&s_slow_done, 1);
    }
    if (name && !strcmp(name, "nobody.test")) {
        return EAI_NONAME;
    }
    struct addrinfo *a = calloc(1, sizeof *a + sizeof(struct sockaddr_in));
    struct sockaddr_in *in = (struct sockaddr_in *)(void *)(a + 1);
    in->sin_family = AF_INET;
    in->sin_port = htons((uint16_t)(port ? atoi(port) : 0));
    in->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    *a = (struct addrinfo){.ai_family = AF_INET, .ai_socktype = SOCK_STREAM, .ai_addrlen = sizeof *in,
        .ai_addr = (struct sockaddr *)in};
    *out = a;
    return 0;
}

void freeaddrinfo(struct addrinfo *a)
{
    free(a);
}

/* --- helpers ----------------------------------------------------------------------- */

static struct sockaddr_in at(const char *ip, int port)
{
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons((uint16_t)port)};
    assert(inet_pton(AF_INET, ip, &a.sin_addr) == 1);
    return a;
}

#define SA(a) ((const struct sockaddr *)&(a)), sizeof(a)

static int listener(int *port)
{
    const int fd = appapi_socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a = at("127.0.0.1", 0);
    socklen_t n = sizeof a;
    assert(fd >= 0 && appapi_bind(fd, SA(a)) == 0 && appapi_listen(fd, 4) == 0);
    assert(appapi_getsockname(fd, (struct sockaddr *)&a, &n) == 0);
    *port = ntohs(a.sin_port);
    return fd;
}

typedef struct {
    void (*fn)(void *);
    void *arg;
} job_t;

static void *job_run(void *p)
{
    job_t j = *(job_t *)p;
    free(p);
    j.fn(j.arg);
    return NULL;
}

static pthread_t task(void (*fn)(void *), void *arg)
{
    job_t *j = malloc(sizeof *j);
    *j = (job_t){fn, arg};
    pthread_t t;
    pthread_create(&t, NULL, job_run, j);
    return t;
}

typedef struct {
    int fd, port;
    const char *what;
    int r, e;
    uint32_t took;
} call_t;

static void do_call(void *p)
{
    call_t *c = p;
    char buf[16];
    const uint32_t from = appload_net_now();
    if (!strcmp(c->what, "recv")) {
        c->r = (int)appapi_recv(c->fd, buf, sizeof buf, 0);
    } else if (!strcmp(c->what, "accept")) {
        c->r = appapi_accept(c->fd, NULL, NULL);
    } else if (!strcmp(c->what, "poll")) {
        struct pollfd f = {.fd = c->fd, .events = POLLIN};
        c->r = appapi_poll(&f, 1, -1);
    } else if (!strcmp(c->what, "select")) {
        fd_set s;
        FD_ZERO(&s);
        FD_SET(c->fd, &s);
        c->r = appapi_select(c->fd + 1, &s, NULL, NULL, NULL);
    } else if (!strcmp(c->what, "getaddrinfo")) {
        struct addrinfo *a = NULL;
        c->r = appapi_getaddrinfo("slow.test", "80", NULL, &a) ? -1 : 0;
    } else if (!strcmp(c->what, "send")) {
        static char big[8 << 20];
        c->r = (int)appapi_send(c->fd, big, sizeof big, 0) == (int)sizeof big ? 0 : -1;
    } else if (!strcmp(c->what, "tls")) {
        os_tls_t *t;
        c->r = os_tls_open("127.0.0.1", (uint16_t)c->port, NULL, &t) == OS_TLS_OK ? 0 : -1;
    }
    c->e = errno;
    c->took = appload_net_now() - from;
}

/* A connected pair of the app's sockets. */
static void pair(int out[2], int *lfd)
{
    int port;
    *lfd = listener(&port);
    out[0] = appapi_socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a = at("127.0.0.1", port);
    const int r = appapi_connect(out[0], SA(a));
    assert(r == 0 || errno == EINPROGRESS);
    struct pollfd f = {.fd = *lfd, .events = POLLIN};
    for (int i = 0; i < 200 && appapi_poll(&f, 1, 0) != 1; i++) {
        usleep(5000);
    }
    out[1] = appapi_accept(*lfd, NULL, NULL);
    assert(out[1] >= 0);
}

/* --- closing the app ---------------------------------------------------------------- */

static void closing(void)
{
    static const char *const WHAT[] = {"recv", "accept", "poll", "select", "getaddrinfo", "send", "tls"};
    for (size_t i = 0; i < sizeof WHAT / sizeof WHAT[0]; i++) {
        appload_net_begin();
        appload_tls_begin();
        int p[2];
        int lfd;
        pair(p, &lfd);
        int port;
        const int silent = listener(&port);
        call_t c = {.fd = strcmp(WHAT[i], "accept") ? p[0] : lfd, .port = port, .what = WHAT[i]};
        const pthread_t t = task(do_call, &c);
        usleep(400 * 1000);
        const uint32_t from = appload_net_now();
        const bool out = appload_net_quiesce();
        const uint32_t took = appload_net_now() - from;
        pthread_join(t, NULL);
        char line[96];
        snprintf(line, sizeof line, "closing: %s comes back in %u ms", WHAT[i], took);
        CHECK(line, out && took < 500 && c.r == -1 && c.took >= 300);
        snprintf(line, sizeof line, "closing: %s says why", WHAT[i]);
        CHECK(line, c.e == ECONNABORTED);
        appload_tls_end(out);
        const unsigned left = appload_net_end();
        CHECK("closing: its sockets are closed", left >= 4 && fcntl(silent, F_GETFD) == -1 && fcntl(p[0], F_GETFD) == -1);
    }
    errno = 0;
    CHECK("closed: a call is refused", appapi_socket(AF_INET, SOCK_STREAM, 0) == -1 && errno == ECONNABORTED);
    usleep(1600 * 1000);
    CHECK("closed: the resolver ended on its own", atomic_load(&s_slow_done) == 1);
}

/* --- calls --------------------------------------------------------------------------- */

static void on_ui(void)
{
    int p[2];
    int lfd;
    pair(p, &lfd);
    char buf[8];
    CHECK("ui: recv does not wait", appapi_recv(p[0], buf, sizeof buf, 0) == -1 && errno == EWOULDBLOCK);
    CHECK("ui: accept does not wait", appapi_accept(lfd, NULL, NULL) == -1 && errno == EWOULDBLOCK);
    struct pollfd f = {.fd = p[0], .events = POLLIN};
    const uint32_t from = appload_net_now();
    CHECK("ui: poll only looks", appapi_poll(&f, 1, 5000) == 0 && appload_net_now() - from < 200);
    struct addrinfo *a = NULL;
    CHECK("ui: a name is not looked up", appapi_getaddrinfo("host.test", "80", NULL, &a) != 0 && !a);
    CHECK("ui: an address is", appapi_getaddrinfo("127.0.0.1", "80", NULL, &a) == 0 && a);
    appapi_freeaddrinfo(a);
    CHECK("ui: and freed", atomic_load(&s_blocks) == 0);
    os_tls_t *t;
    CHECK("ui: no handshake", os_tls_open("127.0.0.1", 443, NULL, &t) == OS_TLS_E_TASK);
    CHECK("send and receive", appapi_send(p[1], "hello", 5, 0) == 5 && (usleep(50000), true) &&
        appapi_read(p[0], buf, sizeof buf) == 5 && !memcmp(buf, "hello", 5));
    int n = 0;
    appapi_send(p[1], "abc", 3, 0);
    usleep(50000);
    CHECK("FIONREAD", appapi_ioctl(p[0], FIONREAD, &n) == 0 && n == 3);
    CHECK("O_NONBLOCK reads as it was set", !(appapi_fcntl(p[0], F_GETFL) & O_NONBLOCK) &&
        appapi_fcntl(p[0], F_SETFL, O_NONBLOCK) == 0 && (appapi_fcntl(p[0], F_GETFL) & O_NONBLOCK));
    const int foreign = dup(1);
    CHECK("another's descriptor is not the app's", appapi_close(foreign) == -1 && errno == EBADF &&
        fcntl(foreign, F_GETFD) != -1 && appapi_recv(foreign, buf, 1, 0) == -1 && errno == EBADF);
    close(foreign);
    appapi_close(p[0]);
    appapi_close(p[1]);
    appapi_close(lfd);
    int many[20];
    int got = 0;
    while (got < 20 && (many[got] = appapi_socket(AF_INET, SOCK_DGRAM, 0)) >= 0) {
        got++;
    }
    CHECK("sixteen sockets and no more", got == 16 && errno == EMFILE);
    while (got) {
        appapi_close(many[--got]);
    }
}

static void read_slowly(void *p)
{
    const call_t *c = p;
    static char buf[1 << 16];
    size_t total = 0;
    ssize_t n;
    while (total < (8u << 20) && (n = appapi_recv(c->fd, buf, sizeof buf, 0)) > 0) {
        total += (size_t)n;
        usleep(200);
    }
    ((call_t *)p)->r = total == (8u << 20);
}

static void in_a_task(void *arg)
{
    (void)arg;
    int p[2];
    int lfd;
    pair(p, &lfd);
    char buf[8];
    const struct timeval quarter = {.tv_usec = 250000};
    struct timeval back = {0};
    socklen_t n = sizeof back;
    appapi_setsockopt(p[0], SOL_SOCKET, SO_RCVTIMEO, &quarter, sizeof quarter);
    CHECK("SO_RCVTIMEO is kept", appapi_getsockopt(p[0], SOL_SOCKET, SO_RCVTIMEO, &back, &n) == 0 && !back.tv_sec &&
        back.tv_usec == 250000);
    uint32_t from = appload_net_now();
    const bool timed = appapi_recv(p[0], buf, sizeof buf, 0) == -1 && errno == EWOULDBLOCK;
    const uint32_t took = appload_net_now() - from;
    CHECK("and obeyed", timed && took >= 240 && took < 500);
    struct pollfd f = {.fd = p[0], .events = POLLIN};
    from = appload_net_now();
    CHECK("poll waits its time", appapi_poll(&f, 1, 300) == 0 && appload_net_now() - from >= 290);
    fd_set rd;
    fd_set wr;
    FD_ZERO(&rd);
    FD_ZERO(&wr);
    FD_SET(p[0], &rd);
    FD_SET(p[0], &wr);
    struct timeval one = {.tv_sec = 1};
    CHECK("select tells reading from writing", appapi_select(p[0] + 1, &rd, &wr, NULL, &one) == 1 &&
        !FD_ISSET(p[0], &rd) && FD_ISSET(p[0], &wr));

    call_t r = {.fd = p[1]};
    call_t s = {.fd = p[0], .what = "send"};
    const pthread_t reader = task(read_slowly, &r);
    do_call(&s);
    pthread_join(reader, NULL);
    CHECK("a blocking send sends all of it", s.r == 0 && r.r == 1);

    call_t w = {.fd = p[1], .what = "recv"};
    const pthread_t waiting = task(do_call, &w);
    usleep(200 * 1000);
    appapi_close(p[1]);
    pthread_join(waiting, NULL);
    CHECK("closed by another task: the wait ends", w.r == -1 && w.e == EBADF && w.took < 500);
    CHECK("and the other end sees it", appapi_recv(p[0], buf, sizeof buf, 0) == 0);

    int port;
    const int gone = listener(&port);
    appapi_close(gone);
    const int c = appapi_socket(AF_INET, SOCK_STREAM, 0);
    const struct sockaddr_in nobody = at("127.0.0.1", port);
    CHECK("nobody there", appapi_connect(c, SA(nobody)) == -1 && errno == ECONNREFUSED);
    struct addrinfo *a = NULL;
    CHECK("a name with no address", appapi_getaddrinfo("nobody.test", "80", NULL, &a) == EAI_NONAME && !a);
    CHECK("a name with one", appapi_getaddrinfo("host.test", "80", NULL, &a) == 0 && a &&
        ((struct sockaddr_in *)(void *)a->ai_addr)->sin_port == htons(80));
    appapi_freeaddrinfo(a);
    appapi_close(c);
    appapi_close(p[0]);
    appapi_close(lfd);
}

/* --- the manifest --------------------------------------------------------------------- */

static bool reach(const char *manifest, const char *ip)
{
    atomic_store(&s_manifest, manifest);
    if (strchr(ip, ':')) {
        struct sockaddr_in6 a = {.sin6_family = AF_INET6};
        assert(inet_pton(AF_INET6, ip, &a.sin6_addr) == 1);
        return appload_net_may_reach(SA(a));
    }
    const struct sockaddr_in a = at(ip, 80);
    return appload_net_may_reach(SA(a));
}

/* A UDP port nobody has: another program, or the other sanitizer's run, may
 * hold any one that is written here. */
static uint16_t free_udp_port(void)
{
    struct sockaddr_in a = at("0.0.0.0", 0);
    socklen_t n = sizeof a;
    const int fd = socket(AF_INET, SOCK_DGRAM, 0);
    const bool ok = fd >= 0 && bind(fd, SA(a)) == 0 && getsockname(fd, (struct sockaddr *)&a, &n) == 0;
    if (fd >= 0) {
        close(fd);
    }
    return ok ? ntohs(a.sin_port) : 0;
}

static void manifest(void)
{
    /* RFC 1918, 3927, 4193, 4291, 5771, 919. */
    static const char *const LAN[] = {"10.0.0.1", "10.255.255.255", "172.16.0.1", "172.31.255.254", "192.168.1.1",
        "169.254.7.7", "224.0.0.251", "239.255.255.250", "255.255.255.255", "203.0.113.200", "fe80::1", "fd00::1",
        "ff02::fb", "::ffff:192.168.0.9"};
    static const char *const NET_[] = {"9.255.255.255", "11.0.0.1", "172.15.255.255", "172.32.0.1", "192.167.255.255",
        "192.169.0.1", "8.8.8.8", "203.0.114.1", "2606:4700::1111", "::ffff:8.8.8.8"};
    bool ok = true;
    for (size_t i = 0; i < sizeof LAN / sizeof LAN[0]; i++) {
        if (!reach("lan", LAN[i]) || reach("internet", LAN[i])) {
            printf("     %s is the local network's\n", LAN[i]);
            ok = false;
        }
    }
    CHECK("manifest: \"lan\" is the local network, and only that opens it", ok);
    ok = true;
    for (size_t i = 0; i < sizeof NET_ / sizeof NET_[0]; i++) {
        if (reach("lan", NET_[i]) || !reach("internet", NET_[i])) {
            printf("     %s is public\n", NET_[i]);
            ok = false;
        }
    }
    CHECK("manifest: \"internet\" is the rest", ok);
    CHECK("manifest: the device itself, with any", reach("server", "127.0.0.1") && !reach("gps", "127.0.0.1"));
    atomic_store(&s_manifest, "gps");
    CHECK("manifest: no network, no socket", appapi_socket(AF_INET, SOCK_STREAM, 0) == -1 && errno == EACCES);
    atomic_store(&s_manifest, "internet");
    const int tcp = appapi_socket(AF_INET, SOCK_STREAM, 0);
    const int udp = appapi_socket(AF_INET, SOCK_DGRAM, 0);
    const struct sockaddr_in any = at("0.0.0.0", 0);
    const struct sockaddr_in own = at("0.0.0.0", free_udp_port());
    const struct sockaddr_in home = at("192.168.1.1", 9);
    CHECK("manifest: listen() asks for \"server\"", appapi_bind(tcp, SA(any)) == 0 && appapi_listen(tcp, 1) == -1 &&
        errno == EACCES);
    CHECK("manifest: a UDP port of its own, for \"lan\"", appapi_bind(udp, SA(own)) == -1 && errno == EACCES);
    CHECK("manifest: sendto() to the local network, too", appapi_sendto(udp, "x", 1, 0, SA(home)) == -1 &&
        errno == EACCES);
    os_net_status_t st = {.size = sizeof st};
    CHECK("manifest: status without the addresses", os_net_status(&st) && st.kind == OS_NET_WIFI && st.rssi == -51 &&
        !st.ip[0] && !st.ssid[0]);
    atomic_store(&s_manifest, "lan");
    CHECK("manifest: and with them", os_net_status(&st) && !strcmp(st.ip, "203.0.113.7") && !strcmp(st.ssid, "home"));
    CHECK("manifest: \"lan\" binds", own.sin_port && appapi_bind(udp, SA(own)) == 0);
    atomic_store(&s_manifest, "internet lan server");
    appapi_close(tcp);
    appapi_close(udp);
}

/* --- ping ------------------------------------------------------------------------------ */

static os_net_ping_t ping(const char *host, uint16_t count)
{
    os_net_ping_t p = {.size = sizeof p};
    if (os_net_ping_start(host, count, 200)) {
        while (os_net_ping_get(&p) && p.state == OS_NET_PING_BUSY) {
            usleep(20000);
        }
    }
    return p;
}

static void pings(void)
{
    os_net_ping_t p = ping("127.0.0.1", 3);
    if (p.state == OS_NET_PING_E_FAILED) {
        printf("skip ping: this machine gives no ICMP socket (net.ipv4.ping_group_range)\n");
    } else {
        CHECK("ping: three out, three back", p.state == OS_NET_PING_DONE && p.sent == 3 && p.received == 3 &&
            !strcmp(p.ip, "127.0.0.1") && p.min_us >= 0 && p.min_us <= p.avg_us && p.avg_us <= p.max_us);
    }
    CHECK("ping: a name with no address", ping("nobody.test", 1).state == OS_NET_PING_E_NAME);
    CHECK("ping: out of range", !os_net_ping_start("127.0.0.1", 0, 1000) && !os_net_ping_start("127.0.0.1", 1, 10));
    os_net_ping_start("127.0.0.1", 100, 200);
    os_net_ping_stop();
    CHECK("ping: stopped, nothing to read", !os_net_ping_get(&p) && p.state == OS_NET_PING_IDLE);
    atomic_store(&s_manifest, "server");
    CHECK("ping: refused by the manifest", !os_net_ping_start("127.0.0.1", 1, 1000));
    atomic_store(&s_manifest, "internet lan server");
    usleep(300 * 1000);
}

/* --- TLS -------------------------------------------------------------------------------- */

static char *slurp(const char *dir, const char *name)
{
    char path[512];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    FILE *f = fopen(path, "rb");
    assert(f);
    char *s = calloc(1, 16384);
    assert(fread(s, 1, 16383, f) > 0);
    fclose(f);
    return s;
}

static os_tls_err_t try_tls(uint16_t port, os_tls_cfg_t cfg)
{
    os_tls_t *t = NULL;
    cfg.size = sizeof cfg;
    const os_tls_err_t e = os_tls_open("127.0.0.1", port, &cfg, &t);
    os_tls_close(t);
    return e;
}

typedef struct {
    os_tls_t *t;
    char got[64];
    int n;
} read_t;

static void tls_read(void *p)
{
    read_t *r = p;
    while (r->n < 6) {
        const int k = os_tls_read(r->t, r->got + r->n, sizeof r->got - 1 - (size_t)r->n);
        if (k <= 0) {
            break;
        }
        r->n += k;
    }
}

static void tls(void *arg)
{
    const char *dir = getenv("TLS_DIR");
    const uint16_t port = (uint16_t)atoi(getenv("TLS_PORT"));
    (void)arg;
    char *ca = slurp(dir, "ca.pem");
    char *hex = slurp(dir, "fingerprint");
    uint8_t pin[32];
    for (int i = 0; i < 32; i++) {
        unsigned b;
        assert(sscanf(hex + 3 * i, "%2x", &b) == 1);
        pin[i] = (uint8_t)b;
    }
    CHECK("tls: an unknown authority is refused", try_tls(port, (os_tls_cfg_t){.server_name = "aether.test"}) ==
        OS_TLS_E_CERT);
    CHECK("tls: its own authority", try_tls(port, (os_tls_cfg_t){.server_name = "aether.test", .ca_pem = ca}) ==
        OS_TLS_OK);
    CHECK("tls: with another name, refused", try_tls(port, (os_tls_cfg_t){.server_name = "other.test", .ca_pem = ca}) ==
        OS_TLS_E_CERT);
    CHECK("tls: the pinned certificate", try_tls(port, (os_tls_cfg_t){.pin = pin}) == OS_TLS_OK);
    uint8_t seen[32] = {0};
    CHECK("tls: the fingerprint is openssl's", os_tls_fingerprint("127.0.0.1", port, 0, seen) == OS_TLS_OK &&
        !memcmp(seen, pin, 32));
    uint8_t wrong[32];
    memcpy(wrong, pin, 32);
    wrong[31] ^= 1;
    CHECK("tls: any other is refused", try_tls(port, (os_tls_cfg_t){.pin = wrong}) == OS_TLS_E_CERT);

    static const char *const ALPN[] = {"nothing", "mqtt", NULL};
    os_tls_cfg_t cfg = {.size = sizeof cfg, .server_name = "aether.test", .ca_pem = ca, .alpn = ALPN};
    read_t r = {0};
    assert(os_tls_open("127.0.0.1", port, &cfg, &r.t) == OS_TLS_OK);
    CHECK("tls: the protocol the server picked", os_tls_alpn(r.t) && !strcmp(os_tls_alpn(r.t), "mqtt"));
    const pthread_t t = task(tls_read, &r);
    usleep(300 * 1000);
    CHECK("tls: one task writes while another waits to read", os_tls_write(r.t, "hello\n", 6) == 6);
    pthread_join(t, NULL);
    CHECK("tls: openssl -rev answers it reversed", !strncmp(r.got, "olleh\n", 6));
    const struct timeval quarter = {.tv_usec = 250000};
    appapi_setsockopt(os_tls_fd(r.t), SOL_SOCKET, SO_RCVTIMEO, &quarter, sizeof quarter);
    CHECK("tls: SO_RCVTIMEO is obeyed", os_tls_read(r.t, r.got, 8) == -1 && errno == EWOULDBLOCK);
    const int fd = os_tls_fd(r.t);
    os_tls_close(r.t);
    CHECK("tls: closing it closes the socket", appapi_recv(fd, r.got, 1, 0) == -1 && errno == EBADF);

    const int raw = appapi_socket(AF_INET, SOCK_STREAM, 0);
    const struct sockaddr_in a = at("127.0.0.1", port);
    assert(appapi_connect(raw, SA(a)) == 0);
    os_tls_t *up = NULL;
    CHECK("tls: over a socket already open", os_tls_start(raw, "aether.test", &cfg, &up) == OS_TLS_OK);
    os_tls_close(up);
    int silent_port;
    const int silent = listener(&silent_port);
    const uint32_t from = appload_net_now();
    CHECK("tls: a server that says nothing, until the time is up",
        try_tls((uint16_t)silent_port, (os_tls_cfg_t){.timeout_ms = 600}) == OS_TLS_E_HANDSHAKE &&
            appload_net_now() - from < 1200);
    appapi_close(silent);
    free(ca);
    free(hex);
}

int main(void)
{
    appload_net_begin();
    appload_tls_begin();
    on_ui();
    pthread_join(task(in_a_task, NULL), NULL);
    manifest();
    pings();
    if (getenv("TLS_PORT")) {
        pthread_join(task(tls, NULL), NULL);
    }
    CHECK("nothing was left open", appload_net_quiesce() && appload_tls_end(true) == 0 && appload_net_end() == 0);
    closing();
    CHECK("no block was left", atomic_load(&s_blocks) == 0);
    printf("%s\n", s_failed ? "FAILED" : "appload_net: ok");
    return s_failed != 0;
}
