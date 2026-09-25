/* IPv4 LAN tools. Every socket and blocking query lives on the worker. */
#include "svc_netscan.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <netdb.h>
#include <stdio.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include "esp_netif.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/etharp.h"
#include "lwip/inet_chksum.h"
#include "lwip/netif.h"
#include "mdns.h"
#include "svc_net.h"
#include "vendor_db.h"

static netscan_snapshot_t s_data;
static SemaphoreHandle_t s_lock;
static volatile bool s_cancel;
static bool s_mdns_ready;
static esp_netif_t *s_mdns_netif;

static void lock(void) { xSemaphoreTake(s_lock, portMAX_DELAY); }
static void unlock(void) { xSemaphoreGive(s_lock); }
static uint32_t now_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }

static void set_error(netscan_error_t error)
{
    lock();
    s_data.error = error;
    unlock();
}

static bool same_network(const net_status_t *started)
{
    net_status_t now;
    svc_net_get(&now);
    return !s_cancel && now.connected && now.backend == started->backend &&
           strcmp(now.ip, started->ip) == 0;
}

static void add_host(uint32_t addr, const uint8_t *mac, uint8_t evidence)
{
    struct in_addr in = {.s_addr = addr};
    char ip[16];
    inet_ntop(AF_INET, &in, ip, sizeof ip);
    lock();
    unsigned i = 0;
    while (i < s_data.host_count && strcmp(s_data.hosts[i].ip, ip) != 0) ++i;
    if (i == s_data.host_count) {
        if (i == NETSCAN_HOST_MAX) { unlock(); return; }
        memset(&s_data.hosts[i], 0, sizeof s_data.hosts[i]);
        snprintf(s_data.hosts[i].ip, sizeof s_data.hosts[i].ip, "%s", ip);
        ++s_data.host_count;
    }
    netscan_host_t *h = &s_data.hosts[i];
    h->evidence |= evidence;
    h->seen_ms = now_ms();
    if (mac) {
        memcpy(h->mac, mac, 6);
        h->has_mac = true;
        /* A locally administered address has no reliable IEEE vendor. */
        if (!(mac[0] & 0x02)) vendor_db_oui(mac, h->vendor, sizeof h->vendor);
    }
    unlock();
}

typedef struct {
    uint8_t ifindex;
    ip4_addr_t target;
    bool request;
    bool found;
    uint8_t mac[6];
} arp_ctx_t;

static esp_err_t arp_in_tcpip(void *arg)
{
    arp_ctx_t *c = arg;
    struct netif *iface = netif_get_by_index(c->ifindex);
    if (!iface) return ESP_ERR_NOT_FOUND;
    if (c->request) return etharp_request(iface, &c->target) == ERR_OK ? ESP_OK : ESP_FAIL;
    for (size_t i = 0; i < ARP_TABLE_SIZE; ++i) {
        ip4_addr_t *ip = NULL;
        struct netif *owner = NULL;
        struct eth_addr *mac = NULL;
        if (!etharp_get_entry(i, &ip, &owner, &mac) || owner != iface) continue;
        if (ip->addr != c->target.addr) continue;
        memcpy(c->mac, mac->addr, 6);
        c->found = true;
        break;
    }
    return ESP_OK;
}

