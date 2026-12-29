/* IPv4 LAN tools. Every socket and blocking query lives on the worker. */
#include "svc_netscan.h"
#include "dns_ptr.h"
#include "discovery_wire.h"
#include "esp_http_client.h"
#include <stdlib.h>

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
#include "esp_mac.h"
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

static void lock(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
}
static void unlock(void)
{
    xSemaphoreGive(s_lock);
}
static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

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
           strcmp(now.ip, started->ip) == 0 && strcmp(now.netmask, started->netmask) == 0 &&
           strcmp(now.gw, started->gw) == 0;
}

static void add_host(netscan_snapshot_t *d, uint32_t addr, const uint8_t *mac, uint8_t evidence)
{
    struct in_addr in = {.s_addr = addr};
    char ip[16];
    inet_ntop(AF_INET, &in, ip, sizeof ip);
    lock();
    unsigned i = 0;
    while (i < d->host_count && strcmp(d->hosts[i].ip, ip) != 0) {
        ++i;
    }
    if (i == d->host_count) {
        if (i == NETSCAN_HOST_MAX) {
            unlock();
            return;
        }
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
        if (!(mac[0] & 0x02)) {
            vendor_db_oui(mac, h->vendor, sizeof h->vendor);
        }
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
    if (!iface) {
        return ESP_ERR_NOT_FOUND;
    }
    if (c->request) {
        return etharp_request(iface, &c->target) == ERR_OK ? ESP_OK : ESP_FAIL;
    }
    for (size_t i = 0; i < ARP_TABLE_SIZE; ++i) {
        ip4_addr_t *ip = NULL;
        struct netif *owner = NULL;
        struct eth_addr *mac = NULL;
        if (!etharp_get_entry(i, &ip, &owner, &mac) || owner != iface) {
            continue;
        }
        if (ip->addr != c->target.addr) {
            continue;
        }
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
    for (esp_netif_t *iface = esp_netif_next_unsafe(NULL); iface; iface = esp_netif_next_unsafe(iface)) {
        esp_netif_ip_info_t info;
        if (esp_netif_get_ip_info(iface, &info) == ESP_OK && info.ip.addr == match->address) {
            match->found = iface;
            break;
        }
    }
    return ESP_OK;
}

static esp_netif_t *active_netif(const net_status_t *net)
{
    struct in_addr wanted;
    if (inet_pton(AF_INET, net->ip, &wanted) != 1) {
        return NULL;
    }
    netif_match_t match = {.address = wanted.s_addr};
    if (esp_netif_tcpip_exec(find_active_netif, &match) != ESP_OK) {
        return NULL;
    }
    return match.found;
}

static void name_host(netscan_snapshot_t *d, const net_status_t *net, unsigned ifindex, const char *ip);

static void scan_lan(netscan_snapshot_t *d, const net_status_t *net, unsigned ifindex)
{
    struct in_addr self;
    struct in_addr mask;
    if (inet_pton(AF_INET, net->ip, &self) != 1 || inet_pton(AF_INET, net->netmask, &mask) != 1) {
        set_error(d, NETSCAN_ERROR_ADDRESS);
        return;
    }
    const uint32_t ip = ntohl(self.s_addr);
    const uint32_t m = ntohl(mask.s_addr);
    const uint32_t base = ip & m;
    const uint32_t broadcast = base | ~m;
    if (broadcast <= base + 1) {
        return;
    }
    /* Scan at most the /24 containing us on a larger LAN. Never send a
     * surprising thousands-of-addresses sweep because DHCP supplied /16. */
    uint32_t first = base + 1;
    uint32_t last = broadcast - 1;
    if (last - first + 1 > 254) {
        first = (ip & 0xffffff00u) + 1;
        last = first + 253;
        if (first < base + 1) {
            first = base + 1;
        }
        if (last >= broadcast) {
            last = broadcast - 1;
        }
    }
    lock();
    snprintf(d->network, sizeof d->network, "%u.%u.%u.%u%s", (unsigned)(first >> 24),
        (unsigned)((first >> 16) & 255), (unsigned)((first >> 8) & 255), (unsigned)(first & 255),
        (broadcast - base > 256) ? " (partial /24)" : "");
    d->total = last - first + 1;
    unlock();
    add_host(d, self.s_addr, NULL, 0);
    lock();
    for (unsigned i = 0; i < d->host_count; ++i) {
        if (strcmp(d->hosts[i].ip, net->ip) == 0) {
            d->hosts[i].is_self = true;
        }
    }
    unlock();
    name_host(d, net, ifindex, net->ip);
    for (uint32_t addr = first; addr <= last && same_network(net, NETSCAN_SCAN); ++addr) {
        if (addr == ip) {
            continue;
        }
        arp_ctx_t c = {.ifindex = (uint8_t)ifindex, .target.addr = htonl(addr), .request = true};
        if (esp_netif_tcpip_exec(arp_in_tcpip, &c) == ESP_OK) {
            vTaskDelay(pdMS_TO_TICKS(65));
            c.request = false;
            if (esp_netif_tcpip_exec(arp_in_tcpip, &c) == ESP_OK && c.found) {
                add_host(d, c.target.addr, c.mac, 1);
                struct in_addr found = {.s_addr = c.target.addr};
                char found_ip[16];
                inet_ntop(AF_INET, &found, found_ip, sizeof found_ip);
                lock();
                for (unsigned i = 0; i < d->host_count; ++i) {
                    if (!strcmp(d->hosts[i].ip, found_ip)) {
                        d->hosts[i].is_gateway = net->gw[0] && !strcmp(found_ip, net->gw);
                    }
                }
                unlock();
                name_host(d, net, ifindex, found_ip);
            }
        }
        lock();
        d->progress = addr - first + 1;
        unlock();
    }
    lock();
    for (unsigned i = 0; i < d->host_count; ++i) {
        if (net->gw[0] && strcmp(d->hosts[i].ip, net->gw) == 0) {
            d->hosts[i].is_gateway = true;
        }
    }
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
                mdns_netif_action(iface, MDNS_EVENT_ENABLE_IP4) == ESP_OK) {
                s_mdns_netif = iface;
            }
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
    for (; a; a = a->next) {
        if (a->addr.type == IPADDR_TYPE_V4) {
            return &a->addr.u_addr.ip4;
        }
    }
    return NULL;
}

/* A fresh catalogue can be reused by overlapping LAN/Services requests. Its
 * lock owns queries, not the result/UI lock. Services never writes LAN state. */
static SemaphoreHandle_t s_discovery_lock;
static EXT_RAM_BSS_ATTR netscan_snapshot_t s_catalog;
static net_status_t s_catalog_net;
static uint32_t s_catalog_at;
static bool s_catalog_complete;

static void bind_interface(int sock, unsigned index);

static bool local_address(const net_status_t *net, const char *ip)
{
    struct in_addr self;
    struct in_addr mask;
    struct in_addr peer;
    return inet_pton(AF_INET, net->ip, &self) == 1 && inet_pton(AF_INET, net->netmask, &mask) == 1 &&
           inet_pton(AF_INET, ip, &peer) == 1 && (self.s_addr & mask.s_addr) == (peer.s_addr & mask.s_addr) &&
           peer.s_addr != (self.s_addr & mask.s_addr) &&
           peer.s_addr != ((self.s_addr & mask.s_addr) | ~mask.s_addr);
}

static int discovery_socket(const net_status_t *net, unsigned index)
{
    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock < 0) {
        return -1;
    }
    bind_interface(sock, index);
    struct sockaddr_in src = {.sin_family = AF_INET};
    inet_pton(AF_INET, net->ip, &src.sin_addr);
    struct timeval timeout = {.tv_usec = 50000};
    unsigned char ttl = 255;
    if (bind(sock, (struct sockaddr *)&src, sizeof src) != 0 ||
        setsockopt(sock, IPPROTO_IP, IP_MULTICAST_IF, &src.sin_addr, sizeof src.sin_addr) != 0 ||
        setsockopt(sock, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof ttl) != 0 ||
        setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout) != 0) {
        close(sock);
        return -1;
    }
    return sock;
}

