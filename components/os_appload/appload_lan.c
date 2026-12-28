/* os_lan.h. The devices, the services and the route are svc_netscan's, the same
 * that the Net app shows; the ports are tried here, as a job of appload_web.c,
 * and so is the announcement, because mDNS's calls wait. */
#include "os_lan.h"

#include <arpa/inet.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "esp_log.h"

#include "appload_lan.h"
#include "appload_net.h"
#include "appload_private.h"
#include "appload_web.h"
#include "svc_net.h"
#include "svc_netscan.h"

static const char *TAG = "os_lan";

#define AT_ONCE    4
#define PORT_MS    1000
#define LOOK_MS    1000 /* whether the address has changed */
#define NAME_MAX_  64
#define TYPE_MAX_  32

static const netscan_job_t JOBS[] = {NETSCAN_SCAN, NETSCAN_MDNS, NETSCAN_ROUTE};
#define N_JOBS (sizeof JOBS / sizeof JOBS[0])
static bool s_started[N_JOBS]; /* by this app: another's result is not its business */

/* --- devices, services, route: on the task that asks ------------------------------------- */

static bool uses(const char *cap)
{
    if (appload_running_uses(cap)) {
        return true;
    }
    ESP_LOGW(TAG, "refused: the manifest does not name \"%s\"", cap);
    return false;
}

/* A name is only known to be the local network's by its ending. */
static bool may_trace(const char *target)
{
    struct sockaddr_in to = {.sin_family = AF_INET};
    if (inet_pton(AF_INET, target, &to.sin_addr) == 1) {
        return uses(appload_net_is_lan(&to) ? "lan" : "internet");
    }
    const char *dot = strrchr(target, '.');
    return uses(!dot || strcasecmp(dot, ".local") == 0 ? "lan" : "internet");
}

bool os_lan_start(os_lan_job_t job, const char *target)
{
    if ((unsigned)job >= N_JOBS || (job == OS_LAN_ROUTE && (!target || !*target || strlen(target) >= 96))) {
        return false;
    }
    if (job == OS_LAN_ROUTE ? !may_trace(target) : !uses("lan")) {
        return false;
    }
    if (!svc_netscan_start(JOBS[job], job == OS_LAN_ROUTE ? target : NULL)) {
        return false;
    }
    s_started[job] = true;
    return true;
}

void os_lan_stop(os_lan_job_t job)
{
    if ((unsigned)job < N_JOBS && s_started[job]) {
        svc_netscan_cancel(JOBS[job]);
    }
}

typedef struct {
    os_lan_job_t job;
    int index;
    os_lan_info_t info;
    os_lan_device_t device;
    os_lan_service_t service;
    os_lan_hop_t hop;
    bool found;
} look_t;

static os_lan_state_t state_of(const netscan_snapshot_t *d)
{
    if (d->busy) {
        return OS_LAN_BUSY;
    }
    switch (d->error) {
    case NETSCAN_ERROR_NONE:
        return OS_LAN_DONE;
    case NETSCAN_ERROR_ADDRESS:
    case NETSCAN_ERROR_RESOLVE:
        return OS_LAN_E_NAME;
    default:
        return OS_LAN_E_FAILED;
    }
}

static int count_of(const netscan_snapshot_t *d, os_lan_job_t job)
{
    if (job == OS_LAN_DEVICES) {
        return (int)d->host_count;
    }
    return (int)(job == OS_LAN_SERVICES ? d->service_count : d->hop_count);
}

static void look_info(const netscan_snapshot_t *d, void *ctx)
{
    look_t *l = ctx;
    l->info.state = state_of(d);
    l->info.count = count_of(d, l->job);
    l->info.done = (int)d->progress;
    l->info.of = (int)d->total;
    memcpy(l->info.ip, d->resolved, sizeof l->info.ip);
}