static void scan_lan(const net_status_t *net, unsigned ifindex)
{
    struct in_addr self, mask;
    if (inet_pton(AF_INET, net->ip, &self) != 1 ||
        inet_pton(AF_INET, net->netmask, &mask) != 1) {
        set_error(NETSCAN_ERROR_ADDRESS); return;
    }
    const uint32_t ip = ntohl(self.s_addr), m = ntohl(mask.s_addr);
    const uint32_t base = ip & m, broadcast = base | ~m;
    if (broadcast <= base + 1) return;
    /* Scan at most the /24 containing us on a larger LAN. Never send a
     * surprising thousands-of-addresses sweep because DHCP supplied /16. */
    uint32_t first = base + 1, last = broadcast - 1;
    if (last - first + 1 > 254) {
        first = (ip & 0xffffff00u) + 1;
        last = first + 253;
        if (first < base + 1) first = base + 1;
        if (last >= broadcast) last = broadcast - 1;
    }
    lock();
    snprintf(s_data.network, sizeof s_data.network, "%u.%u.%u.%u%s",
             (unsigned)(first >> 24), (unsigned)((first >> 16) & 255),
             (unsigned)((first >> 8) & 255), (unsigned)(first & 255),
             (broadcast - base > 256) ? " (partial /24)" : "");
    s_data.total = last - first + 1;
    unlock();
    add_host(self.s_addr, NULL, 0);
    lock();
    for (unsigned i = 0; i < s_data.host_count; ++i)
        if (strcmp(s_data.hosts[i].ip, net->ip) == 0) s_data.hosts[i].is_self = true;
    unlock();
    for (uint32_t addr = first; addr <= last && same_network(net); ++addr) {
        if (addr == ip) continue;
        arp_ctx_t c = {.ifindex = (uint8_t)ifindex,
                       .target.addr = htonl(addr), .request = true};
        if (esp_netif_tcpip_exec(arp_in_tcpip, &c) == ESP_OK) {
            vTaskDelay(pdMS_TO_TICKS(65));
            c.request = false;
            if (esp_netif_tcpip_exec(arp_in_tcpip, &c) == ESP_OK && c.found)
                add_host(c.target.addr, c.mac, 1);
        }
        lock(); s_data.progress = addr - first + 1; unlock();
    }
    lock();
    for (unsigned i = 0; i < s_data.host_count; ++i)
        if (net->gw[0] && strcmp(s_data.hosts[i].ip, net->gw) == 0)
            s_data.hosts[i].is_gateway = true;
    unlock();
}

static bool mdns_ready(void)
{
    if (!s_mdns_ready) s_mdns_ready = (mdns_init() == ESP_OK);
    if (s_mdns_ready) {
        /* The hosted Wi-Fi interface is a custom Ethernet-shaped netif, not
         * IDF's built-in WIFI_STA_DEF. Register whichever route is active. */
        esp_netif_t *iface = esp_netif_get_default_netif();
        if (iface && iface != s_mdns_netif) {
            mdns_register_netif(iface);
            s_mdns_netif = iface;
        }
    }
    return s_mdns_ready;
}

static void browse_services(const net_status_t *net)
{
    if (!mdns_ready()) { set_error(NETSCAN_ERROR_MDNS); return; }
    static const struct { const char *type, *proto; } types[] = {
        {"_http", "_tcp"}, {"_https", "_tcp"}, {"_ssh", "_tcp"},
        {"_ipp", "_tcp"}, {"_printer", "_tcp"}, {"_smb", "_tcp"},
        {"_airplay", "_tcp"}, {"_workstation", "_tcp"},
    };
    lock(); s_data.total = sizeof types / sizeof types[0]; unlock();
    for (unsigned i = 0; i < sizeof types / sizeof types[0] && same_network(net); ++i) {
        mdns_result_t *results = NULL;
        if (mdns_query_ptr(types[i].type, types[i].proto, 1200, 12, &results) == ESP_OK) {
            for (mdns_result_t *r = results; r; r = r->next) {
                if (r->esp_netif && r->esp_netif != esp_netif_get_default_netif()) continue;
                if (r->addr && r->addr->addr.type == IPADDR_TYPE_V4 && r->hostname) {
                    uint32_t addr = r->addr->addr.u_addr.ip4.addr;
                    add_host(addr, NULL, 8);
                    struct in_addr in = {.s_addr = addr};
                    char found_ip[16];
                    inet_ntop(AF_INET, &in, found_ip, sizeof found_ip);
                    lock();
                    for (unsigned h = 0; h < s_data.host_count; ++h)
                        if (strcmp(s_data.hosts[h].ip, found_ip) == 0) {
                            snprintf(s_data.hosts[h].name, sizeof s_data.hosts[h].name,
                                     "%s.local", r->hostname);
                            break;
                        }
                    unlock();
                }
                lock();
                if (s_data.service_count < NETSCAN_SERVICE_MAX) {
                    netscan_service_t *v = &s_data.services[s_data.service_count++];
                    snprintf(v->type, sizeof v->type, "%s.%s", types[i].type, types[i].proto);
                    snprintf(v->instance, sizeof v->instance, "%s", r->instance_name ? r->instance_name : "");
                    snprintf(v->host, sizeof v->host, "%s", r->hostname ? r->hostname : "");
                    v->port = r->port;
                    v->ip[0] = '\0';
                    if (r->addr && r->addr->addr.type == IPADDR_TYPE_V4)
                        snprintf(v->ip, sizeof v->ip, IPSTR, IP2STR(&r->addr->addr.u_addr.ip4));
                }
                unlock();
            }
            mdns_query_results_free(results);
        }
        lock(); s_data.progress = i + 1; unlock();
    }
}