static void apply_catalog(netscan_snapshot_t *d)
{
    for (unsigned i = 0; i < s_catalog.host_count; ++i) {
        netscan_host_t *src = &s_catalog.hosts[i];
        struct in_addr addr;
        if (inet_pton(AF_INET, src->ip, &addr) != 1) {
            continue;
        }
        add_host(d, addr.s_addr, NULL, src->evidence);
        lock();
        for (unsigned h = 0; h < d->host_count; ++h) {
            netscan_host_t *dst = &d->hosts[h];
            if (strcmp(dst->ip, src->ip) != 0) {
                continue;
            }
            netscan_set_name(dst, src->name, src->name_source);
            if (src->friendly[0]) {
                strcpy(dst->friendly, src->friendly);
                strcpy(dst->manufacturer, src->manufacturer);
                strcpy(dst->model, src->model);
            }
            break;
        }
        unlock();
    }
    lock();
    for (unsigned i = 0; i < s_catalog.service_count; ++i) {
        netscan_merge_service(d, &s_catalog.services[i]);
    }
    d->services_truncated |= s_catalog.services_truncated;
    if (d->job == NETSCAN_MDNS) {
        d->error = s_catalog.error;
    }
    unlock();
}

static void catalogue_host(const char *ip, const char *hostname, netscan_name_source_t source,
    uint8_t evidence, const netdisc_device_t *device)
{
    struct in_addr addr;
    if (inet_pton(AF_INET, ip, &addr) != 1) {
        return;
    }
    add_host(&s_catalog, addr.s_addr, NULL, evidence);
    lock();
    for (unsigned h = 0; h < s_catalog.host_count; ++h) {
        netscan_host_t *dst = &s_catalog.hosts[h];
        if (strcmp(dst->ip, ip) != 0) {
            continue;
        }
        netscan_set_name(dst, hostname, source);
        if (device) {
            strcpy(dst->friendly, device->friendly);
            strcpy(dst->manufacturer, device->manufacturer);
            strcpy(dst->model, device->model);
        }
        break;
    }
    unlock();
}

static unsigned enumerate_types(
    const net_status_t *net, netscan_job_t job, unsigned index, netdisc_type_t types[NETDISC_TYPE_MAX])
{
    int sock = discovery_socket(net, index);
    if (sock < 0) {
        return 0;
    }
    struct sockaddr_in dst = {.sin_family = AF_INET, .sin_port = htons(5353)};
    inet_pton(AF_INET, "224.0.0.251", &dst.sin_addr);
    uint8_t packet[1500];
    uint16_t id = (uint16_t)esp_random();
    size_t n = netdisc_types_query(id, packet, sizeof packet);
    unsigned count = 0;
    /* Ephemeral source port requests RFC 6762 legacy unicast replies. This
     * avoids a second multicast listener and the library's type-PTR mapping. */
    if (sendto(sock, packet, n, 0, (struct sockaddr *)&dst, sizeof dst) == (ssize_t)n) {
        uint32_t start = now_ms();
        while (now_ms() - start < 1000 && same_network(net, job)) {
            struct sockaddr_in from = {0};
            socklen_t len = sizeof from;
            ssize_t got = recvfrom(sock, packet, sizeof packet, 0, (struct sockaddr *)&from, &len);
            char ip[16];
            inet_ntop(AF_INET, &from.sin_addr, ip, sizeof ip);
            if (got > 0 && from.sin_port == htons(5353) && local_address(net, ip)) {
                count = netdisc_types_answer(packet, (size_t)got, id, types, count, NETDISC_TYPE_MAX);
            }
        }
    }
    close(sock);
    return count;
}

