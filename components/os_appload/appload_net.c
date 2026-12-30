/*
 * Sockets for the running app: the BSD calls, resolved to these wrappers by
 * sdk/api_symbols.csv.
 *
 * WHY THEY ARE WRAPPED. An app's tasks are deleted when it closes, and lwIP
 * does not survive that: a call leaves a message and a semaphore on the
 * caller's stack for the TCP/IP task to answer, so a task deleted while it
 * waits in recv() has freed memory written into later. Here no app task ever
 * waits inside lwIP. Every socket is non-blocking underneath, and a call the
 * app expects to block waits in slices of SLICE_MS between which it looks
 * whether the app is closing. appload_net_quiesce() therefore gets every task
 * out in about one slice, and only then does the tracker delete them.
 *
 * getaddrinfo() cannot be sliced: lwIP asks each DNS server in turn for many
 * seconds. It runs in a task of the firmware's, which owns the question and
 * outlives the app that asked it.
 *
 * On the LVGL task nothing waits at all: a call that would block fails with
 * EWOULDBLOCK (EINPROGRESS for connect), as on a non-blocking socket.
 *
 * The manifest decides who the app may talk to: "internet" for public
 * addresses, "lan" for the network's own, "server" to accept connections. It is
 * declaration, not isolation (docs/sdk/internet.md): it keeps what the Store says
 * true to what the app does.
 */
#include "appload_net.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/poll.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <sys/time.h>
#include <unistd.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#ifndef ESP_PLATFORM
#include <pthread.h>
#endif

#include "appload_private.h"
#include "svc_net.h"

static const char *TAG = "appload";

#define SOCKS       16  /* an app's; CONFIG_LWIP_MAX_SOCKETS keeps more for the system */
#define INSIDE      24  /* tasks in a call at once: more than an app may have */
#define SLICE_MS    100 /* how long a closing app may wait for its tasks */
#define QUIESCE_MS  3000
#define CLOSE_MS    1000 /* lwIP's close() waits this long for memory to say goodbye */
#define DNS_TASKS   4
#define DNS_STACK   4096
#define DNS_PRIO    3
#define NAME_MAX_   256

typedef struct {
    int fd;          /* -1: free */
    atomic_bool dead; /* closed by the app; the last user closes it for real */
    atomic_bool nonblock; /* what the app asked for with O_NONBLOCK */
    bool listens;    /* listen() worked */
    bool accepted;   /* another device came in by accept() */
    uint8_t users;   /* calls that hold it */
    uint32_t rcv_ms; /* SO_RCVTIMEO; 0 waits for ever */
    uint32_t snd_ms;
} sock_t;

static SemaphoreHandle_t s_lock; /* the table below */
static sock_t s_socks[SOCKS] = {[0 ... SOCKS - 1] = {.fd = -1}};
static atomic_bool s_closing = true; /* no app yet */
static _Atomic(void *) s_inside[INSIDE];
static void *s_ui; /* the LVGL task */
static atomic_int s_dns_tasks;
static atomic_bool s_stopped; /* the person said no more connections */

static void *me(void)
{
#ifdef ESP_PLATFORM
    return xTaskGetCurrentTaskHandle();
#else
    return (void *)pthread_self();
#endif
}

static void lock(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
}

static void unlock(void)
{
    xSemaphoreGive(s_lock);
}

uint32_t appload_net_now(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

/* --- in and out ------------------------------------------------------------- */

bool appload_net_closing(void)
{
    return atomic_load(&s_closing);
}

bool appload_net_on_ui(void)
{
    return me() == s_ui;
}

/* The task is written down before s_closing is read, and quiesce() sets
 * s_closing before it reads the list, so one of the two always sees the
 * other. */
bool appload_net_enter(void)
{
    for (int i = 0; i < INSIDE; i++) {
        void *none = NULL;
        if (atomic_compare_exchange_strong(&s_inside[i], &none, me())) {
            if (!atomic_load(&s_closing)) {
                return true;
            }
            atomic_store(&s_inside[i], NULL);
            errno = ECONNABORTED;
            return false;
        }
    }
    errno = EAGAIN;
    return false;
}

void appload_net_leave(void)
{
    const int e = errno;
    void *mine = me();
    for (int i = 0; i < INSIDE; i++) {
        if (atomic_load(&s_inside[i]) == mine) {
            errno = e;
            /* Last: the task may be deleted from here on. */
            atomic_store(&s_inside[i], NULL);
            return;
        }
    }
}

bool appload_net_inside(const void *task)
{
    for (int i = 0; task && i < INSIDE; i++) {
        if (atomic_load(&s_inside[i]) == task) {
            return true;
        }
    }
    return false;
}

void appload_net_begin(void)
{
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
        for (int i = 0; i < SOCKS; i++) {
            s_socks[i].fd = -1;
        }
        for (int i = 0; i < INSIDE; i++) {
            atomic_store(&s_inside[i], NULL);
        }
    }
    s_ui = me();
    atomic_store(&s_stopped, false);
    atomic_store(&s_closing, s_lock == NULL);
}

bool appload_net_quiesce(void)
{
    atomic_store(&s_closing, true);
    const uint32_t since = appload_net_now();
    for (;;) {
        bool any = false;
        for (int i = 0; i < INSIDE; i++) {
            any |= atomic_load(&s_inside[i]) != NULL;
        }
        if (!any) {
            return true;
        }
        if (appload_net_now() - since > QUIESCE_MS) {
            ESP_LOGE(TAG, "a task has not left the network in %d ms", QUIESCE_MS);
            s_lock = NULL; /* it may hold it: the next app gets another */
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(10) ? pdMS_TO_TICKS(10) : 1);
    }
}

/* --- the table --------------------------------------------------------------- */