static bool resolve_target(const char *name, struct in_addr *out)
{
    if (inet_pton(AF_INET, name, out) == 1) return true;
    const size_t n = strlen(name);
    if (n > 6 && strcmp(name + n - 6, ".local") == 0) {
        if (!mdns_ready()) return false;
        char host[96];
        if (n - 6 >= sizeof host) return false;
        memcpy(host, name, n - 6); host[n - 6] = '\0';
        esp_ip4_addr_t addr;
        if (mdns_query_a(host, 2000, &addr) != ESP_OK) return false;
        out->s_addr = addr.addr;
        return true;
    }
    struct addrinfo hints = {.ai_family = AF_INET, .ai_socktype = SOCK_STREAM};
    struct addrinfo *result = NULL;
    if (getaddrinfo(name, NULL, &hints, &result) != 0 || !result) return false;
    *out = ((struct sockaddr_in *)result->ai_addr)->sin_addr;
    freeaddrinfo(result);
    return true;
}

typedef struct __attribute__((packed)) {
    uint8_t type, code;
    uint16_t checksum, id, seq;
} echo_t;

static void bind_interface(int sock, unsigned index)
{
    if (!index) return;
    struct ifreq iface = {0};
    if (!if_indextoname(index, iface.ifr_name)) return;
    setsockopt(sock, SOL_SOCKET, SO_BINDTODEVICE, &iface, sizeof iface);
}

/* Returns 0 for destination, 11 for an intermediate router, 3 for unreachable,
 * or -1 for timeout. Match the quoted original echo in error replies: a busy
 * LAN may deliver unrelated ICMP to the same raw socket. */
static int echo_probe(int sock, struct in_addr target, uint16_t id, uint16_t seq,
                      int ttl, char from_ip[16], int16_t *rtt)
{
    echo_t e = {.type = 8, .code = 0, .id = htons(id), .seq = htons(seq)};
    e.checksum = inet_chksum(&e, sizeof e);
    setsockopt(sock, IPPROTO_IP, IP_TTL, &ttl, sizeof ttl);
    struct sockaddr_in dst = {.sin_family = AF_INET, .sin_addr = target};
    int64_t started = esp_timer_get_time();
    if (sendto(sock, &e, sizeof e, 0, (struct sockaddr *)&dst, sizeof dst) < 0) return -1;
    for (;;) {
        uint8_t buf[192];
        struct sockaddr_in src;
        socklen_t src_len = sizeof src;
        ssize_t n = recvfrom(sock, buf, sizeof buf, 0, (struct sockaddr *)&src, &src_len);
        if (n < 0 || esp_timer_get_time() - started > 900000) return -1;
        if (n < 28 || (buf[0] >> 4) != 4) continue;
        size_t hdr = (buf[0] & 15u) * 4u;
        if (hdr < 20 || (size_t)n < hdr + 8) continue;
        const uint8_t *icmp = buf + hdr;
        int kind = icmp[0];
        if (kind == 0) {
            const echo_t *reply = (const echo_t *)icmp;
            if (reply->id != htons(id) || reply->seq != htons(seq)) continue;
        } else if (kind == 11 || kind == 3) {
            const uint8_t *quoted = icmp + 8;
            size_t remain = (size_t)n - hdr - 8;
            if (remain < 28 || (quoted[0] >> 4) != 4) continue;
            size_t qhdr = (quoted[0] & 15u) * 4u;
            if (qhdr < 20 || remain < qhdr + sizeof(echo_t)) continue;
            const echo_t *original = (const echo_t *)(quoted + qhdr);
            if (original->type != 8 || original->id != htons(id) || original->seq != htons(seq)) continue;
        } else continue;
        inet_ntop(AF_INET, &src.sin_addr, from_ip, 16);
        int64_t elapsed = (esp_timer_get_time() - started + 500) / 1000;
        *rtt = (int16_t)(elapsed > INT16_MAX ? INT16_MAX : elapsed);
        return kind;
    }
}