typedef struct {
    char host[64];
    esp_ip4_addr_t addr;
} address_cache_t;
/* The first IPv4 address of a host, asked for once per scan and kept in the
 * cache; NULL when it has none, or the time is up. */
static const esp_ip4_addr_t *host_v4(
    const char *host, esp_netif_t *active, uint32_t started, address_cache_t cache[32], unsigned *cache_count)
{
    if (now_ms() - started >= 11000) {
        return NULL;
    }
    unsigned c = 0;
    while (c < *cache_count && strcmp(cache[c].host, host) != 0) {
        ++c;
    }
    if (c == *cache_count && c < 32) {
        snprintf(cache[c].host, sizeof cache[c].host, "%s", host);
        cache[c].addr.addr = 0;
        unsigned remaining = 12000 - (now_ms() - started);
        mdns_result_t *addresses = NULL;
        mdns_query(host, NULL, NULL, MDNS_TYPE_A, remaining < 700 ? remaining : 700, 8, &addresses);
        for (mdns_result_t *a = addresses; a; a = a->next) {
            if (a->esp_netif && a->esp_netif != active) {
                continue;
            }
            const esp_ip4_addr_t *ip = first_v4(a->addr);
            if (ip) {
                cache[c].addr = *ip;
                break;
            }
        }
        mdns_query_results_free(addresses);
        ++*cache_count;
    }
    return c < *cache_count && cache[c].addr.addr ? &cache[c].addr : NULL;
}
/* One mDNS answer into the catalogue; a host with an address outside the
 * network is left out. */
static void mdns_record(
    const mdns_result_t *r, const netdisc_type_t *type, const net_status_t *net, const esp_ip4_addr_t *v4)
{
    netscan_service_t service = {.source = NETSCAN_SERVICE_MDNS};
    snprintf(service.type, sizeof service.type, "%s.%s", type->service, type->proto);
    snprintf(service.instance, sizeof service.instance, "%s", r->instance_name ? r->instance_name : "");
    snprintf(service.host, sizeof service.host, "%s", r->hostname ? r->hostname : "");
    service.port = r->port;
    if (v4) {
        snprintf(service.ip, sizeof service.ip, IPSTR, IP2STR(v4));
        if (!local_address(net, service.ip)) {
            return;
        }
        char name[64];
        int n = snprintf(name, sizeof name, "%s.local", r->hostname ? r->hostname : "");
        catalogue_host(
            service.ip, r->hostname && n < (int)sizeof name ? name : "", NETSCAN_NAME_MDNS, 8, NULL);
    }
    lock();
    netscan_merge_service(&s_catalog, &service);
    unlock();
}
static void collect_mdns(mdns_result_t *results, const netdisc_type_t *type, netscan_snapshot_t *d,
    const net_status_t *net, esp_netif_t *active, uint32_t started, address_cache_t cache[32],
    unsigned *cache_count)
{
    for (mdns_result_t *r = results; r && same_network(net, d->job); r = r->next) {
        if (r->esp_netif && r->esp_netif != active) {
            continue;
        }
        const esp_ip4_addr_t *v4 = first_v4(r->addr);
        if (!v4 && r->hostname) {
            v4 = host_v4(r->hostname, active, started, cache, cache_count);
        }
        mdns_record(r, type, net, v4);
    }
    apply_catalog(d);
}

/* Service types worth asking for even when nobody listed them. */
static unsigned types_fallback(netdisc_type_t *types, unsigned count)
{
    static const char *fallback[] = {"_http", "_https", "_ssh", "_ipp", "_printer", "_smb", "_airplay",
        "_workstation", "_ipps", "_raop", "_googlecast", "_hap", "_spotify-connect", "_nfs", "_sftp-ssh"};
    for (unsigned f = 0; f < sizeof fallback / sizeof fallback[0] && count < NETDISC_TYPE_MAX; ++f) {
        bool present = false;
        for (unsigned i = 0; i < count; ++i) {
            if (!strcmp(types[i].service, fallback[f]) && !strcmp(types[i].proto, "_tcp")) {
                present = true;
            }
        }
        if (!present) {
            snprintf(types[count].service, sizeof types[count].service, "%s", fallback[f]);
            strcpy(types[count++].proto, "_tcp");
        }
    }
    return count;
}
static void services_truncated(void)
{
    lock();
    s_catalog.services_truncated = true;
    unlock();
}
typedef struct {
    netscan_snapshot_t *d;
    const net_status_t *net;
    esp_netif_t *active;
    netdisc_type_t types[NETDISC_TYPE_MAX];
    unsigned count;
    unsigned next;
    uint32_t start;
    address_cache_t cache[32];
    unsigned cache_count;
} mdns_run_t;
typedef struct {
    mdns_search_once_t *search;
    unsigned type;
} mdns_slot_t;
static bool mdns_more(const mdns_run_t *m)
{
    return m->next < m->count && same_network(m->net, m->d->job) && now_ms() - m->start < 10800;
}
/* One of the three searches that run at once: started when free, collected
 * when done. True while it runs. */
