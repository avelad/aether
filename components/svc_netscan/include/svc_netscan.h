#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define NETSCAN_HOST_MAX    128
#define NETSCAN_SERVICE_MAX 64
#define NETSCAN_PING_MAX    32
#define NETSCAN_HOP_MAX     20
#define NETSCAN_PORT_MAX    20

typedef struct {
    uint16_t port;
    const char *service;
} netscan_port_spec_t;

/* Conventional service names, not fingerprints of the responding server. */
extern const netscan_port_spec_t netscan_common_ports[NETSCAN_PORT_MAX];
const char *netscan_port_service(uint16_t port);

typedef enum {
    NETSCAN_IDLE,
    NETSCAN_SCAN,
    NETSCAN_MDNS,
    NETSCAN_PING,
    NETSCAN_ROUTE,
    NETSCAN_PORTS
} netscan_job_t;
typedef enum {
    NETSCAN_PORT_UNKNOWN,
    NETSCAN_PORT_OPEN,
    NETSCAN_PORT_CLOSED,
    NETSCAN_PORT_TIMEOUT
} netscan_port_state_t;
typedef enum {
    NETSCAN_ERROR_NONE,
    NETSCAN_ERROR_ADDRESS,
    NETSCAN_ERROR_MDNS,
    NETSCAN_ERROR_ICMP,
    NETSCAN_ERROR_INTERFACE,
    NETSCAN_ERROR_RESOLVE,
    NETSCAN_ERROR_RESOURCE
} netscan_error_t;

typedef enum {
    NETSCAN_NAME_NONE,
    NETSCAN_NAME_NETBIOS,
    NETSCAN_NAME_MDNS,
    NETSCAN_NAME_DNS
} netscan_name_source_t;
typedef enum {
    NETSCAN_SERVICE_MDNS,
    NETSCAN_SERVICE_SSDP
} netscan_service_source_t;

typedef struct {
    char ip[16];
    char name[64];
    netscan_name_source_t name_source;
    char friendly[64], manufacturer[64], model[64];
    uint8_t mac[6];
    bool has_mac;
    char vendor[48];
    uint32_t seen_ms;
    int16_t rtt_ms;
    bool has_rtt;
    bool is_self, is_gateway;
    uint8_t evidence; /* 1 ARP, 2 ICMP, 4 TCP, 8 mDNS, 16 NetBIOS, 32 SSDP */
} netscan_host_t;

typedef struct {
    char instance[64];
    char host[64];
    char type[128];
    netscan_service_source_t source;
    char identity[192]; /* SSDP USN; mDNS identity uses type + instance. */
    char manufacturer[64], model[64];
    char ip[16];
    uint16_t port;
} netscan_service_t;

typedef struct {
    uint16_t port;
    netscan_port_state_t state;
} netscan_port_t;

typedef struct {
    netscan_job_t job;
    bool busy;
    bool resolving;
    bool services_truncated;
    netscan_error_t error;
    char network[32];
    char target[96];
    char resolved[16];
    unsigned progress, total;
    unsigned host_count, service_count, ping_count, hop_count, port_count;
    unsigned sent, received;
    netscan_host_t hosts[NETSCAN_HOST_MAX];
    netscan_service_t services[NETSCAN_SERVICE_MAX];
    int16_t ping_ms[NETSCAN_PING_MAX]; /* -1 means timeout */
    struct {
        char ip[16];
        int16_t rtt_ms;
    } hops[NETSCAN_HOP_MAX];
    netscan_port_t ports[NETSCAN_PORT_MAX];
} netscan_snapshot_t;

/* Each operation owns its result and worker. Different operations may overlap. */
bool svc_netscan_start(netscan_job_t job, const char *target);
void svc_netscan_cancel(netscan_job_t job);
void svc_netscan_snapshot(netscan_job_t job, netscan_snapshot_t *out);
uint32_t svc_netscan_busy_mask(void);
/* `fn` sees the result where it is, locked: it is some 60 KB to copy. */
void svc_netscan_look(netscan_job_t job, void (*fn)(const netscan_snapshot_t *now, void *ctx), void *ctx);

/* Announces a service of this device by mDNS: `type` is "_http._tcp". One at a
 * time; another call replaces it, and is needed when the address changes. `host`
 * gets the name that this device answers to, without ".local". Waits for the
 * mDNS task: not from the LVGL task. */
bool svc_netscan_announce(const char *name, const char *type, uint16_t port, char *host, size_t cap);
void svc_netscan_withdraw(void);

/* Caller holds its snapshot lock. Higher-ranked name sources replace lower ones. */
void netscan_set_name(netscan_host_t *host, const char *name, netscan_name_source_t source);
void netscan_merge_service(netscan_snapshot_t *snapshot, const netscan_service_t *service);