static void look_one(const netscan_snapshot_t *d, void *ctx)
{
    look_t *l = ctx;
    l->found = l->index >= 0 && l->index < count_of(d, l->job);
    if (!l->found) {
        return;
    }
    if (l->job == OS_LAN_DEVICES) {
        const netscan_host_t *h = &d->hosts[l->index];
        os_lan_device_t *o = &l->device;
        memcpy(o->ip, h->ip, sizeof o->ip);
        memcpy(o->name, h->name, sizeof o->name);
        if (!o->name[0]) {
            memcpy(o->name, h->friendly, sizeof o->name);
        }
        memcpy(o->vendor, h->vendor, sizeof o->vendor);
        memcpy(o->maker, h->manufacturer, sizeof o->maker);
        memcpy(o->model, h->model, sizeof o->model);
        if (h->has_mac) {
            memcpy(o->mac, h->mac, sizeof o->mac);
        }
        o->rtt_ms = (int16_t)(h->has_rtt ? h->rtt_ms : -1);
        o->self = h->is_self;
        o->gateway = h->is_gateway;
    } else if (l->job == OS_LAN_SERVICES) {
        const netscan_service_t *v = &d->services[l->index];
        os_lan_service_t *o = &l->service;
        memcpy(o->name, v->instance, sizeof o->name);
        memcpy(o->type, v->type, sizeof o->type);
        memcpy(o->host, v->host, sizeof o->host);
        memcpy(o->ip, v->ip, sizeof o->ip);
        o->port = v->port;
    } else {
        memcpy(l->hop.ip, d->hops[l->index].ip, sizeof l->hop.ip);
        l->hop.rtt_ms = (int16_t)(l->hop.ip[0] ? d->hops[l->index].rtt_ms : -1);
    }
}

/* As much of `from` as the app was built to know. */
static bool give(void *out, uint32_t size, void *from, size_t n)
{
    if (size < sizeof size) {
        return false;
    }
    memcpy(from, &size, sizeof size);
    memcpy(out, from, size < n ? size : n);
    return true;
}

os_lan_state_t os_lan_info(os_lan_job_t job, os_lan_info_t *out)
{
    look_t l = {.job = job};
    if ((unsigned)job < N_JOBS && s_started[job]) {
        svc_netscan_look(JOBS[job], look_info, &l);
    }
    if (out) {
        give(out, out->size, &l.info, sizeof l.info);
    }
    return l.info.state;
}

static bool look(os_lan_job_t job, int index, look_t *l)
{
    *l = (look_t){.job = job, .index = index};
    if (s_started[job]) {
        svc_netscan_look(JOBS[job], look_one, l);
    }
    return l->found;
}

bool os_lan_device(int index, os_lan_device_t *out)
{
    look_t l;
    return out && look(OS_LAN_DEVICES, index, &l) && give(out, out->size, &l.device, sizeof l.device);
}

bool os_lan_service(int index, os_lan_service_t *out)
{
    look_t l;
    return out && look(OS_LAN_SERVICES, index, &l) && give(out, out->size, &l.service, sizeof l.service);
}

bool os_lan_hop(int index, os_lan_hop_t *out)
{
    look_t l;
    return out && look(OS_LAN_ROUTE, index, &l) && give(out, out->size, &l.hop, sizeof l.hop);
}

/* --- ports ------------------------------------------------------------------------------------- */

typedef struct {
    web_job_t job;
    char host[WEB_HOST_MAX];
    int n;
    uint16_t port[OS_LAN_PORTS_MAX];
    /* Locked. */
    uint8_t result[OS_LAN_PORTS_MAX];
    os_lan_info_t info;
    /* The task's. */
    appload_dns_t *dns;
    struct sockaddr_in to;
    int next;
    struct {
        int fd; /* -1: none */
        int index;
        uint32_t since;
    } knock[AT_ONCE];
} ports_t;

static ports_t *s_ports; /* on the app's side: the last one started */

static void ports_over(ports_t *p, os_lan_state_t state)
{
    web_lock();
    p->info.state = state;
    web_unlock();
    web_moved(&p->job);
}

static bool ports_find(ports_t *p)
{
    const struct addrinfo *a = NULL;
    p->dns = p->dns ? p->dns : appload_net_ask(p->host, 1);
    if (!p->dns) {
        ports_over(p, OS_LAN_E_FAILED);
        return false;
    }
    if (!appload_net_answer(p->dns, &a)) {
        return false;
    }
    while (a && a->ai_family != AF_INET) {
        a = a->ai_next;
    }
    if (a) {
        memcpy(&p->to, a->ai_addr, sizeof p->to);
    }
    appload_net_forget(p->dns);
    p->dns = NULL;
    if (!a) {
        ports_over(p, web_offline() ? OS_LAN_E_OFFLINE : OS_LAN_E_NAME);
        return false;
    }
    if (!appload_net_may_reach((const struct sockaddr *)&p->to, sizeof p->to)) {
        ports_over(p, OS_LAN_E_DENIED);
        return false;
    }
    web_lock();
    inet_ntop(AF_INET, &p->to.sin_addr, p->info.ip, sizeof p->info.ip);
    web_unlock();
    return true;
}