static bool mdns_slot_step(mdns_run_t *m, mdns_slot_t *slot)
{
    if (!slot->search && mdns_more(m)) {
        slot->type = m->next++;
        const netdisc_type_t *t = &m->types[slot->type];
        slot->search = mdns_query_async_new(NULL, t->service, t->proto, MDNS_TYPE_PTR, 1200, 32, NULL);
        if (!slot->search) {
            set_error(&s_catalog, NETSCAN_ERROR_RESOURCE);
        }
    }
    if (!slot->search) {
        return false;
    }
    mdns_result_t *results = NULL;
    uint8_t result_count = 0;
    if (!mdns_query_async_get_results(slot->search, 20, &results, &result_count)) {
        return true;
    }
    if (result_count == 32) {
        services_truncated();
    }
    if (same_network(m->net, m->d->job) && now_ms() - m->start < 12000) {
        collect_mdns(
            results, &m->types[slot->type], m->d, m->net, m->active, m->start, m->cache, &m->cache_count);
    }
    /* get_results marks completion; retry a pending SEARCH_END race before
     * freeing results that are still owned by the search. */
    while (mdns_query_async_delete(slot->search) == ESP_ERR_INVALID_STATE) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    mdns_query_results_free(results);
    slot->search = NULL;
    return true;
}
static void discover_mdns(netscan_snapshot_t *d, const net_status_t *net, unsigned index)
{
    if (!mdns_ready()) {
        set_error(&s_catalog, NETSCAN_ERROR_MDNS);
        return; /* SSDP remains available independently. */
    }
    mdns_run_t m;
    memset(&m, 0, sizeof m);
    m.d = d;
    m.net = net;
    m.active = active_netif(net);
    m.count = enumerate_types(net, d->job, index, m.types);
    if (m.count == NETDISC_TYPE_MAX) {
        services_truncated();
    }
    m.count = types_fallback(m.types, m.count);
    m.start = now_ms();
    mdns_slot_t slots[3] = {0};
    bool running;
    do {
        running = false;
        for (unsigned i = 0; i < 3; ++i) {
            running |= mdns_slot_step(&m, &slots[i]);
        }
    } while (running || mdns_more(&m));
    if (m.next < m.count || now_ms() - m.start >= 12000) {
        services_truncated();
    }
}