/* With the lock held. */
static sock_t *find(int fd)
{
    for (int i = 0; fd >= 0 && i < SOCKS; i++) {
        if (s_socks[i].fd == fd && !s_socks[i].dead) {
            return &s_socks[i];
        }
    }
    return NULL;
}

static sock_t *hold(int fd)
{
    lock();
    sock_t *s = find(fd);
    if (s) {
        s->users++;
    }
    unlock();
    if (!s) {
        errno = EBADF;
    }
    return s;
}

static void close_for_real(int fd)
{
#ifdef ESP_PLATFORM
    /* close() waits, while there is no memory for the goodbye, for the send
     * timeout: 20 s unless one is set, and the LVGL task may be the caller. */
    const struct timeval t = {.tv_sec = CLOSE_MS / 1000, .tv_usec = (CLOSE_MS % 1000) * 1000};
    NET(setsockopt)(fd, SOL_SOCKET, SO_SNDTIMEO, &t, sizeof t);
#endif
    NET(close)(fd);
}

static void drop(sock_t *s)
{
    const int e = errno;
    int fd = -1;
    lock();
    if (--s->users == 0 && s->dead) {
        fd = s->fd;
        s->fd = -1;
    }
    unlock();
    if (fd >= 0) {
        close_for_real(fd);
    }
    errno = e;
}

/* Takes over a new socket: non-blocking, and in the table. The fd, or -1. */
static int adopt(int fd)
{
    if (fd < 0) {
        return -1;
    }
#ifdef SO_NOSIGPIPE
    const int on = 1;
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on);
#endif
    if (NET(fcntl)(fd, F_SETFL, O_NONBLOCK) < 0) {
        const int e = errno;
        NET(close)(fd);
        errno = e;
        return -1;
    }
    lock();
    sock_t *s = NULL;
    for (int i = 0; !s && i < SOCKS; i++) {
        s = s_socks[i].fd < 0 ? &s_socks[i] : NULL;
    }
    if (s) {
        s->users = 0;
        s->listens = s->accepted = false;
        s->rcv_ms = s->snd_ms = 0;
        atomic_store(&s->dead, false);
        atomic_store(&s->nonblock, false);
        s->fd = fd;
    }
    unlock();
    if (!s) {
        ESP_LOGW(TAG, "more than %d app sockets: refused", SOCKS);
        NET(close)(fd);
        errno = EMFILE;
        return -1;
    }
    return fd;
}

bool appload_net_hold(int fd)
{
    return hold(fd) != NULL;
}

/* The slot of a socket the caller holds: still this fd's, dead or not. */
static sock_t *held(int fd)
{
    sock_t *s = NULL;
    lock();
    for (int i = 0; !s && fd >= 0 && i < SOCKS; i++) {
        s = s_socks[i].fd == fd ? &s_socks[i] : NULL;
    }
    unlock();
    return s;
}

void appload_net_drop(int fd)
{
    sock_t *s = held(fd);
    if (s) {
        drop(s);
    }
}

static int close_socket(int fd)
{
    sock_t *s = hold(fd);
    if (!s) {
        return -1;
    }
    lock();
    s->dead = true;
    unlock();
    drop(s); /* now, or when the last call that waits on it sees `dead` */
    return 0;
}

void appload_net_close(int fd)
{
    const int e = errno;
    close_socket(fd);
    errno = e;
}

unsigned appload_net_end(void)
{
    unsigned left = 0;
    for (int i = 0; i < SOCKS; i++) {
        sock_t *s = &s_socks[i];
        if (s->fd < 0) {
            continue;
        }
        left++;
        if (s->users) { /* held by a task that never left: it stays open */
            s->fd = -1;
            continue;
        }
        close_for_real(s->fd);
        s->fd = -1;
    }
    return left;
}

/* --- waiting ----------------------------------------------------------------- */

static int wait_on(const sock_t *s, short events, uint32_t deadline)
{
    if (appload_net_on_ui()) {
        errno = EWOULDBLOCK;
        return -1;
    }
    for (;;) {
        if (appload_net_closing()) {
            errno = ECONNABORTED;
            return -1;
        }
        if (s->dead) {
            errno = EBADF;
            return -1;
        }
        int slice = SLICE_MS;
        if (deadline) {
            const int32_t left = (int32_t)(deadline - appload_net_now());
            if (left <= 0) {
                errno = EWOULDBLOCK;
                return -1;
            }
            slice = left < slice ? (int)left : slice;
        }
        struct pollfd p = {.fd = s->fd, .events = events};
        const int n = NET(poll)(&p, 1, slice);
        if (n > 0) {
            return 0; /* or an error, which the call that follows reports */
        }
        if (n < 0 && errno != EINTR) {
            return -1;
        }
    }
}

int appload_net_wait(int fd, short events, uint32_t deadline)
{
    const sock_t *s = held(fd);
    if (!s) {
        errno = EBADF;
        return -1;
    }
    return wait_on(s, events, deadline);
}

/* 0 is "for ever", so a deadline never is. */
static uint32_t deadline_in(uint32_t ms)
{
    const uint32_t d = ms ? appload_net_now() + ms : 0;
    return ms && !d ? 1 : d;
}

bool appload_net_waits(int fd)
{
    const sock_t *s = held(fd);
    return s && !s->nonblock && !appload_net_on_ui();
}

uint32_t appload_net_limit(int fd, bool reading)
{
    const sock_t *s = held(fd);
    return s ? deadline_in(reading ? s->rcv_ms : s->snd_ms) : 1;
}

static bool would_block(void)
{
    return errno == EAGAIN || errno == EWOULDBLOCK;
}

/* After a call answered "not now": whether to try it again. */
static bool try_again(const sock_t *s, int flags, short events, uint32_t deadline)
{
    if (errno == EINTR) {
        return true;
    }
    if (!would_block() || s->nonblock || (flags & MSG_DONTWAIT)) {
        return false;
    }
    return wait_on(s, events, deadline) == 0;
}