static void note(ports_t *p, int index, os_lan_port_t result)
{
    web_lock();
    p->result[index] = (uint8_t)result;
    p->info.done++;
    p->info.count += result == OS_LAN_PORT_OPEN;
    web_unlock();
}

/* One of the AT_ONCE places. False when it has nothing left to do. */
static bool knock(ports_t *p, int i, uint32_t now)
{
    if (p->knock[i].fd < 0) {
        if (p->next == p->n) {
            return false;
        }
        p->to.sin_port = htons(p->port[p->next]);
        const struct addrinfo a = {.ai_family = AF_INET, .ai_socktype = SOCK_STREAM, .ai_addrlen = sizeof p->to,
            .ai_addr = (struct sockaddr *)&p->to};
        const int fd = appload_net_dial(&a);
        if (fd < 0 && (errno == EMFILE || errno == ENFILE || errno == ENOMEM || errno == ENOBUFS)) {
            return true; /* when there is one to spare */
        }
        const int index = p->next++;
        if (fd < 0) {
            note(p, index, errno == ECONNREFUSED ? OS_LAN_PORT_CLOSED : OS_LAN_PORT_SILENT);
            return true;
        }
        p->knock[i].fd = fd;
        p->knock[i].index = index;
        p->knock[i].since = now;
    }
    os_lan_port_t result = OS_LAN_PORT_OPEN;
    if (appload_net_dialled(p->knock[i].fd) != 0) {
        if (errno == EINPROGRESS && now - p->knock[i].since < PORT_MS) {
            return true;
        }
        result = errno == ECONNREFUSED || errno == ECONNRESET ? OS_LAN_PORT_CLOSED : OS_LAN_PORT_SILENT;
    }
    appload_net_hang_up(p->knock[i].fd);
    p->knock[i].fd = -1;
    note(p, p->knock[i].index, result);
    return true;
}

static void ports_drop(ports_t *p)
{
    for (int i = 0; i < AT_ONCE; i++) {
        if (p->knock[i].fd >= 0) {
            appload_net_hang_up(p->knock[i].fd);
            p->knock[i].fd = -1;
        }
    }
    appload_net_forget(p->dns);
    p->dns = NULL;
}

static bool ports_step(web_job_t *j, uint32_t now)
{
    ports_t *p = (ports_t *)j;
    web_lock();
    const bool stop = j->closed || p->info.state != OS_LAN_BUSY;
    web_unlock();
    if (stop) {
        ports_drop(p);
        return false;
    }
    if (!p->to.sin_family && !ports_find(p)) {
        return false;
    }
    bool any = false;
    for (int i = 0; i < AT_ONCE; i++) {
        any |= knock(p, i, now);
    }
    if (!any) {
        ports_over(p, OS_LAN_DONE);
    }
    return false; /* the answers take longer than a turn */
}

static bool ports_finished(const web_job_t *j)
{
    (void)j;
    return true; /* its step has just dropped everything */
}

static bool ports_ready(const web_job_t *j)
{
    return ((const ports_t *)j)->info.state != OS_LAN_BUSY;
}

static void ports_free(web_job_t *j)
{
    ports_drop((ports_t *)j);
    web_free(j);
}

static const web_kind_t PORTS = {
    .step = ports_step, .finished = ports_finished, .ready = ports_ready, .free = ports_free};

void os_lan_ports_stop(void)
{
    web_job_close((web_job_t *)s_ports, &PORTS);
    s_ports = NULL;
}

bool os_lan_ports_start(const char *host, const uint16_t *ports, int n)
{
    if (!host || !*host || strlen(host) >= WEB_HOST_MAX || !ports || n < 1 || n > OS_LAN_PORTS_MAX) {
        return false;
    }
    os_lan_ports_stop();
    ports_t *p = web_calloc(sizeof *p);
    if (!p) {
        return false;
    }
    strlcpy(p->host, host, sizeof p->host);
    memcpy(p->port, ports, (size_t)n * sizeof *ports);
    p->n = n;
    p->info = (os_lan_info_t){.state = OS_LAN_BUSY, .of = n};
    for (int i = 0; i < AT_ONCE; i++) {
        p->knock[i].fd = -1;
    }
    if (!web_job_start(&p->job, &PORTS)) {
        ports_free(&p->job);
        return false;
    }
    s_ports = p;
    return true;
}