static void description(
    const netdisc_ssdp_t *reply, const char *ip, netdisc_device_t *device, uint16_t *port, unsigned index)
{
    if (!netdisc_description_url(reply->location, ip, port)) {
        return;
    }
    struct ifreq iface = {0};
    if (!if_indextoname(index, iface.ifr_name)) {
        return;
    }
    esp_http_client_config_t cfg = {.url = reply->location,
        .if_name = &iface,
        .timeout_ms = 500,
        .disable_auto_redirect = true,
        .buffer_size = 1024};
    esp_http_client_handle_t http = esp_http_client_init(&cfg);
    if (!http) {
        return;
    }
    char *xml = heap_caps_malloc(NETDISC_XML_MAX + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (xml && esp_http_client_open(http, 0) == ESP_OK) {
        int announced = esp_http_client_fetch_headers(http);
        if (esp_http_client_get_status_code(http) == 200 && announced <= NETDISC_XML_MAX) {
            size_t used = 0;
            uint32_t start = now_ms();
            while (used <= NETDISC_XML_MAX && now_ms() - start < 700) {
                int got = esp_http_client_read(http, xml + used, NETDISC_XML_MAX + 1 - used);
                if (got < 0) {
                    break;
                }
                if (!got) {
                    if (used <= NETDISC_XML_MAX && esp_http_client_is_complete_data_received(http)) {
                        netdisc_device_xml(xml, used, device);
                    }
                    break;
                }
                used += (unsigned)got;
            }
        }
        esp_http_client_close(http);
    }
    free(xml);
    esp_http_client_cleanup(http);
}

static void discover_ssdp(netscan_snapshot_t *d, const net_status_t *net, unsigned index)
{
    int sock = discovery_socket(net, index);
    if (sock < 0) {
        return;
    }
    struct sockaddr_in dst = {.sin_family = AF_INET, .sin_port = htons(1900)};
    inet_pton(AF_INET, "239.255.255.250", &dst.sin_addr);
    static const char query[] =
        "M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\nMAN: \"ssdp:discover\"\r\nMX: 1\r\nST: "
        "ssdp:all\r\n\r\n";
    /* Store announcements before HTTP fetches, so slow descriptions cannot
     * hide other replies. Bounded PSRAM storage, deduplicated by USN. */
    typedef struct {
        netdisc_ssdp_t reply;
        char ip[16];
    } announcement_t;
    announcement_t *items = heap_caps_calloc(16, sizeof *items, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!items) {
        close(sock);
        return;
    }
    unsigned count = 0;
    bool limited = false;
    uint32_t start = now_ms();
    sendto(sock, query, sizeof query - 1, 0, (struct sockaddr *)&dst, sizeof dst);
    while (now_ms() - start < 1500 && same_network(net, d->job)) {
        char packet[2048];
        struct sockaddr_in from = {0};
        socklen_t len = sizeof from;
        ssize_t n = recvfrom(sock, packet, sizeof packet, 0, (struct sockaddr *)&from, &len);
        if (n <= 0) {
            continue;
        }
        char ip[16];
        inet_ntop(AF_INET, &from.sin_addr, ip, sizeof ip);
        netdisc_ssdp_t reply;
        if (!local_address(net, ip) || !netdisc_ssdp_answer(packet, (size_t)n, &reply)) {
            continue;
        }
        unsigned i = 0;
        while (i < count && strcmp(items[i].reply.usn, reply.usn) != 0) {
            ++i;
        }
        if (i == count) {
            if (count < 16) {
                items[count].reply = reply;
                strcpy(items[count++].ip, ip);
            } else {
                limited = true;
            }
        }
    }
    close(sock);
    struct {
        char url[256];
        netdisc_device_t device;
    } cached[8];
    unsigned cached_count = 0;
    for (unsigned i = 0; i < count && same_network(net, d->job); ++i) {
        netdisc_ssdp_t *r = &items[i].reply;
        netdisc_device_t device = {0};
        uint16_t port = 0;
        bool valid_url = netdisc_description_url(r->location, items[i].ip, &port);
        unsigned c = 0;
        while (c < cached_count && strcmp(cached[c].url, r->location) != 0) {
            ++c;
        }
        if (valid_url && c == cached_count && cached_count < 8 && now_ms() - start < 4000) {
            description(r, items[i].ip, &device, &port, index);
            strcpy(cached[c].url, r->location);
            cached[cached_count++].device = device;
        } else if (c < cached_count) {
            device = cached[c].device;
        }
        netscan_service_t service = {.source = NETSCAN_SERVICE_SSDP, .port = port};
        snprintf(service.instance, sizeof service.instance, "%s",
            device.friendly[0] ? device.friendly : items[i].ip);
        strcpy(service.host, items[i].ip);
        strcpy(service.ip, items[i].ip);
        strcpy(service.type, r->type);
        strcpy(service.identity, r->usn);
        strcpy(service.manufacturer, device.manufacturer);
        strcpy(service.model, device.model);
        catalogue_host(items[i].ip, "", NETSCAN_NAME_NONE, 32, &device);
        lock();
        netscan_merge_service(&s_catalog, &service);
        unlock();
        apply_catalog(d);
    }
    if (limited) {
        lock();
        s_catalog.services_truncated = true;
        unlock();
    }
    free(items);
}

static void browse_services(netscan_snapshot_t *d, const net_status_t *net, unsigned index)
{
    while (xSemaphoreTake(s_discovery_lock, pdMS_TO_TICKS(50)) != pdTRUE) {
        if (!same_network(net, d->job)) {
            return;
        }
    }
    if (!same_network(net, d->job)) {
        xSemaphoreGive(s_discovery_lock);
        return;
    }
    bool reusable = s_catalog_complete && now_ms() - s_catalog_at < 5000 &&
                    s_catalog_net.backend == net->backend && !strcmp(s_catalog_net.ip, net->ip) &&
                    !strcmp(s_catalog_net.netmask, net->netmask) && !strcmp(s_catalog_net.gw, net->gw);
    if (!reusable) {
        lock();
        memset(&s_catalog, 0, sizeof s_catalog);
        unlock();
        s_catalog_complete = false;
        discover_mdns(d, net, index);
        if (same_network(net, d->job)) {
            discover_ssdp(d, net, index);
        }
        s_catalog_complete = same_network(net, d->job) && s_catalog.error == NETSCAN_ERROR_NONE;
        s_catalog_net = *net;
        s_catalog_at = now_ms();
    }
    if (same_network(net, d->job)) {
        apply_catalog(d);
    }
    xSemaphoreGive(s_discovery_lock);
}

typedef struct {
    netscan_snapshot_t *snapshot;
    net_status_t net;
    unsigned index;
    SemaphoreHandle_t done;
} discovery_request_t;
static void discovery_worker(void *arg)
{
    discovery_request_t *r = arg;
    browse_services(r->snapshot, &r->net, r->index);
    SemaphoreHandle_t done = r->done;
    xSemaphoreGive(done);
    vTaskDeleteWithCaps(NULL);
}

static esp_err_t set_active_dns(void *arg)
{
    const char *address = arg;
    ip_addr_t server;
    if (!ipaddr_aton(address, &server)) {
        return ESP_ERR_INVALID_ARG;
    }
    dns_setserver(0, &server);
    return ESP_OK;
}

static bool resolve_target(const char *name, struct in_addr *out, const net_status_t *net, netscan_job_t job)
{
    if (inet_pton(AF_INET, name, out) == 1) {
        return true;
    }
    const size_t n = strlen(name);
    if (n > 6 && strcmp(name + n - 6, ".local") == 0) {
        if (!mdns_ready()) {
            return false;
        }
        char host[96];
        if (n - 6 >= sizeof host) {
            return false;
        }
        memcpy(host, name, n - 6);
        host[n - 6] = '\0';
        esp_ip4_addr_t addr;
        if (mdns_query_a(host, 2000, &addr) != ESP_OK) {
            return false;
        }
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
        if (current.dns[0] && strcmp(current.dns, "0.0.0.0") != 0) {
            esp_netif_tcpip_exec(set_active_dns, current.dns);
        }
        struct addrinfo *result = NULL;
        int err = getaddrinfo(name, NULL, &hints, &result);
        if (err == 0 && result) {
            *out = ((struct sockaddr_in *)result->ai_addr)->sin_addr;
            freeaddrinfo(result);
            xSemaphoreGive(s_dns_lock);
            return true;
        }
        if (result) {
            freeaddrinfo(result);
        }
        if (attempt < 2) {
            vTaskDelay(pdMS_TO_TICKS(350));
        }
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
    if (!index) {
        return;
    }
    struct ifreq iface = {0};
    if (!if_indextoname(index, iface.ifr_name)) {
        return;
    }
    setsockopt(sock, SOL_SOCKET, SO_BINDTODEVICE, &iface, sizeof iface);
}

/* A dedicated UDP socket avoids changing lwIP's global forward resolver.
 * The router can retain DHCP names even when it is not the advertised DNS. */
static bool reverse_lookup(const char *ip, const char *server, unsigned ifindex, const net_status_t *net,
    unsigned wait_ms, char *name, size_t capacity)
{
    struct sockaddr_in dst = {.sin_family = AF_INET, .sin_port = htons(53)};
    if (inet_pton(AF_INET, server, &dst.sin_addr) != 1 || !dst.sin_addr.s_addr) {
        return false;
    }
    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock < 0) {
        return false;
    }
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
            if (elapsed >= wait_ms) {
                break;
            }
            unsigned remaining = wait_ms - elapsed;
            timeout.tv_usec = (remaining < 50 ? remaining : 50) * 1000;
            if (setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout) != 0) {
                break;
            }
            ssize_t n = recv(sock, packet, sizeof packet, 0);
            if (n < 0) {
                if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
                    continue;
                }
                break;
            }
            if (n < 12 || packet[0] != (uint8_t)(id >> 8) || packet[1] != (uint8_t)id) {
                continue;
            }
            found = netscan_ptr_answer(packet, (size_t)n, ip, id, name, capacity);
            break;
        }
    }
    close(sock);
    return found;
}

