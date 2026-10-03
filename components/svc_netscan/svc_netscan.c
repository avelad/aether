/* IPv4 LAN tools. Every socket and blocking query lives on the worker. */
#include "svc_netscan.h"
#include "dns_ptr.h"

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
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/etharp.h"
#include "lwip/dns.h"
#include "lwip/inet_chksum.h"
#include "lwip/netif.h"
#include "mdns.h"
#include "svc_net.h"
#include "vendor_db.h"

static EXT_RAM_BSS_ATTR netscan_snapshot_t s_results[NETSCAN_PORTS + 1];
static SemaphoreHandle_t s_lock;
static SemaphoreHandle_t s_mdns_lock;
static SemaphoreHandle_t s_dns_lock;
static volatile bool s_cancel[NETSCAN_PORTS + 1];
static bool s_mdns_ready;
static esp_netif_t *s_mdns_netif;

static void lock(void) { xSemaphoreTake(s_lock, portMAX_DELAY); }
static void unlock(void) { xSemaphoreGive(s_lock); }
static uint32_t now_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }

static void set_error(netscan_snapshot_t *d, netscan_error_t error)
{
    lock();
    d->error = error;
    unlock();
}

static bool same_network(const net_status_t *started, netscan_job_t job)
{
    net_status_t now;
    svc_net_get(&now);
    return !s_cancel[job] && now.connected && now.backend == started->backend &&
           strcmp(now.ip, started->ip) == 0;
}