os_lan_state_t os_lan_ports_info(os_lan_info_t *out)
{
    os_lan_info_t now = {0};
    if (web_job_enter((web_job_t *)s_ports, &PORTS)) {
        now = s_ports->info;
        web_job_leave();
    }
    if (out) {
        give(out, out->size, &now, sizeof now);
    }
    return now.state;
}

os_lan_port_t os_lan_port(int index)
{
    os_lan_port_t r = OS_LAN_PORT_WAITING;
    if (web_job_enter((web_job_t *)s_ports, &PORTS)) {
        if (index >= 0 && index < s_ports->n) {
            r = (os_lan_port_t)s_ports->result[index];
        }
        web_job_leave();
    }
    return r;
}

/* --- being found ------------------------------------------------------------------------------------ */

typedef struct {
    web_job_t job;
    char name[NAME_MAX_];
    char type[TYPE_MAX_];
    uint16_t port;
    char ip[16]; /* announced with this one; "" for not yet */
    uint32_t looked;
} notice_t;

static notice_t *s_notice; /* on the app's side */
static char s_host[32];    /* written once, before the first notice says it is out. Locked. */
static char s_shown[40];

static bool notice_step(web_job_t *j, uint32_t now)
{
    notice_t *n = (notice_t *)j;
    web_lock();
    const bool closed = j->closed;
    web_unlock();
    if (closed) {
        if (n->ip[0]) {
            svc_netscan_withdraw();
            n->ip[0] = '\0';
        }
        return false;
    }
    if (n->looked && now - n->looked < LOOK_MS) {
        return false;
    }
    n->looked = now ? now : 1;
    net_status_t net = {0};
    svc_net_get(&net);
    if (!net.connected || strcmp(net.ip, n->ip) == 0) {
        return false;
    }
    char host[sizeof s_host];
    if (svc_netscan_announce(n->name, n->type, n->port, host, sizeof host)) {
        web_lock();
        strlcpy(n->ip, net.ip, sizeof n->ip);
        strlcpy(s_host, host, sizeof s_host);
        web_unlock();
    }
    return false;
}

static bool notice_finished(const web_job_t *j)
{
    (void)j;
    return true;
}

static bool notice_ready(const web_job_t *j)
{
    return ((const notice_t *)j)->ip[0] != '\0';
}

static void notice_free(web_job_t *j)
{
    if (((notice_t *)j)->ip[0]) { /* the app has closed */
        svc_netscan_withdraw();
    }
    web_free(j);
}

static const web_kind_t NOTICE = {
    .step = notice_step, .finished = notice_finished, .ready = notice_ready, .free = notice_free};

/* "_http._tcp" (RFC 6763 §7). */
static bool valid_type(const char *type)
{
    const char *dot = strchr(type, '.');
    const size_t n = dot ? (size_t)(dot - type) : 0;
    if (type[0] != '_' || n < 2 || n > 16 || (strcmp(dot, "._tcp") != 0 && strcmp(dot, "._udp") != 0)) {
        return false;
    }
    for (size_t i = 1; i < n; i++) {
        const char c = type[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-')) {
            return false;
        }
    }
    return true;
}

bool os_lan_announce(const char *name, const char *type, uint16_t port)
{
    if (!name || !*name || strlen(name) >= NAME_MAX_ || !type || !valid_type(type) || !port || !uses("server")) {
        return false;
    }
    os_lan_withdraw();
    notice_t *n = web_calloc(sizeof *n);
    if (!n) {
        return false;
    }
    strlcpy(n->name, name, sizeof n->name);
    strlcpy(n->type, type, sizeof n->type);
    n->port = port;
    if (!web_job_start(&n->job, &NOTICE)) {
        web_free(n);
        return false;
    }
    s_notice = n;
    return true;
}

const char *os_lan_announced(void)
{
    s_shown[0] = '\0';
    if (web_job_enter((web_job_t *)s_notice, &NOTICE)) {
        if (s_notice->ip[0]) {
            snprintf(s_shown, sizeof s_shown, "%s.local", s_host);
        }
        web_job_leave();
    }
    return s_shown;
}

void os_lan_withdraw(void)
{
    web_job_close((web_job_t *)s_notice, &NOTICE);
    s_notice = NULL;
}

/* --- the app has closed --------------------------------------------------------------------------------- */

void appload_lan_end(void)
{
    for (size_t i = 0; i < N_JOBS; i++) {
        if (s_started[i]) {
            svc_netscan_cancel(JOBS[i]);
            s_started[i] = false;
        }
    }
    s_ports = NULL;
    s_notice = NULL;
}