static void name_host(netscan_snapshot_t *d, const net_status_t *net, unsigned ifindex, const char *ip)
{
    lock();
    bool needed = false;
    for (unsigned i = 0; i < d->host_count; ++i) {
        if (!strcmp(d->hosts[i].ip, ip)) {
            needed = d->hosts[i].name_source < NETSCAN_NAME_DNS;
        }
    }
    unlock();
    if (!needed || !same_network(net, NETSCAN_SCAN)) {
        return;
    }
    /* Resolve immediately after discovery, so names arrive throughout the
     * sweep. A full 128-host list adds at most about 16 seconds of DNS waits. */
    char name[64] = "";
    bool fallback = net->dns[0] && strcmp(net->dns, "0.0.0.0") != 0 && strcmp(net->dns, net->gw) != 0;
    unsigned wait = fallback ? 62 : 125;
    bool found = reverse_lookup(ip, net->gw, ifindex, net, wait, name, sizeof name);
    if (!found && fallback && same_network(net, NETSCAN_SCAN)) {
        reverse_lookup(ip, net->dns, ifindex, net, wait, name, sizeof name);
    }
    if (!name[0] || !same_network(net, NETSCAN_SCAN)) {
        return;
    }
    lock();
    for (unsigned i = 0; i < d->host_count; ++i) {
        if (!strcmp(d->hosts[i].ip, ip)) {
            netscan_set_name(&d->hosts[i], name, NETSCAN_NAME_DNS);
        }
    }
    unlock();
}

static void name_netbios(netscan_snapshot_t *d, const net_status_t *net, unsigned index)
{
    int sock = discovery_socket(net, index);
    if (sock < 0) {
        return;
    }
    unsigned cursor = 0;
    uint32_t start = now_ms();
    while (same_network(net, NETSCAN_SCAN) && now_ms() - start < 6000) {
        struct {
            char ip[16];
            uint16_t id;
        } pending[8];
        unsigned count = 0;
        lock();
        while (cursor < d->host_count && count < 8) {
            netscan_host_t *h = &d->hosts[cursor++];
            if (h->name[0] || h->is_self) {
                continue;
            }
            strcpy(pending[count].ip, h->ip);
            pending[count].id = (uint16_t)(esp_random() & 0xfff8) + count;
            ++count;
        }
        unlock();
        if (!count) {
            break;
        }
        for (unsigned i = 0; i < count; ++i) {
            uint8_t query[50];
            size_t n = netdisc_nbstat_query(pending[i].id, query, sizeof query);
            struct sockaddr_in dst = {.sin_family = AF_INET, .sin_port = htons(137)};
            inet_pton(AF_INET, pending[i].ip, &dst.sin_addr);
            sendto(sock, query, n, 0, (struct sockaddr *)&dst, sizeof dst);
        }
        uint32_t sent = now_ms();
        while (now_ms() - sent < 350 && same_network(net, NETSCAN_SCAN)) {
            uint8_t packet[1500];
            struct sockaddr_in from = {0};
            socklen_t len = sizeof from;
            ssize_t n = recvfrom(sock, packet, sizeof packet, 0, (struct sockaddr *)&from, &len);
            if (n <= 0 || from.sin_port != htons(137)) {
                continue;
            }
            char ip[16];
            char name[64];
            inet_ntop(AF_INET, &from.sin_addr, ip, sizeof ip);
            for (unsigned i = 0; i < count; ++i) {
                if (strcmp(ip, pending[i].ip) != 0 ||
                    !netdisc_nbstat_answer(packet, (size_t)n, pending[i].id, name, sizeof name)) {
                    continue;
                }
                lock();
                for (unsigned h = 0; h < d->host_count; ++h) {
                    if (!strcmp(d->hosts[h].ip, ip)) {
                        netscan_set_name(&d->hosts[h], name, NETSCAN_NAME_NETBIOS);
                        d->hosts[h].evidence |= 16;
                        break;
                    }
                }
                unlock();
            }
        }
    }
    close(sock);
}

/* Returns 0 for destination, 11 for an intermediate router, 3 for unreachable,
 * or -1 for timeout. Match the quoted original echo in error replies: a busy
 * LAN may deliver unrelated ICMP to the same raw socket. */
static int echo_probe(
    int sock, struct in_addr target, uint16_t id, uint16_t seq, int ttl, char from_ip[16], int16_t *rtt)
{
    echo_t e = {.type = 8, .code = 0, .id = htons(id), .seq = htons(seq)};
    e.checksum = inet_chksum(&e, sizeof e);
    setsockopt(sock, IPPROTO_IP, IP_TTL, &ttl, sizeof ttl);
    struct sockaddr_in dst = {.sin_family = AF_INET, .sin_addr = target};
    int64_t started = esp_timer_get_time();
    if (sendto(sock, &e, sizeof e, 0, (struct sockaddr *)&dst, sizeof dst) < 0) {
        return -1;
    }
    for (;;) {
        uint8_t buf[192];
        struct sockaddr_in src;
        socklen_t src_len = sizeof src;
        ssize_t n = recvfrom(sock, buf, sizeof buf, 0, (struct sockaddr *)&src, &src_len);
        if (n < 0 || esp_timer_get_time() - started > 900000) {
            return -1;
        }
        if (n < 28 || (buf[0] >> 4) != 4) {
            continue;
        }
        size_t hdr = (buf[0] & 15u) * 4u;
        if (hdr < 20 || (size_t)n < hdr + 8) {
            continue;
        }
        const uint8_t *icmp = buf + hdr;
        int kind = icmp[0];
        if (kind == 0) {
            const echo_t *reply = (const echo_t *)icmp;
            if (reply->id != htons(id) || reply->seq != htons(seq)) {
                continue;
            }
        } else if (kind == 11 || kind == 3) {
            const uint8_t *quoted = icmp + 8;
            size_t remain = (size_t)n - hdr - 8;
            if (remain < 28 || (quoted[0] >> 4) != 4) {
                continue;
            }
            size_t qhdr = (quoted[0] & 15u) * 4u;
            if (qhdr < 20 || remain < qhdr + sizeof(echo_t)) {
                continue;
            }
            const echo_t *original = (const echo_t *)(quoted + qhdr);
            if (original->type != 8 || original->id != htons(id) || original->seq != htons(seq)) {
                continue;
            }
        } else {
            continue;
        }
        inet_ntop(AF_INET, &src.sin_addr, from_ip, 16);
        int64_t elapsed = (esp_timer_get_time() - started + 500) / 1000;
        *rtt = (int16_t)(elapsed > INT16_MAX ? INT16_MAX : elapsed);
        return kind;
    }
}