/* --- permissions -------------------------------------------------------------- */

static bool allowed(const char *cap)
{
    if (appload_running_uses(cap)) {
        return true;
    }
    ESP_LOGW(TAG, "network call refused: the manifest does not name \"%s\"", cap);
    errno = EACCES;
    return false;
}

static bool any_network(void)
{
    if (appload_running_uses("internet") || appload_running_uses("lan") || appload_running_uses("server")) {
        return true;
    }
    ESP_LOGW(TAG, "network call refused: the manifest names none of \"internet\", \"lan\" and \"server\"");
    errno = EACCES;
    return false;
}

typedef enum { REACH_SELF, REACH_LAN, REACH_INTERNET } reach_t;

static reach_t reach_v4(uint32_t a) /* host order */
{
    if (a == 0 || (a >> 24) == 127) {
        return REACH_SELF;
    }
    if ((a >> 24) == 10 || (a >> 20) == 0xac1 || (a >> 16) == 0xc0a8 || (a >> 16) == 0xa9fe || (a >> 28) == 0xe ||
        a == 0xffffffffu) {
        return REACH_LAN; /* private, link-local, multicast, broadcast */
    }
    /* A network may use public addresses for its own machines. */
    net_status_t net = {0};
    svc_net_get(&net);
    struct in_addr ip;
    struct in_addr mask;
    if (net.connected && inet_pton(AF_INET, net.ip, &ip) == 1 && inet_pton(AF_INET, net.netmask, &mask) == 1 &&
        mask.s_addr && ((ntohl(ip.s_addr) ^ a) & ntohl(mask.s_addr)) == 0) {
        return REACH_LAN;
    }
    return REACH_INTERNET;
}

static reach_t reach_v6(const uint8_t a[16])
{
    static const uint8_t mapped[12] = {[10] = 0xff, [11] = 0xff};
    static const uint8_t zero[15];
    if (memcmp(a, mapped, sizeof mapped) == 0) {
        return reach_v4((uint32_t)a[12] << 24 | (uint32_t)a[13] << 16 | (uint32_t)a[14] << 8 | a[15]);
    }
    if (memcmp(a, zero, sizeof zero) == 0 && a[15] <= 1) {
        return REACH_SELF;
    }
    if ((a[0] & 0xfe) == 0xfc || a[0] == 0xff || (a[0] == 0xfe && (a[1] & 0xc0) == 0x80)) {
        return REACH_LAN; /* unique local, multicast, link-local */
    }
    return REACH_INTERNET;
}

bool appload_net_is_lan(const struct sockaddr_in *to)
{
    return reach_v4(ntohl(to->sin_addr.s_addr)) != REACH_INTERNET;
}

bool appload_net_may_reach(const struct sockaddr *to, socklen_t len)
{
    reach_t r = REACH_INTERNET;
    if (to && to->sa_family == AF_INET && len >= (socklen_t)sizeof(struct sockaddr_in)) {
        struct sockaddr_in in;
        memcpy(&in, to, sizeof in);
        r = reach_v4(ntohl(in.sin_addr.s_addr));
    } else if (to && to->sa_family == AF_INET6 && len >= (socklen_t)sizeof(struct sockaddr_in6)) {
        struct sockaddr_in6 in6;
        memcpy(&in6, to, sizeof in6);
        r = reach_v6((const uint8_t *)&in6.sin6_addr);
    } else if (to && to->sa_family == AF_UNSPEC) {
        r = REACH_SELF; /* connect() that undoes a UDP connect() */
    }
    if (r == REACH_SELF) {
        return any_network();
    }
    return allowed(r == REACH_LAN ? "lan" : "internet");
}

/* --- opening and closing ------------------------------------------------------ */

int appapi_socket(int domain, int type, int protocol)
{
    if (!appload_net_enter()) {
        return -1;
    }
    int fd = -1;
    if (any_network()) {
        fd = adopt(NET(socket)(domain, type, protocol));
    }
    appload_net_leave();
    return fd;
}

int appapi_close(int fd)
{
    if (!appload_net_enter()) {
        return -1;
    }
    const int r = close_socket(fd);
    appload_net_leave();
    return r;
}

int appapi_shutdown(int fd, int how)
{
    if (!appload_net_enter()) {
        return -1;
    }
    sock_t *s = hold(fd);
    int r = -1;
    if (s) {
        r = NET(shutdown)(fd, how);
        drop(s);
    }
    appload_net_leave();
    return r;
}

/* connect(), waiting until `deadline` when `block`. */
static int connect_until(const sock_t *s, const struct sockaddr *to, socklen_t len, bool block, uint32_t deadline)
{
    if (NET(connect)(s->fd, to, len) == 0) {
        return 0;
    }
    if (errno != EINPROGRESS || !block) {
        return -1;
    }
    if (wait_on(s, POLLOUT, deadline) != 0) {
        if (would_block()) {
            errno = ETIMEDOUT;
        }
        return -1;
    }
    int err = 0;
    socklen_t n = sizeof err;
    if (NET(getsockopt)(s->fd, SOL_SOCKET, SO_ERROR, &err, &n) != 0) {
        return -1;
    }
    errno = err;
    return err ? -1 : 0;
}

int appapi_connect(int fd, const struct sockaddr *to, socklen_t len)
{
    if (!appload_net_enter()) {
        return -1;
    }
    sock_t *s = hold(fd);
    int r = -1;
    if (s) {
        if (appload_net_may_reach(to, len)) {
            r = connect_until(s, to, len, !s->nonblock && !appload_net_on_ui(), deadline_in(s->snd_ms));
        }
        drop(s);
    }
    appload_net_leave();
    return r;
}