static void ping_discovered(const net_status_t *net, unsigned ifindex)
{
    int sock = socket(AF_INET, SOCK_RAW, IPPROTO_ICMP);
    if (sock < 0) return; /* ARP discoveries remain useful without ICMP */
    bind_interface(sock, ifindex);
    struct timeval timeout = {.tv_sec = 0, .tv_usec = 160000};
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout);
    lock();
    unsigned count = s_data.host_count;
    s_data.total += count;
    unlock();
    uint16_t id = (uint16_t)(now_ms() & 0xffffu);
    for (unsigned i = 0; i < count && same_network(net); ++i) {
        char ip[16];
        bool self;
        lock();
        snprintf(ip, sizeof ip, "%s", s_data.hosts[i].ip);
        self = s_data.hosts[i].is_self;
        unlock();
        if (self) { lock(); ++s_data.progress; unlock(); continue; }
        struct in_addr target;
        if (inet_pton(AF_INET, ip, &target) == 1) {
            char from[16] = "";
            int16_t ms = -1;
            if (echo_probe(sock, target, id, (uint16_t)(i + 1), 64, from, &ms) == 0) {
                lock();
                s_data.hosts[i].evidence |= 2;
                s_data.hosts[i].rtt_ms = ms;
                s_data.hosts[i].has_rtt = true;
                unlock();
            }
        }
        lock(); ++s_data.progress; unlock();
    }
    close(sock);
}

static void run_echo(const net_status_t *net, unsigned ifindex, struct in_addr target, bool route)
{
    int sock = socket(AF_INET, SOCK_RAW, IPPROTO_ICMP);
    if (sock < 0) { set_error(NETSCAN_ERROR_ICMP); return; }
    bind_interface(sock, ifindex);
    struct timeval timeout = {.tv_sec = 0, .tv_usec = 800000};
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout);
    uint16_t id = (uint16_t)(now_ms() & 0xffffu);
    unsigned limit = route ? NETSCAN_HOP_MAX : 16;
    lock(); s_data.total = limit; unlock();
    for (unsigned i = 0; i < limit && same_network(net); ++i) {
        char from[16] = "";
        int16_t ms = -1;
        int kind = echo_probe(sock, target, id, (uint16_t)(i + 1), route ? (int)(i + 1) : 64,
                              from, &ms);
        lock();
        ++s_data.sent;
        if (kind == 0) ++s_data.received;
        if (route) {
            unsigned j = s_data.hop_count++;
            snprintf(s_data.hops[j].ip, sizeof s_data.hops[j].ip, "%s", from);
            s_data.hops[j].rtt_ms = ms;
        } else s_data.ping_ms[s_data.ping_count++] = ms;
        s_data.progress = i + 1;
        unlock();
        if (route && (kind == 0 || kind == 3)) break;
        if (!route) vTaskDelay(pdMS_TO_TICKS(300));
    }
    close(sock);
}

static netscan_port_state_t test_port(struct in_addr ip, unsigned ifindex, uint16_t port)
{
    int sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (sock < 0) return NETSCAN_PORT_UNKNOWN;
    bind_interface(sock, ifindex);
    fcntl(sock, F_SETFL, fcntl(sock, F_GETFL, 0) | O_NONBLOCK);
    struct sockaddr_in dst = {.sin_family = AF_INET, .sin_addr = ip,
                              .sin_port = htons(port)};
    int rc = connect(sock, (struct sockaddr *)&dst, sizeof dst);
    netscan_port_state_t state = NETSCAN_PORT_UNKNOWN;
    if (rc == 0) state = NETSCAN_PORT_OPEN;
    else if (errno == ECONNREFUSED) state = NETSCAN_PORT_CLOSED;
    else if (errno == EINPROGRESS) {
        fd_set writefds;
        FD_ZERO(&writefds); FD_SET(sock, &writefds);
        struct timeval timeout = {.tv_sec = 0, .tv_usec = 450000};
        rc = select(sock + 1, NULL, &writefds, NULL, &timeout);
        if (rc == 0) state = NETSCAN_PORT_TIMEOUT;
        else if (rc > 0) {
            int soerr = 0; socklen_t n = sizeof soerr;
            getsockopt(sock, SOL_SOCKET, SO_ERROR, &soerr, &n);
            state = soerr == 0 ? NETSCAN_PORT_OPEN :
                    soerr == ECONNREFUSED ? NETSCAN_PORT_CLOSED : NETSCAN_PORT_TIMEOUT;
        }
    }
    close(sock);
    return state;
}