static void ping_discovered(netscan_snapshot_t *d, const net_status_t *net, unsigned ifindex)
{
    int sock = socket(AF_INET, SOCK_RAW, IPPROTO_ICMP);
    if (sock < 0) {
        return; /* ARP discoveries remain useful without ICMP */
    }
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
        if (self) {
            lock();
            ++d->progress;
            unlock();
            continue;
        }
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
        lock();
        ++d->progress;
        unlock();
    }
    close(sock);
}

static void run_echo(
    netscan_snapshot_t *d, const net_status_t *net, unsigned ifindex, struct in_addr target, bool route)
{
    int sock = socket(AF_INET, SOCK_RAW, IPPROTO_ICMP);
    if (sock < 0) {
        set_error(d, NETSCAN_ERROR_ICMP);
        return;
    }
    bind_interface(sock, ifindex);
    struct timeval timeout = {.tv_sec = 0, .tv_usec = 800000};
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout);
    uint16_t id = (uint16_t)(now_ms() & 0xffffu);
    unsigned limit = route ? NETSCAN_HOP_MAX : 16;
    lock();
    d->total = limit;
    unlock();
    for (unsigned i = 0; i < limit && same_network(net, route ? NETSCAN_ROUTE : NETSCAN_PING); ++i) {
        char from[16] = "";
        int16_t ms = -1;
        int kind = echo_probe(sock, target, id, (uint16_t)(i + 1), route ? (int)(i + 1) : 64, from, &ms);
        lock();
        ++d->sent;
        if (kind == 0) {
            ++d->received;
        }
        if (route) {
            unsigned j = d->hop_count++;
            snprintf(d->hops[j].ip, sizeof d->hops[j].ip, "%s", from);
            d->hops[j].rtt_ms = ms;
        } else {
            d->ping_ms[d->ping_count++] = ms;
        }
        d->progress = i + 1;
        unlock();
        if (route && (kind == 0 || kind == 3)) {
            break;
        }
        if (!route) {
            vTaskDelay(pdMS_TO_TICKS(300));
        }
    }
    close(sock);
}

static netscan_port_state_t test_port(struct in_addr ip, unsigned ifindex, uint16_t port)
{
    int sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (sock < 0) {
        return NETSCAN_PORT_UNKNOWN;
    }
    bind_interface(sock, ifindex);
    fcntl(sock, F_SETFL, fcntl(sock, F_GETFL, 0) | O_NONBLOCK);
    struct sockaddr_in dst = {.sin_family = AF_INET, .sin_addr = ip, .sin_port = htons(port)};
    int rc = connect(sock, (struct sockaddr *)&dst, sizeof dst);
    netscan_port_state_t state = NETSCAN_PORT_UNKNOWN;
    if (rc == 0) {
        state = NETSCAN_PORT_OPEN;
    } else if (errno == ECONNREFUSED) {
        state = NETSCAN_PORT_CLOSED;
    } else if (errno == EINPROGRESS) {
        fd_set writefds;
        FD_ZERO(&writefds);
        FD_SET(sock, &writefds);
        struct timeval timeout = {.tv_sec = 0, .tv_usec = 450000};
        rc = select(sock + 1, NULL, &writefds, NULL, &timeout);
        if (rc == 0) {
            state = NETSCAN_PORT_TIMEOUT;
        } else if (rc > 0) {
            int soerr = 0;
            socklen_t n = sizeof soerr;
            getsockopt(sock, SOL_SOCKET, SO_ERROR, &soerr, &n);
            if (soerr == 0) {
                state = NETSCAN_PORT_OPEN;
            } else if (soerr == ECONNREFUSED) {
                state = NETSCAN_PORT_CLOSED;
            } else {
                state = NETSCAN_PORT_TIMEOUT;
            }
        }
    }
    close(sock);
    return state;
}