/* A UDP socket on a port of its own hears whoever writes to it, which is what
 * a discovery protocol on the local network does; TCP asks in listen(). */
static bool may_bind(const struct sockaddr *at, socklen_t len)
{
    uint16_t port = 0;
    if (at && at->sa_family == AF_INET && len >= (socklen_t)sizeof(struct sockaddr_in)) {
        struct sockaddr_in in;
        memcpy(&in, at, sizeof in);
        port = in.sin_port;
    } else if (at && at->sa_family == AF_INET6 && len >= (socklen_t)sizeof(struct sockaddr_in6)) {
        struct sockaddr_in6 in6;
        memcpy(&in6, at, sizeof in6);
        port = in6.sin6_port;
    }
    return !port || appload_running_uses("server") || allowed("lan");
}

int appapi_bind(int fd, const struct sockaddr *at, socklen_t len)
{
    if (!appload_net_enter()) {
        return -1;
    }
    sock_t *s = hold(fd);
    int r = -1;
    if (s) {
        if (may_bind(at, len)) {
            r = NET(bind)(fd, at, len);
        }
        drop(s);
    }
    appload_net_leave();
    return r;
}

int appapi_listen(int fd, int backlog)
{
    if (!appload_net_enter()) {
        return -1;
    }
    sock_t *s = hold(fd);
    int r = -1;
    if (s) {
        if (atomic_load(&s_stopped)) {
            errno = EACCES;
        } else if (allowed("server")) {
            r = NET(listen)(fd, backlog);
            s->listens |= r == 0;
        }
        drop(s);
    }
    appload_net_leave();
    return r;
}

int appapi_accept(int fd, struct sockaddr *from, socklen_t *len)
{
    if (!appload_net_enter()) {
        return -1;
    }
    sock_t *s = hold(fd);
    int r = -1;
    if (s) {
        const uint32_t until = deadline_in(s->rcv_ms);
        do {
            r = NET(accept)(fd, from, len);
        } while (r < 0 && try_again(s, 0, POLLIN, until));
        r = adopt(r);
        sock_t *in = held(r);
        if (in) {
            in->accepted = true;
        }
        drop(s);
    }
    appload_net_leave();
    return r;
}

/* --- being a server --------------------------------------------------------------- */

bool appload_net_serving(unsigned *guests)
{
    bool serving = false;
    *guests = 0;
    if (!s_lock) {
        return false;
    }
    lock();
    for (int i = 0; i < SOCKS; i++) {
        const sock_t *s = &s_socks[i];
        if (s->fd >= 0 && !s->dead) {
            serving |= s->listens;
            *guests += s->accepted;
        }
    }
    unlock();
    return serving;
}

void appload_net_stop_serving(void)
{
    if (!appload_net_enter()) {
        return;
    }
    atomic_store(&s_stopped, true);
    for (int i = 0; i < SOCKS; i++) {
        lock();
        const sock_t *s = &s_socks[i];
        const int fd = s->dead ? -1 : s->fd;
        const bool listens = s->listens;
        const bool accepted = s->accepted;
        unlock();
        if (fd >= 0 && listens) {
            close_socket(fd);
        } else if (fd >= 0 && accepted) {
            NET(shutdown)(fd, SHUT_RDWR); /* the app reads the end, and closes it */
        }
    }
    appload_net_leave();
}

/* --- sending and receiving ---------------------------------------------------- */

ssize_t appapi_recvfrom(int fd, void *buf, size_t n, int flags, struct sockaddr *from, socklen_t *len)
{
    if (!appload_net_enter()) {
        return -1;
    }
    sock_t *s = hold(fd);
    ssize_t r = -1;
    if (s) {
        const uint32_t until = deadline_in(s->rcv_ms);
        do {
            r = NET(recvfrom)(fd, buf, n, flags, from, len);
        } while (r < 0 && try_again(s, flags, POLLIN, until));
        drop(s);
    }
    appload_net_leave();
    return r;
}

ssize_t appapi_recv(int fd, void *buf, size_t n, int flags)
{
    return appapi_recvfrom(fd, buf, n, flags, NULL, NULL);
}

ssize_t appapi_read(int fd, void *buf, size_t n)
{
    return appapi_recvfrom(fd, buf, n, 0, NULL, NULL);
}

ssize_t appapi_recvmsg(int fd, struct msghdr *msg, int flags)
{
    if (!appload_net_enter()) {
        return -1;
    }
    sock_t *s = hold(fd);
    ssize_t r = -1;
    if (s) {
        const uint32_t until = deadline_in(s->rcv_ms);
        do {
            r = NET(recvmsg)(fd, msg, flags);
        } while (r < 0 && try_again(s, flags, POLLIN, until));
        drop(s);
    }
    appload_net_leave();
    return r;
}

/* A blocking send() sends everything; underneath, each try takes what fits. */
ssize_t appapi_sendto(int fd, const void *buf, size_t n, int flags, const struct sockaddr *to, socklen_t len)
{
    if (!appload_net_enter()) {
        return -1;
    }
    sock_t *s = hold(fd);
    ssize_t sent = -1;
    if (s && (!to || appload_net_may_reach(to, len))) {
        const uint32_t until = deadline_in(s->snd_ms);
        size_t done = 0;
        for (;;) {
            const ssize_t r = NET(sendto)(fd, (const uint8_t *)buf + done, n - done, flags | NET_QUIET, to, len);
            if (r >= 0) {
                done += (size_t)r;
                sent = (ssize_t)done;
                if (done >= n || r == 0 || s->nonblock || (flags & MSG_DONTWAIT)) {
                    break;
                }
            } else if (!try_again(s, flags, POLLOUT, until)) {
                break;
            }
        }
    }
    if (s) {
        drop(s);
    }
    appload_net_leave();
    return sent;
}