static void run_ports(const net_status_t *net, unsigned ifindex, struct in_addr target)
{
    static const uint16_t ports[] = {22, 53, 80, 443, 445, 631, 3389, 8080};
    lock(); s_data.total = sizeof ports / sizeof ports[0]; unlock();
    for (unsigned i = 0; i < sizeof ports / sizeof ports[0] && same_network(net); ++i) {
        netscan_port_state_t state = test_port(target, ifindex, ports[i]);
        lock();
        s_data.ports[i] = (netscan_port_t){.port = ports[i], .state = state};
        s_data.port_count = s_data.progress = i + 1;
        unlock();
    }
}

static void worker(void *arg)
{
    (void)arg;
    net_status_t net;
    svc_net_get(&net);
    esp_netif_t *iface = esp_netif_get_default_netif();
    int index = iface ? esp_netif_get_netif_impl_index(iface) : 0;
    lock();
    netscan_job_t job = s_data.job;
    char target[sizeof s_data.target];
    snprintf(target, sizeof target, "%s", s_data.target);
    unlock();
    if (!net.connected || index <= 0) set_error(NETSCAN_ERROR_INTERFACE);
    else if (job == NETSCAN_SCAN) {
        scan_lan(&net, (unsigned)index);
        if (same_network(&net)) ping_discovered(&net, (unsigned)index);
    }
    else if (job == NETSCAN_MDNS) browse_services(&net);
    else {
        struct in_addr ip;
        if (!resolve_target(target, &ip)) set_error(NETSCAN_ERROR_RESOLVE);
        else {
            lock(); inet_ntop(AF_INET, &ip, s_data.resolved, sizeof s_data.resolved); unlock();
            if (job == NETSCAN_PING) run_echo(&net, (unsigned)index, ip, false);
            else if (job == NETSCAN_ROUTE) run_echo(&net, (unsigned)index, ip, true);
            else if (job == NETSCAN_PORTS) run_ports(&net, (unsigned)index, ip);
        }
    }
    lock(); s_data.busy = false; unlock();
    vTaskDelete(NULL);
}

bool svc_netscan_start(netscan_job_t job, const char *target)
{
    if (job < NETSCAN_SCAN || job > NETSCAN_PORTS) return false;
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    if (!s_lock) return false;
    net_status_t net;
    svc_net_get(&net);
    if (!net.connected) return false;
    lock();
    if (s_data.busy) { unlock(); return false; }
    /* Keep discoveries while another diagnostic runs. Only the result owned
     * by the new operation is replaced. */
    s_data.progress = s_data.total = s_data.sent = s_data.received = 0;
    s_data.error = NETSCAN_ERROR_NONE;
    s_data.resolved[0] = '\0';
    if (job == NETSCAN_SCAN) s_data.host_count = 0;
    if (job == NETSCAN_MDNS) s_data.service_count = 0;
    if (job == NETSCAN_PING) s_data.ping_count = 0;
    if (job == NETSCAN_ROUTE) s_data.hop_count = 0;
    if (job == NETSCAN_PORTS) s_data.port_count = 0;
    s_data.job = job;
    s_data.busy = true;
    snprintf(s_data.target, sizeof s_data.target, "%s", target ? target : "");
    s_cancel = false;
    unlock();
    if (xTaskCreate(worker, "netscan", 8192, NULL, 3, NULL) != pdPASS) {
        lock(); s_data.busy = false; unlock();
        return false;
    }
    return true;
}

void svc_netscan_cancel(void) { s_cancel = true; }

void svc_netscan_snapshot(netscan_snapshot_t *out)
{
    if (!out) return;
    if (!s_lock) { memset(out, 0, sizeof *out); return; }
    lock(); memcpy(out, &s_data, sizeof *out); unlock();
}