static void run_ports(netscan_snapshot_t *d, const net_status_t *net, unsigned ifindex, struct in_addr target)
{
    lock();
    d->total = NETSCAN_PORT_MAX;
    unlock();
    for (unsigned i = 0; i < NETSCAN_PORT_MAX && same_network(net, NETSCAN_PORTS); ++i) {
        uint16_t port = netscan_common_ports[i].port;
        netscan_port_state_t state = test_port(target, ifindex, port);
        lock();
        d->ports[i] = (netscan_port_t){.port = port, .state = state};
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
    if (!net.connected || index <= 0 ||
        (esp_netif_get_default_netif() != iface && esp_netif_set_default_netif(iface) != ESP_OK)) {
        set_error(d, NETSCAN_ERROR_INTERFACE);
    } else if (job == NETSCAN_SCAN) {
        discovery_request_t request = {
            .snapshot = d, .net = net, .index = (unsigned)index, .done = xSemaphoreCreateBinary()};
        bool launched = request.done && xTaskCreateWithCaps(discovery_worker, "netdiscover", 12288, &request,
                                            3, NULL, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) == pdPASS;
        scan_lan(d, &net, (unsigned)index);
        if (launched) {
            /* Join even after cancellation: request lives on this worker's stack. */
            while (xSemaphoreTake(request.done, pdMS_TO_TICKS(50)) != pdTRUE) {
            }
        } else if (same_network(&net, job)) {
            browse_services(d, &net, (unsigned)index);
        }
        if (request.done) {
            vSemaphoreDelete(request.done);
        }
        if (same_network(&net, job)) {
            name_netbios(d, &net, (unsigned)index);
        }
        if (same_network(&net, job)) {
            ping_discovered(d, &net, (unsigned)index);
        }
    } else if (job == NETSCAN_MDNS) {
        browse_services(d, &net, (unsigned)index);
    } else {
        struct in_addr ip;
        lock();
        d->resolving = true;
        unlock();
        bool resolved = resolve_target(target, &ip, &net, job);
        lock();
        d->resolving = false;
        unlock();
        if (!resolved) {
            set_error(d, NETSCAN_ERROR_RESOLVE);
        } else {
            lock();
            inet_ntop(AF_INET, &ip, d->resolved, sizeof d->resolved);
            unlock();
            if (job == NETSCAN_PING) {
                run_echo(d, &net, (unsigned)index, ip, false);
            } else if (job == NETSCAN_ROUTE) {
                run_echo(d, &net, (unsigned)index, ip, true);
            } else if (job == NETSCAN_PORTS) {
                run_ports(d, &net, (unsigned)index, ip);
            }
        }
    }
    lock();
    d->busy = false;
    unlock();
    vTaskDeleteWithCaps(NULL);
}

bool svc_netscan_start(netscan_job_t job, const char *target)
{
    if (job < NETSCAN_SCAN || job > NETSCAN_PORTS) {
        return false;
    }
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
    }
    if (!s_mdns_lock) {
        s_mdns_lock = xSemaphoreCreateMutex();
    }
    if (!s_dns_lock) {
        s_dns_lock = xSemaphoreCreateMutex();
    }
    if (!s_discovery_lock) {
        s_discovery_lock = xSemaphoreCreateMutex();
    }
    if (!s_lock || !s_mdns_lock || !s_dns_lock || !s_discovery_lock) {
        return false;
    }
    net_status_t net;
    svc_net_get(&net);
    if (!net.connected) {
        return false;
    }
    lock();
    netscan_snapshot_t *d = &s_results[job];
    if (d->busy) {
        unlock();
        return false;
    }
    /* Each operation has its own results, cancellation and worker. */
    memset(d, 0, sizeof *d);
    d->job = job;
    d->busy = true;
    snprintf(d->target, sizeof d->target, "%s", target ? target : "");
    s_cancel[job] = false;
    unlock();
    /* All five jobs may overlap. Their 12 KB stacks live in PSRAM so a scan
     * cannot consume the internal DMA reserve while a diagnostic is opened. */
    if (xTaskCreateWithCaps(worker, "netscan", 12288, (void *)(intptr_t)job, 3, NULL,
            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        lock();
        d->busy = false;
        d->error = NETSCAN_ERROR_RESOURCE;
        unlock();
        return false;
    }
    return true;
}

void svc_netscan_cancel(netscan_job_t job)
{
    if (job >= NETSCAN_SCAN && job <= NETSCAN_PORTS) {
        s_cancel[job] = true;
    }
}

void svc_netscan_snapshot(netscan_job_t job, netscan_snapshot_t *out)
{
    if (!out) {
        return;
    }
    if (job < NETSCAN_SCAN || job > NETSCAN_PORTS || !s_lock) {
        memset(out, 0, sizeof *out);
        return;
    }
    lock();
    memcpy(out, &s_results[job], sizeof *out);
    unlock();
}

void svc_netscan_look(netscan_job_t job, void (*fn)(const netscan_snapshot_t *now, void *ctx), void *ctx)
{
    if (job >= NETSCAN_SCAN && job <= NETSCAN_PORTS && s_lock) {
        lock();
        fn(&s_results[job], ctx);
        unlock();
    }
}

/* --- being found -------------------------------------------------------------- */

static char s_type[20], s_proto[8]; /* the service that is out; "" for none */

void svc_netscan_withdraw(void)
{
    if (s_type[0]) {
        mdns_service_remove(s_type, s_proto);
        s_type[0] = '\0';
    }
}

bool svc_netscan_announce(const char *name, const char *type, uint16_t port, char *host, size_t cap)
{
    const char *dot = strchr(type, '.');
    if (!dot || (size_t)(dot - type) >= sizeof s_type || strlen(dot + 1) >= sizeof s_proto) {
        return false;
    }
    if (!s_mdns_lock) {
        s_mdns_lock = xSemaphoreCreateMutex();
    }
    if (!s_mdns_lock || !mdns_ready()) {
        return false;
    }
    uint8_t mac[6] = {0};
    esp_efuse_mac_get_default(mac);
    snprintf(host, cap, "aether-%02x%02x", mac[4], mac[5]);
    svc_netscan_withdraw();
    snprintf(s_type, sizeof s_type, "%.*s", (int)(dot - type), type);
    snprintf(s_proto, sizeof s_proto, "%s", dot + 1);
    if (mdns_hostname_set(host) != ESP_OK || mdns_service_add(name, s_type, s_proto, port, NULL, 0) != ESP_OK) {
        s_type[0] = '\0';
        return false;
    }
    return true;
}

uint32_t svc_netscan_busy_mask(void)
{
    if (!s_lock) {
        return 0;
    }
    uint32_t mask = 0;
    lock();
    for (int job = NETSCAN_SCAN; job <= NETSCAN_PORTS; ++job) {
        if (s_results[job].busy) {
            mask |= 1u << job;
        }
    }
    unlock();
    return mask;
}