ssize_t appapi_send(int fd, const void *buf, size_t n, int flags)
{
    return appapi_sendto(fd, buf, n, flags, NULL, 0);
}

ssize_t appapi_write(int fd, const void *buf, size_t n)
{
    return appapi_sendto(fd, buf, n, 0, NULL, 0);
}

ssize_t appapi_sendmsg(int fd, const struct msghdr *msg, int flags)
{
    if (!appload_net_enter()) {
        return -1;
    }
    sock_t *s = hold(fd);
    ssize_t r = -1;
    if (s && msg && (!msg->msg_name || appload_net_may_reach(msg->msg_name, msg->msg_namelen))) {
        const uint32_t until = deadline_in(s->snd_ms);
        do {
            r = NET(sendmsg)(fd, msg, flags | NET_QUIET);
        } while (r < 0 && try_again(s, flags, POLLOUT, until));
    }
    if (s) {
        drop(s);
    }
    appload_net_leave();
    return r;
}

/* --- options ------------------------------------------------------------------- */

/* The slot of a timeout option, or NULL for any other. */
static uint32_t *timeout_of(sock_t *s, int level, int name)
{
    if (level != SOL_SOCKET || (name != SO_RCVTIMEO && name != SO_SNDTIMEO)) {
        return NULL;
    }
    return name == SO_RCVTIMEO ? &s->rcv_ms : &s->snd_ms;
}

int appapi_setsockopt(int fd, int level, int name, const void *value, socklen_t len)
{
    if (!appload_net_enter()) {
        return -1;
    }
    sock_t *s = hold(fd);
    int r = -1;
    if (s) {
        uint32_t *ms = timeout_of(s, level, name);
        if (!ms) {
            r = NET(setsockopt)(fd, level, name, value, len);
        } else if (!value || len < (socklen_t)sizeof(struct timeval)) {
            errno = EINVAL;
        } else {
            struct timeval t;
            memcpy(&t, value, sizeof t);
            *ms = (uint32_t)t.tv_sec * 1000u + ((uint32_t)t.tv_usec + 999u) / 1000u;
            r = 0;
        }
        drop(s);
    }
    appload_net_leave();
    return r;
}

int appapi_getsockopt(int fd, int level, int name, void *value, socklen_t *len)
{
    if (!appload_net_enter()) {
        return -1;
    }
    sock_t *s = hold(fd);
    int r = -1;
    if (s) {
        const uint32_t *ms = timeout_of(s, level, name);
        if (!ms) {
            r = NET(getsockopt)(fd, level, name, value, len);
        } else if (!value || !len || *len < (socklen_t)sizeof(struct timeval)) {
            errno = EINVAL;
        } else {
            const struct timeval t = {.tv_sec = *ms / 1000u, .tv_usec = (int)(*ms % 1000u) * 1000};
            memcpy(value, &t, sizeof t);
            *len = sizeof t;
            r = 0;
        }
        drop(s);
    }
    appload_net_leave();
    return r;
}

int appapi_getsockname(int fd, struct sockaddr *at, socklen_t *len)
{
    if (!appload_net_enter()) {
        return -1;
    }
    sock_t *s = hold(fd);
    int r = -1;
    if (s) {
        r = NET(getsockname)(fd, at, len);
        drop(s);
    }
    appload_net_leave();
    return r;
}

int appapi_getpeername(int fd, struct sockaddr *at, socklen_t *len)
{
    if (!appload_net_enter()) {
        return -1;
    }
    sock_t *s = hold(fd);
    int r = -1;
    if (s) {
        r = NET(getpeername)(fd, at, len);
        drop(s);
    }
    appload_net_leave();
    return r;
}

int appapi_fcntl(int fd, int cmd, ...)
{
    va_list ap;
    va_start(ap, cmd);
    const int arg = cmd == F_SETFL ? va_arg(ap, int) : 0;
    va_end(ap);
    if (!appload_net_enter()) {
        return -1;
    }
    sock_t *s = hold(fd);
    int r = -1;
    if (s) {
        if (cmd == F_GETFL) {
            r = O_RDWR | (s->nonblock ? O_NONBLOCK : 0);
        } else if (cmd == F_SETFL) {
            s->nonblock = (arg & O_NONBLOCK) != 0;
            r = 0;
        } else if (cmd == F_GETFD || cmd == F_SETFD) {
            r = 0; /* there is no exec() */
        } else {
            errno = EINVAL;
        }
        drop(s);
    }
    appload_net_leave();
    return r;
}

/* newlib's prototype has an int where the host's has an unsigned long. */
#ifdef ESP_PLATFORM
typedef int ioctl_cmd_t;
#else
typedef unsigned long ioctl_cmd_t;
#endif

int appapi_ioctl(int fd, ioctl_cmd_t cmd, ...)
{
    va_list ap;
    va_start(ap, cmd);
    int *arg = va_arg(ap, int *);
    va_end(ap);
    if (!appload_net_enter()) {
        return -1;
    }
    sock_t *s = hold(fd);
    int r = -1;
    if (s) {
        if (arg && cmd == (ioctl_cmd_t)FIONBIO) {
            s->nonblock = *arg != 0;
            r = 0;
        } else if (arg && cmd == (ioctl_cmd_t)FIONREAD) {
            r = NET(ioctl)(fd, FIONREAD, arg);
        } else {
            errno = EINVAL;
        }
        drop(s);
    }
    appload_net_leave();
    return r;
}

/* --- several at once ----------------------------------------------------------- */

/* The sockets a poll() waits on, held so that none is closed and its number
 * given to another while it does. */
typedef struct {
    sock_t *held[SOCKS];
    int n;
} group_t;