static void add_host(netscan_snapshot_t *d, uint32_t addr, const uint8_t *mac, uint8_t evidence)
{
    struct in_addr in = {.s_addr = addr};
    char ip[16];
    inet_ntop(AF_INET, &in, ip, sizeof ip);
    lock();
    unsigned i = 0;
    while (i < d->host_count && strcmp(d->hosts[i].ip, ip) != 0) ++i;
    if (i == d->host_count) {
        if (i == NETSCAN_HOST_MAX) { unlock(); return; }
        memset(&d->hosts[i], 0, sizeof d->hosts[i]);
        snprintf(d->hosts[i].ip, sizeof d->hosts[i].ip, "%s", ip);
        ++d->host_count;
    }
    netscan_host_t *h = &d->hosts[i];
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

/* The hosted Wi-Fi route is arbitrated once a second. A newly connected Wi-Fi
 * link can already report an IP while the stale Ethernet netif is still the
 * default, so select by the address actually reported by svc_net. */
typedef struct {
    uint32_t address;
    esp_netif_t *found;
} netif_match_t;

static esp_err_t find_active_netif(void *arg)
{
    netif_match_t *match = arg;
    for (esp_netif_t *iface = esp_netif_next_unsafe(NULL); iface;
         iface = esp_netif_next_unsafe(iface)) {
        esp_netif_ip_info_t info;
        if (esp_netif_get_ip_info(iface, &info) == ESP_OK &&
            info.ip.addr == match->address) {
            match->found = iface;
            break;
        }
    }
    return ESP_OK;
}

static esp_netif_t *active_netif(const net_status_t *net)
{
    struct in_addr wanted;
    if (inet_pton(AF_INET, net->ip, &wanted) != 1) return NULL;
    netif_match_t match = {.address = wanted.s_addr};
    if (esp_netif_tcpip_exec(find_active_netif, &match) != ESP_OK) return NULL;
    return match.found;
}

static void name_host(netscan_snapshot_t *d, const net_status_t *net, unsigned ifindex,
                      const char *ip);

static void scan_lan(netscan_snapshot_t *d, const net_status_t *net, unsigned ifindex)
{
    struct in_addr self, mask;
    if (inet_pton(AF_INET, net->ip, &self) != 1 ||
        inet_pton(AF_INET, net->netmask, &mask) != 1) {
        set_error(d, NETSCAN_ERROR_ADDRESS); return;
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
    snprintf(d->network, sizeof d->network, "%u.%u.%u.%u%s",
             (unsigned)(first >> 24), (unsigned)((first >> 16) & 255),
             (unsigned)((first >> 8) & 255), (unsigned)(first & 255),
             (broadcast - base > 256) ? " (partial /24)" : "");
    d->total = last - first + 1;
    unlock();
    add_host(d, self.s_addr, NULL, 0);
    lock();
    for (unsigned i = 0; i < d->host_count; ++i)
        if (strcmp(d->hosts[i].ip, net->ip) == 0) d->hosts[i].is_self = true;
    unlock();
    name_host(d, net, ifindex, net->ip);
    for (uint32_t addr = first; addr <= last && same_network(net, NETSCAN_SCAN); ++addr) {
        if (addr == ip) continue;
        arp_ctx_t c = {.ifindex = (uint8_t)ifindex,
                       .target.addr = htonl(addr), .request = true};
        if (esp_netif_tcpip_exec(arp_in_tcpip, &c) == ESP_OK) {
            vTaskDelay(pdMS_TO_TICKS(65));
            c.request = false;
            if (esp_netif_tcpip_exec(arp_in_tcpip, &c) == ESP_OK && c.found) {
                add_host(d, c.target.addr, c.mac, 1);
                struct in_addr found = {.s_addr = c.target.addr};
                char found_ip[16];
                inet_ntop(AF_INET, &found, found_ip, sizeof found_ip);
                lock();
                for (unsigned i = 0; i < d->host_count; ++i)
                    if (!strcmp(d->hosts[i].ip, found_ip))
                        d->hosts[i].is_gateway = net->gw[0] && !strcmp(found_ip, net->gw);
                unlock();
                name_host(d, net, ifindex, found_ip);
            }
        }
        lock(); d->progress = addr - first + 1; unlock();
    }
    lock();
    for (unsigned i = 0; i < d->host_count; ++i)
        if (net->gw[0] && strcmp(d->hosts[i].ip, net->gw) == 0)
            d->hosts[i].is_gateway = true;
    unlock();
}

static bool mdns_ready(void)
{
    xSemaphoreTake(s_mdns_lock, portMAX_DELAY);
    if (!s_mdns_ready) {
        esp_err_t err = mdns_init();
        s_mdns_ready = (err == ESP_OK || err == ESP_ERR_INVALID_STATE);
    }
    if (s_mdns_ready) {
        /* The hosted Wi-Fi interface is a custom Ethernet-shaped netif, not
         * IDF's built-in WIFI_STA_DEF. Register whichever route is active. */
        net_status_t net;
        svc_net_get(&net);
        esp_netif_t *iface = active_netif(&net);
        /* REGISTERING IS NOT ENABLING. mdns_register_netif() only adds the
         * interface to the list; nothing is sent or heard on it until
         * mdns_netif_action() opens it. The predefined ETH_DEF key is enabled
         * by the component itself, so the cable worked and the co-processor's
         * WIFI_CP answered nothing -- measured as no services at all over
         * Wi-Fi on a LAN with a printer and a Mac on it. */
        if (iface && iface != s_mdns_netif) {
            esp_err_t reg = mdns_register_netif(iface);
            if ((reg == ESP_OK || reg == ESP_ERR_INVALID_STATE) &&
                mdns_netif_action(iface, MDNS_EVENT_ENABLE_IP4) == ESP_OK)
                s_mdns_netif = iface;
        }
    }
    bool ready = s_mdns_ready;
    xSemaphoreGive(s_mdns_lock);
    return ready;
}

/* THE FIRST IPv4 ADDRESS, NOT THE FIRST ADDRESS. A responder that has both
 * answers with its AAAA as well, and the list is not ordered by family. */
static const esp_ip4_addr_t *first_v4(const mdns_ip_addr_t *a)
{
    for (; a; a = a->next)
        if (a->addr.type == IPADDR_TYPE_V4) return &a->addr.u_addr.ip4;
    return NULL;
}

static void browse_services(netscan_snapshot_t *d, const net_status_t *net, netscan_job_t job)
{
    if (!mdns_ready()) {
        if (job == NETSCAN_MDNS) set_error(d, NETSCAN_ERROR_MDNS);
        return;
    }
    esp_netif_t *active = active_netif(net);
    netscan_snapshot_t *lan = &s_results[NETSCAN_SCAN];
    static const struct { const char *type, *proto; } types[] = {
        {"_http", "_tcp"}, {"_https", "_tcp"}, {"_ssh", "_tcp"},
        {"_ipp", "_tcp"}, {"_printer", "_tcp"}, {"_smb", "_tcp"},
        {"_airplay", "_tcp"}, {"_workstation", "_tcp"},
    };
    lock(); d->total += sizeof types / sizeof types[0]; unlock();
    /* One host answers for several types, so the last A lookup is kept. */
    char asked[64] = "";
    esp_ip4_addr_t asked_addr = {0};
    uint32_t started = now_ms();
    for (unsigned i = 0; i < sizeof types / sizeof types[0] && same_network(net, job); ++i) {
        if (job == NETSCAN_SCAN && now_ms() - started >= 12000) break;
        mdns_result_t *results = NULL;
        size_t limit = job == NETSCAN_SCAN ? NETSCAN_HOST_MAX : 12;
        if (mdns_query_ptr(types[i].type, types[i].proto, 1200, limit, &results) == ESP_OK) {
            for (mdns_result_t *r = results; r && same_network(net, job); r = r->next) {
                if (job == NETSCAN_SCAN && now_ms() - started >= 12000) break;
                if (r->esp_netif && r->esp_netif != active) continue;
                const esp_ip4_addr_t *v4 = first_v4(r->addr);
                /* NO ADDRESS IN THE ANSWER IS NOT NO ADDRESS. A responder may
                 * leave its A record out of the additional section -- measured
                 * with a Brother printer, whose three services all came back
                 * with a hostname and nothing else -- so ask for it by name. */
                if (!v4 && r->hostname) {
                    if (strcmp(asked, r->hostname) != 0) {
                        snprintf(asked, sizeof asked, "%s", r->hostname);
                        asked_addr.addr = 0;
                        mdns_query_a(r->hostname, 1000, &asked_addr);
                    }
                    if (asked_addr.addr != 0) v4 = &asked_addr;
                }
                if (v4 && r->hostname) {
                    uint32_t addr = v4->addr;
                    add_host(lan, addr, NULL, 8);
                    struct in_addr in = {.s_addr = addr};
                    char found_ip[16];
                    inet_ntop(AF_INET, &in, found_ip, sizeof found_ip);
                    lock();
                    for (unsigned h = 0; h < lan->host_count; ++h)
                        if (strcmp(lan->hosts[h].ip, found_ip) == 0) {
                            if (!lan->hosts[h].name[0])
                                snprintf(lan->hosts[h].name, sizeof lan->hosts[h].name,
                                         "%s.local", r->hostname);
                            break;
                        }
                    unlock();
                }
                lock();
                if (job == NETSCAN_MDNS && d->service_count < NETSCAN_SERVICE_MAX) {
                    netscan_service_t *v = &d->services[d->service_count++];
                    snprintf(v->type, sizeof v->type, "%s.%s", types[i].type, types[i].proto);
                    snprintf(v->instance, sizeof v->instance, "%s", r->instance_name ? r->instance_name : "");
                    snprintf(v->host, sizeof v->host, "%s", r->hostname ? r->hostname : "");
                    v->port = r->port;
                    v->ip[0] = '\0';
                    if (v4) snprintf(v->ip, sizeof v->ip, IPSTR, IP2STR(v4));
                }
                unlock();
            }
            mdns_query_results_free(results);
        }
        lock(); ++d->progress; unlock();
    }
}

static esp_err_t set_active_dns(void *arg)
{
    const char *address = arg;
    ip_addr_t server;
    if (!ipaddr_aton(address, &server)) return ESP_ERR_INVALID_ARG;
    dns_setserver(0, &server);
    return ESP_OK;
}

static bool resolve_target(const char *name, struct in_addr *out,
                           const net_status_t *net, netscan_job_t job)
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
    /* DHCP's DNS is per netif, but lwIP's resolver is global. Ethernet and
     * hosted Wi-Fi can both have an address, so restore the active link's DNS
     * before every lookup. A transient timeout gets two bounded retries. */
    xSemaphoreTake(s_dns_lock, portMAX_DELAY);
    struct addrinfo hints = {.ai_family = AF_INET, .ai_socktype = SOCK_STREAM};
    for (unsigned attempt = 0; attempt < 3 && same_network(net, job); ++attempt) {
        net_status_t current;
        svc_net_get(&current);
        if (current.dns[0] && strcmp(current.dns, "0.0.0.0") != 0)
            esp_netif_tcpip_exec(set_active_dns, current.dns);
        struct addrinfo *result = NULL;
        int err = getaddrinfo(name, NULL, &hints, &result);
        if (err == 0 && result) {
            *out = ((struct sockaddr_in *)result->ai_addr)->sin_addr;
            freeaddrinfo(result);
            xSemaphoreGive(s_dns_lock);
            return true;
        }
        if (result) freeaddrinfo(result);
        if (attempt < 2) vTaskDelay(pdMS_TO_TICKS(350));
    }
    xSemaphoreGive(s_dns_lock);
    return false;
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

/* A dedicated UDP socket avoids changing lwIP's global forward resolver.
 * The router can retain DHCP names even when it is not the advertised DNS. */
static bool reverse_lookup(const char *ip, const char *server, unsigned ifindex,
                           const net_status_t *net, unsigned wait_ms,
                           char *name, size_t capacity)
{
    struct sockaddr_in dst = {.sin_family = AF_INET, .sin_port = htons(53)};
    if (inet_pton(AF_INET, server, &dst.sin_addr) != 1 || !dst.sin_addr.s_addr) return false;
    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock < 0) return false;
    bind_interface(sock, ifindex);
    struct timeval timeout = {.tv_sec = 0, .tv_usec = 50000};
    if (setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout) != 0) {
        close(sock);
        return false;
    }
    uint8_t packet[512];
    uint16_t id = (uint16_t)esp_random();
    size_t size = netscan_ptr_query(ip, id, packet, sizeof packet);
    bool found = false;
    if (size && connect(sock, (struct sockaddr *)&dst, sizeof dst) == 0 &&
        send(sock, packet, size, 0) == (ssize_t)size) {
        uint32_t start = now_ms();
        while (now_ms() - start < wait_ms && same_network(net, NETSCAN_SCAN)) {
            unsigned elapsed = now_ms() - start;
            if (elapsed >= wait_ms) break;
            unsigned remaining = wait_ms - elapsed;
            timeout.tv_usec = (remaining < 50 ? remaining : 50) * 1000;
            if (setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout) != 0) break;
            ssize_t n = recv(sock, packet, sizeof packet, 0);
            if (n < 0) {
                if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) continue;
                break;
            }
            if (n < 12 || packet[0] != (uint8_t)(id >> 8) || packet[1] != (uint8_t)id) continue;
            found = netscan_ptr_answer(packet, (size_t)n, ip, id, name, capacity);
            break;
        }
    }
    close(sock);
    return found;
}