static bool group_add(group_t *g, int fd)
{
    for (int i = 0; i < g->n; i++) {
        if (g->held[i]->fd == fd) {
            return true;
        }
    }
    sock_t *s = hold(fd);
    if (s && g->n == SOCKS) {
        drop(s);
        s = NULL;
    }
    if (s) {
        g->held[g->n++] = s;
    }
    return s != NULL;
}

static bool group_died(const group_t *g)
{
    for (int i = 0; i < g->n; i++) {
        if (g->held[i]->dead) {
            return true;
        }
    }
    return false;
}

static void group_drop(group_t *g)
{
    while (g->n) {
        drop(g->held[--g->n]);
    }
}

/* How long the next slice is; -1 when the wait is over. */
static int next_slice(uint32_t since, int timeout_ms)
{
    if (timeout_ms < 0) {
        return SLICE_MS;
    }
    const uint32_t gone = appload_net_now() - since;
    if (gone >= (uint32_t)timeout_ms) {
        return -1;
    }
    const uint32_t left = (uint32_t)timeout_ms - gone;
    return left < SLICE_MS ? (int)left : SLICE_MS;
}

/* poll() on held sockets, or on none: then it is only the wait. */
static int poll_held(struct pollfd *fds, nfds_t n, int timeout_ms, const group_t *g)
{
    if (appload_net_on_ui()) {
        timeout_ms = 0;
    }
    const uint32_t since = appload_net_now();
    int slice = 0; /* a first look that does not wait */
    for (;;) {
        int r = 0;
        if (n) {
            r = NET(poll)(fds, n, slice);
        } else if (slice > 0) {
            vTaskDelay(pdMS_TO_TICKS(slice) ? pdMS_TO_TICKS(slice) : 1);
        }
        if (r > 0 || (r < 0 && errno != EINTR)) {
            return r;
        }
        if (appload_net_closing()) {
            errno = ECONNABORTED;
            return -1;
        }
        if (group_died(g)) {
            errno = EBADF;
            return -1;
        }
        slice = next_slice(since, timeout_ms);
        if (slice < 0) {
            return 0;
        }
    }
}

int appapi_poll(struct pollfd *fds, nfds_t n, int timeout_ms)
{
    if (!appload_net_enter()) {
        return -1;
    }
    group_t g = {.n = 0};
    int r = -1;
    int bad = 0;
    for (nfds_t i = 0; i < n; i++) {
        fds[i].revents = 0;
        if (fds[i].fd >= 0 && !group_add(&g, fds[i].fd)) {
            fds[i].revents = POLLNVAL;
            bad++;
        }
    }
    r = bad ? bad : poll_held(fds, n, timeout_ms, &g);
    group_drop(&g);
    appload_net_leave();
    return r;
}

/* The answer to select(): a set the caller gave holds what is ready. */
static int mark(const struct pollfd *f, short asked, short ready, fd_set *set)
{
    if (!set || !(f->events & asked) || !(f->revents & ready)) {
        return 0;
    }
    FD_SET(f->fd, set);
    return 1;
}

static int sets_from(const struct pollfd *fds, nfds_t n, fd_set *rd, fd_set *wr, fd_set *ex)
{
    fd_set *const sets[] = {rd, wr, ex};
    for (size_t i = 0; i < 3; i++) {
        if (sets[i]) {
            FD_ZERO(sets[i]);
        }
    }
    int set = 0;
    for (nfds_t i = 0; i < n; i++) {
        /* A closed or failed connection is ready: the call says why. */
        set += mark(&fds[i], POLLIN, POLLIN | POLLHUP | POLLERR | POLLNVAL, rd);
        set += mark(&fds[i], POLLOUT, POLLOUT | POLLERR | POLLNVAL, wr);
        set += mark(&fds[i], POLLPRI, POLLPRI, ex);
    }
    return set;
}

/* Over poll(): one waiting loop, and no limit from FD_SETSIZE underneath. */
int appapi_select(int nfds, fd_set *rd, fd_set *wr, fd_set *ex, struct timeval *timeout)
{
    if (!appload_net_enter()) {
        return -1;
    }
    group_t g = {.n = 0};
    struct pollfd fds[SOCKS];
    nfds_t n = 0;
    int r = 0;
    for (int fd = 0; r == 0 && fd < nfds && fd < FD_SETSIZE; fd++) {
        const bool in = rd && FD_ISSET(fd, rd);
        const bool out = wr && FD_ISSET(fd, wr);
        const bool err = ex && FD_ISSET(fd, ex);
        if (!in && !out && !err) {
            continue;
        }
        if (!group_add(&g, fd)) {
            errno = EBADF;
            r = -1;
        } else {
            fds[n++] = (struct pollfd){
                .fd = fd, .events = (short)((in ? POLLIN : 0) | (out ? POLLOUT : 0) | (err ? POLLPRI : 0))};
        }
    }
    if (r == 0) {
        const int ms = timeout ? (int)(timeout->tv_sec * 1000 + (timeout->tv_usec + 999) / 1000) : -1;
        r = poll_held(fds, n, ms, &g);
    }
    if (r >= 0) {
        r = sets_from(fds, r > 0 ? n : 0, rd, wr, ex);
    }
    group_drop(&g);
    appload_net_leave();
    return r;
}

/* --- names --------------------------------------------------------------------- */

/* One question. Two hold it, the caller and the task; the last frees it. */
typedef struct appload_dns {
    atomic_int holders;
    SemaphoreHandle_t done;
    bool has_hints, has_port;
    struct addrinfo hints;
    struct addrinfo *found;
    int err;
    bool asked, answered; /* the caller's, for appload_net_answer() */
    char name[NAME_MAX_];
    char port[16];
} dns_t;

static void dns_release(dns_t *d)
{
    if (atomic_fetch_sub(&d->holders, 1) == 1) {
        if (d->found) {
            NET(freeaddrinfo)(d->found);
        }
        vSemaphoreDelete(d->done);
        free(d);
    }
}

static int dns_ask(dns_t *d)
{
    return NET(getaddrinfo)(
        d->name[0] ? d->name : NULL, d->has_port ? d->port : NULL, d->has_hints ? &d->hints : NULL, &d->found);
}

static void dns_task(void *arg)
{
    dns_t *d = arg;
    d->err = dns_ask(d);
    xSemaphoreGive(d->done);
    dns_release(d);
    atomic_fetch_sub(&s_dns_tasks, 1);
    vTaskDelete(NULL);
}

static bool is_address(const char *name)
{
    uint8_t raw[16];
    return inet_pton(AF_INET, name, raw) == 1 || inet_pton(AF_INET6, name, raw) == 1;
}

/* The answer in one block of the app's heap, so a list it forgets to free
 * goes with the app and freeaddrinfo() is one free(). */
static struct addrinfo *copy_answer(const struct addrinfo *from)
{
    typedef struct {
        struct addrinfo ai;
        struct sockaddr_storage at;
        char name[NAME_MAX_];
    } entry_t;
    size_t n = 0;
    for (const struct addrinfo *a = from; a; a = a->ai_next) {
        n++;
    }
    entry_t *e = n ? appapi_calloc(n, sizeof *e) : NULL;
    if (!e) {
        return NULL;
    }
    size_t i = 0;
    for (const struct addrinfo *a = from; a; a = a->ai_next, i++) {
        e[i].ai = *a;
        e[i].ai.ai_next = i + 1 < n ? &e[i + 1].ai : NULL;
        const size_t len = a->ai_addrlen < sizeof e[i].at ? a->ai_addrlen : sizeof e[i].at;
        memcpy(&e[i].at, a->ai_addr, len);
        e[i].ai.ai_addr = (struct sockaddr *)&e[i].at;
        if (a->ai_canonname) {
            snprintf(e[i].name, sizeof e[i].name, "%s", a->ai_canonname);
            e[i].ai.ai_canonname = e[i].name;
        }
    }
    return &e[0].ai;
}

static dns_t *dns_new(const char *name, const char *port, const struct addrinfo *hints)
{
    dns_t *d = calloc(1, sizeof *d);
    if (!d) {
        return NULL;
    }
    d->done = xSemaphoreCreateBinary();
    if (!d->done) {
        free(d);
        return NULL;
    }
    atomic_init(&d->holders, 1);
    snprintf(d->name, sizeof d->name, "%s", name ? name : "");
    snprintf(d->port, sizeof d->port, "%s", port ? port : "");
    d->has_port = port != NULL;
    if (hints) {
        d->has_hints = true;
        d->hints = *hints;
    }
    return d;
}

/* Hands the question to a task: 0, EAI_AGAIN while DNS_TASKS are at work, or
 * EAI_MEMORY. */
static int dns_start(dns_t *d)
{
    if (atomic_fetch_add(&s_dns_tasks, 1) >= DNS_TASKS) {
        atomic_fetch_sub(&s_dns_tasks, 1);
        return EAI_AGAIN;
    }
    atomic_fetch_add(&d->holders, 1);
    if (xTaskCreate(dns_task, "app_dns", DNS_STACK, d, DNS_PRIO, NULL) != pdPASS) {
        atomic_fetch_sub(&s_dns_tasks, 1);
        atomic_fetch_sub(&d->holders, 1);
        return EAI_MEMORY;
    }
    return 0;
}

static bool dns_give_up(uint32_t deadline)
{
    return appload_net_closing() || (deadline && (int32_t)(deadline - appload_net_now()) <= 0);
}

/* Waits for a place among DNS_TASKS, then for the answer; 0 or an EAI_. */
static int dns_wait(dns_t *d, uint32_t deadline)
{
    int err = dns_start(d);
    while (err == EAI_AGAIN) {
        if (dns_give_up(deadline)) {
            return EAI_FAIL;
        }
        vTaskDelay(pdMS_TO_TICKS(20) ? pdMS_TO_TICKS(20) : 1);
        err = dns_start(d);
    }
    if (err) {
        return err;
    }
    while (xSemaphoreTake(d->done, pdMS_TO_TICKS(SLICE_MS)) != pdTRUE) {
        if (dns_give_up(deadline)) {
            return EAI_FAIL;
        }
    }
    return d->err;
}

/* Inside enter(). */
static int resolve(const char *name, const char *port, const struct addrinfo *hints, struct addrinfo **out,
    uint32_t deadline)
{
    *out = NULL;
    if (!name && !port) {
        return EAI_NONAME;
    }
    if ((name && strlen(name) >= NAME_MAX_) || (port && strlen(port) >= sizeof((dns_t *)0)->port)) {
        return EAI_NONAME;
    }
    dns_t *d = dns_new(name, port, hints);
    if (!d) {
        return EAI_MEMORY;
    }
    int err;
    if (!name || is_address(name)) {
        err = dns_ask(d); /* nobody is asked, so nothing waits */
    } else if (appload_net_on_ui()) {
        ESP_LOGW(TAG, "getaddrinfo(\"%s\") refused on the LVGL task: it waits for seconds", name);
        err = EAI_FAIL;
    } else {
        err = dns_wait(d, deadline);
    }
    if (err == 0) {
        *out = copy_answer(d->found);
        err = *out ? 0 : EAI_MEMORY;
    }
    dns_release(d);
    return err;
}

int appapi_getaddrinfo(const char *name, const char *port, const struct addrinfo *hints, struct addrinfo **out)
{
    if (!appload_net_enter()) {
        return EAI_FAIL;
    }
    const int err = any_network() ? resolve(name, port, hints, out, 0) : EAI_FAIL;
    if (err && appload_net_closing()) {
        errno = ECONNABORTED;
    }
    appload_net_leave();
    return err;
}