static void name_host(netscan_snapshot_t *d, const net_status_t *net, unsigned ifindex,
                      const char *ip)
{
    lock();
    bool needed = false;
    for (unsigned i = 0; i < d->host_count; ++i)
        if (!strcmp(d->hosts[i].ip, ip)) needed = !d->hosts[i].name[0];
    unlock();
    if (!needed || !same_network(net, NETSCAN_SCAN)) return;
    /* Resolve immediately after discovery, so names arrive throughout the
     * sweep. A full 128-host list adds at most about 16 seconds of DNS waits. */
    char name[64] = "";
    bool fallback = net->dns[0] && strcmp(net->dns, "0.0.0.0") && strcmp(net->dns, net->gw);
    unsigned wait = fallback ? 62 : 125;
    bool found = reverse_lookup(ip, net->gw, ifindex, net, wait, name, sizeof name);
    if (!found && fallback && same_network(net, NETSCAN_SCAN))
        reverse_lookup(ip, net->dns, ifindex, net, wait, name, sizeof name);
    if (!name[0] || !same_network(net, NETSCAN_SCAN)) return;
    lock();
    for (unsigned i = 0; i < d->host_count; ++i)
        if (!strcmp(d->hosts[i].ip, ip) && !d->hosts[i].name[0])
            snprintf(d->hosts[i].name, sizeof d->hosts[i].name, "%s", name);
    unlock();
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

static void ping_discovered(netscan_snapshot_t *d, const net_status_t *net, unsigned ifindex)
{
    int sock = socket(AF_INET, SOCK_RAW, IPPROTO_ICMP);
    if (sock < 0) return; /* ARP discoveries remain useful without ICMP */
    bind_interface(sock, ifindex);
    struct timeval timeout = {.tv_sec = 0, .tv_usec = 160000};
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout);
    lock();
    unsigned count = d->host_count;
    d->total += count;
    unlock();
    uint16_t id = (uint16_t)(now_ms() & 0xffffu);
    for (unsigned i = 0; i < count && same_network(net, NETSCAN_SCAN); ++i) {
        char ip[16];
        bool self;
        lock();
        snprintf(ip, sizeof ip, "%s", d->hosts[i].ip);
        self = d->hosts[i].is_self;
        unlock();
        if (self) { lock(); ++d->progress; unlock(); continue; }
        struct in_addr target;
        if (inet_pton(AF_INET, ip, &target) == 1) {
            char from[16] = "";
            int16_t ms = -1;
            if (echo_probe(sock, target, id, (uint16_t)(i + 1), 64, from, &ms) == 0) {
                lock();
                d->hosts[i].evidence |= 2;
                d->hosts[i].rtt_ms = ms;
                d->hosts[i].has_rtt = true;
                unlock();
            }
        }
        lock(); ++d->progress; unlock();
    }
    close(sock);
}