void appapi_freeaddrinfo(struct addrinfo *list)
{
    appapi_free(list);
}

int appload_net_connect_to(const char *host, uint16_t port, int timeout_ms)
{
    const uint32_t until = deadline_in(timeout_ms > 0 ? (uint32_t)timeout_ms : 0);
    const struct addrinfo hints = {.ai_socktype = SOCK_STREAM};
    char service[8];
    snprintf(service, sizeof service, "%u", port);
    struct addrinfo *list = NULL;
    if (resolve(host, service, &hints, &list, until) != 0) {
        errno = appload_net_closing() ? ECONNABORTED : EHOSTUNREACH;
        return -1;
    }
    int fd = -1;
    int why = EHOSTUNREACH;
    for (const struct addrinfo *a = list; a && fd < 0; a = a->ai_next) {
        if (!appload_net_may_reach(a->ai_addr, a->ai_addrlen)) {
            why = errno;
            continue;
        }
        fd = adopt(NET(socket)(a->ai_family, a->ai_socktype, a->ai_protocol));
        sock_t *s = fd >= 0 ? hold(fd) : NULL;
        if (!s) {
            why = errno;
            break;
        }
        const int r = connect_until(s, a->ai_addr, a->ai_addrlen, true, until);
        why = errno;
        drop(s);
        if (r != 0) {
            close_socket(fd);
            fd = -1;
        }
    }
    appapi_free(list);
    errno = why;
    return fd;
}

/* --- without waiting, for the task of os_request and os_ws ----------------------- */

appload_dns_t *appload_net_ask(const char *host, uint16_t port)
{
    const struct addrinfo hints = {.ai_socktype = SOCK_STREAM};
    char service[8];
    snprintf(service, sizeof service, "%u", port);
    if (strlen(host) >= NAME_MAX_) {
        return NULL;
    }
    dns_t *d = dns_new(host, service, &hints);
    if (d && is_address(host)) {
        d->err = dns_ask(d);
        d->asked = d->answered = true;
    }
    return d;
}

bool appload_net_answer(appload_dns_t *d, const struct addrinfo **out)
{
    *out = NULL;
    if (!d->asked) {
        const int err = dns_start(d);
        if (err == EAI_AGAIN) {
            return false;
        }
        d->asked = true;
        if (err) {
            d->answered = true;
            d->err = err;
        }
    }
    if (!d->answered && xSemaphoreTake(d->done, 0) != pdTRUE) {
        return false;
    }
    d->answered = true;
    *out = d->err ? NULL : d->found;
    return true;
}

void appload_net_forget(appload_dns_t *d)
{
    if (d) {
        dns_release(d);
    }
}

int appload_net_dial(const struct addrinfo *to)
{
    if (!appload_net_may_reach(to->ai_addr, to->ai_addrlen)) {
        return -1;
    }
    const int fd = adopt(NET(socket)(to->ai_family, to->ai_socktype, to->ai_protocol));
    const sock_t *s = fd >= 0 ? hold(fd) : NULL;
    if (!s) {
        return -1;
    }
    if (connect_until(s, to->ai_addr, to->ai_addrlen, false, 0) == 0 || errno == EINPROGRESS) {
        return fd;
    }
    appload_net_hang_up(fd);
    return -1;
}

int appload_net_dialled(int fd)
{
    struct pollfd p = {.fd = fd, .events = POLLOUT};
    if (NET(poll)(&p, 1, 0) == 0) {
        errno = EINPROGRESS;
        return -1;
    }
    int err = 0;
    socklen_t n = sizeof err;
    if (NET(getsockopt)(fd, SOL_SOCKET, SO_ERROR, &err, &n) != 0) {
        return -1;
    }
    errno = err;
    return err ? -1 : 0;
}

void appload_net_hang_up(int fd)
{
    const int e = errno;
    close_socket(fd);
    appload_net_drop(fd);
    errno = e;
}

/* Who waits to be let in. Fewer than lwIP's queue holds
 * (CONFIG_LWIP_TCP_ACCEPTMBOX_SIZE, 6): one more is cut, while one over this
 * number is not answered and asks again. */
#define WAITING 5

int appload_net_door(uint16_t *port)
{
    if (atomic_load(&s_stopped)) {
        errno = EACCES;
        return -1;
    }
    if (!allowed("server")) {
        return -1;
    }
    const int fd = adopt(NET(socket)(AF_INET, SOCK_STREAM, 0));
    sock_t *s = fd >= 0 ? hold(fd) : NULL;
    if (!s) {
        return -1;
    }
    const int on = 1;
    NET(setsockopt)(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
    struct sockaddr_in at = {.sin_family = AF_INET, .sin_port = htons(*port)};
    socklen_t n = sizeof at;
    if (NET(bind)(fd, (const struct sockaddr *)&at, sizeof at) != 0 || NET(listen)(fd, WAITING) != 0 ||
        NET(getsockname)(fd, (struct sockaddr *)&at, &n) != 0) {
        appload_net_hang_up(fd);
        return -1;
    }
    lock();
    s->listens = true;
    unlock();
    *port = ntohs(at.sin_port);
    return fd;
}

int appload_net_let_in(int door, struct sockaddr_in *from)
{
    const sock_t *s = held(door);
    if (!s || s->dead) {
        errno = EBADF;
        return -1;
    }
    socklen_t n = sizeof *from;
    const int fd = adopt(NET(accept)(door, (struct sockaddr *)from, &n));
    sock_t *in = fd >= 0 ? hold(fd) : NULL;
    if (!in) {
        return -1;
    }
    lock();
    in->accepted = true;
    unlock();
    return fd;
}

bool appload_net_knocks(int door)
{
    struct pollfd p = {.fd = door, .events = POLLIN};
    return NET(poll)(&p, 1, 0) > 0;
}