static void run_echo(netscan_snapshot_t *d, const net_status_t *net, unsigned ifindex,
                     struct in_addr target, bool route)
{
    int sock = socket(AF_INET, SOCK_RAW, IPPROTO_ICMP);
    if (sock < 0) { set_error(d, NETSCAN_ERROR_ICMP); return; }
    bind_interface(sock, ifindex);
    struct timeval timeout = {.tv_sec = 0, .tv_usec = 800000};
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout);
    uint16_t id = (uint16_t)(now_ms() & 0xffffu);
    unsigned limit = route ? NETSCAN_HOP_MAX : 16;
    lock(); d->total = limit; unlock();
    for (unsigned i = 0; i < limit && same_network(net, route ? NETSCAN_ROUTE : NETSCAN_PING); ++i) {
        char from[16] = "";
        int16_t ms = -1;
        int kind = echo_probe(sock, target, id, (uint16_t)(i + 1), route ? (int)(i + 1) : 64,
                              from, &ms);
        lock();
        ++d->sent;
        if (kind == 0) ++d->received;
        if (route) {
            unsigned j = d->hop_count++;
            snprintf(d->hops[j].ip, sizeof d->hops[j].ip, "%s", from);
            d->hops[j].rtt_ms = ms;
        } else d->ping_ms[d->ping_count++] = ms;
        d->progress = i + 1;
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

static void run_ports(netscan_snapshot_t *d, const net_status_t *net, unsigned ifindex,
                      struct in_addr target)
{
    static const uint16_t ports[] = {22, 53, 80, 443, 445, 631, 3389, 8080};
    lock(); d->total = sizeof ports / sizeof ports[0]; unlock();
    for (unsigned i = 0; i < sizeof ports / sizeof ports[0] && same_network(net, NETSCAN_PORTS); ++i) {
        netscan_port_state_t state = test_port(target, ifindex, ports[i]);
        lock();
        d->ports[i] = (netscan_port_t){.port = ports[i], .state = state};
        d->port_count = d->progress = i + 1;
        unlock();
    }
}

static void worker(void *arg)
{
    netscan_job_t job = (netscan_job_t)(intptr_t)arg;
    netscan_snapshot_t *d = &s_results[job];
    net_status_t net;
    svc_net_get(&net);
    esp_netif_t *iface = active_netif(&net);
    int index = iface ? esp_netif_get_netif_impl_index(iface) : 0;
    lock();
    char target[sizeof d->target];
    snprintf(target, sizeof target, "%s", d->target);
    unlock();
    if (!net.connected || index <= 0) set_error(d, NETSCAN_ERROR_INTERFACE);
    else if (esp_netif_get_default_netif() != iface &&
             esp_netif_set_default_netif(iface) != ESP_OK)
        set_error(d, NETSCAN_ERROR_INTERFACE);
    else if (job == NETSCAN_SCAN) {
        scan_lan(d, &net, (unsigned)index);
        if (same_network(&net, job)) ping_discovered(d, &net, (unsigned)index);
        if (same_network(&net, job)) browse_services(d, &net, job);
    }
    else if (job == NETSCAN_MDNS) browse_services(d, &net, job);
    else {
        struct in_addr ip;
        lock(); d->resolving = true; unlock();
        bool resolved = resolve_target(target, &ip, &net, job);
        lock(); d->resolving = false; unlock();
        if (!resolved) set_error(d, NETSCAN_ERROR_RESOLVE);
        else {
            lock(); inet_ntop(AF_INET, &ip, d->resolved, sizeof d->resolved); unlock();
            if (job == NETSCAN_PING) run_echo(d, &net, (unsigned)index, ip, false);
            else if (job == NETSCAN_ROUTE) run_echo(d, &net, (unsigned)index, ip, true);
            else if (job == NETSCAN_PORTS) run_ports(d, &net, (unsigned)index, ip);
        }
    }
    lock(); d->busy = false; unlock();
    vTaskDeleteWithCaps(NULL);
}

bool svc_netscan_start(netscan_job_t job, const char *target)
{
    if (job < NETSCAN_SCAN || job > NETSCAN_PORTS) return false;
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    if (!s_mdns_lock) s_mdns_lock = xSemaphoreCreateMutex();
    if (!s_dns_lock) s_dns_lock = xSemaphoreCreateMutex();
    if (!s_lock || !s_mdns_lock || !s_dns_lock) return false;
    net_status_t net;
    svc_net_get(&net);
    if (!net.connected) return false;
    lock();
    netscan_snapshot_t *d = &s_results[job];
    if (d->busy) { unlock(); return false; }
    /* Each operation has its own results, cancellation and worker. */
    memset(d, 0, sizeof *d);
    d->job = job;
    d->busy = true;
    snprintf(d->target, sizeof d->target, "%s", target ? target : "");
    s_cancel[job] = false;
    unlock();
    /* All five jobs may overlap. Their 8 KB stacks live in PSRAM so a scan
     * cannot consume the internal DMA reserve while a diagnostic is opened. */
    if (xTaskCreateWithCaps(worker, "netscan", 8192, (void *)(intptr_t)job, 3,
                            NULL, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        lock(); d->busy = false; d->error = NETSCAN_ERROR_RESOURCE; unlock();
        return false;
    }
    return true;
}

void svc_netscan_cancel(netscan_job_t job)
{
    if (job >= NETSCAN_SCAN && job <= NETSCAN_PORTS) s_cancel[job] = true;
}

void svc_netscan_snapshot(netscan_job_t job, netscan_snapshot_t *out)
{
    if (!out) return;
    if (job < NETSCAN_SCAN || job > NETSCAN_PORTS || !s_lock) {
        memset(out, 0, sizeof *out); return;
    }
    lock(); memcpy(out, &s_results[job], sizeof *out); unlock();
}

uint32_t svc_netscan_busy_mask(void)
{
    if (!s_lock) return 0;
    uint32_t mask = 0;
    lock();
    for (int job = NETSCAN_SCAN; job <= NETSCAN_PORTS; ++job)
        if (s_results[job].busy) mask |= 1u << job;
    unlock();
    return mask;
}
