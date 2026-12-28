/* os_net.h: what the device is connected to, and the ping.
 *
 * The ping's task is the firmware's, as os_http's is: a run that is dropped
 * stays with it until it looks at `drop`, and nothing of the app is reachable
 * from it. */
#include "os_net.h"

#include <arpa/inet.h>
#include <errno.h>
#include <sys/poll.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "appload_net.h"
#include "appload_private.h"
#include "svc_net.h"

static const char *TAG = "os_net";

#define STACK       4096
#define PRIO        3
#define TIMEOUT_MS  1000 /* an echo later than this did not come back */
#define INTERVAL_MS 200  /* the shortest */
#define PAYLOAD     32
#define HOST_MAX    256

/* The board's stack answers on a raw socket; a Mac or a Linux PC gives a
 * program without privileges a datagram one, which carries the same. */
#ifdef ESP_PLATFORM
#define ICMP_SOCKET SOCK_RAW
#else
#define ICMP_SOCKET SOCK_DGRAM
#endif

typedef struct {
    uint8_t type, code;
    uint16_t checksum, id, seq;
    uint8_t payload[PAYLOAD];
} echo_t;

typedef struct {
    atomic_bool drop;
    bool lan, internet; /* the manifest, read on the LVGL task */
    uint16_t count;
    uint32_t interval_ms;
    int64_t sum_us;
    os_net_ping_t r;
    char host[HOST_MAX];
} run_t;

static SemaphoreHandle_t s_lock; /* the one below, and a run's `r` */
static run_t *s_run; /* its task frees one that is dropped */

/* --- the connection ------------------------------------------------------------- */

bool os_net_status(os_net_status_t *out)
{
    if (!out || out->size < sizeof out->size) {
        return false;
    }
    net_status_t net = {0};
    svc_net_get(&net);
    os_net_status_t s = {.size = out->size};
    if (net.connected) {
        s.kind = net.backend == NET_BACKEND_WIFI ? OS_NET_WIFI : OS_NET_WIRED;
        s.rssi = s.kind == OS_NET_WIFI ? net.rssi : 0;
        if (appload_running_uses("lan") || appload_running_uses("server")) {
            strlcpy(s.ip, net.ip, sizeof s.ip);
            strlcpy(s.gateway, net.gw, sizeof s.gateway);
            strlcpy(s.netmask, net.netmask, sizeof s.netmask);
            strlcpy(s.dns, net.dns, sizeof s.dns);
            strlcpy(s.ssid, net.ssid, sizeof s.ssid);
        }
    }
    memcpy(out, &s, out->size < sizeof s ? out->size : sizeof s);
    return net.connected;
}

/* --- the ping -------------------------------------------------------------------- */

/* RFC 1071. */
static uint16_t checksum(const void *data, size_t n)
{
    const uint8_t *p = data;
    uint32_t sum = 0;
    for (size_t i = 0; i + 1 < n; i += 2) {
        sum += (uint32_t)p[i] << 8 | p[i + 1];
    }
    if (n & 1) {
        sum += (uint32_t)p[n - 1] << 8;
    }
    while (sum >> 16) {
        sum = (sum & 0xffff) + (sum >> 16);
    }
    return htons((uint16_t)~sum);
}

/* Whether `buf` is the answer to echo `seq` with this payload. The payload
 * says it is ours: a datagram socket's identifier is the host's choice. */
static bool is_answer(const uint8_t *buf, size_t n, uint16_t seq, const uint8_t *payload)
{
    if (n >= 20 && (buf[0] >> 4) == 4) { /* the IP header, where it comes along */
        const size_t head = (size_t)(buf[0] & 15) * 4;
        if (head < 20 || head > n) {
            return false;
        }
        buf += head;
        n -= head;
    }
    echo_t e;
    if (n < sizeof e) {
        return false;
    }
    memcpy(&e, buf, sizeof e);
    return e.type == 0 && e.seq == htons(seq) && memcmp(e.payload, payload, PAYLOAD) == 0;
}

/* The round trip in microseconds, or -1. */
static int32_t one_echo(int fd, const struct sockaddr_in *to, uint16_t seq, const atomic_bool *drop)
{
    echo_t e = {.type = 8, .id = htons(0xae7e), .seq = htons(seq)};
    esp_fill_random(e.payload, sizeof e.payload);
    e.checksum = checksum(&e, sizeof e);
    const int64_t sent = esp_timer_get_time();
    if (NET(sendto)(fd, &e, sizeof e, 0, (const struct sockaddr *)to, sizeof *to) < 0) {
        return -1;
    }
    for (;;) {
        const int64_t left = TIMEOUT_MS - (esp_timer_get_time() - sent) / 1000;
        if (left <= 0 || atomic_load(drop)) {
            return -1;
        }
        struct pollfd p = {.fd = fd, .events = POLLIN};
        if (NET(poll)(&p, 1, left < 100 ? (int)left : 100) <= 0) {
            continue;
        }
        uint8_t buf[128];
        const ssize_t n = NET(recv)(fd, buf, sizeof buf, MSG_DONTWAIT);
        if (n > 0 && is_answer(buf, (size_t)n, seq, e.payload)) {
            return (int32_t)(esp_timer_get_time() - sent);
        }
    }
}

static void note(run_t *run, int32_t us)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    os_net_ping_t *r = &run->r;
    r->sent++;
    r->last_us = us;
    if (us >= 0) {
        r->received++;
        run->sum_us += us;
        r->min_us = r->min_us < 0 || us < r->min_us ? us : r->min_us;
        r->max_us = us > r->max_us ? us : r->max_us;
        r->avg_us = (int32_t)(run->sum_us / r->received);
    }
    xSemaphoreGive(s_lock);
}

static os_net_ping_state_t find(run_t *run, struct sockaddr_in *to)
{
    net_status_t net = {0};
    svc_net_get(&net);
    if (!net.connected) {
        return OS_NET_PING_E_OFFLINE;
    }
    const struct addrinfo hints = {.ai_family = AF_INET, .ai_socktype = SOCK_DGRAM};
    struct addrinfo *found = NULL;
    if (NET(getaddrinfo)(run->host, NULL, &hints, &found) != 0 || !found) {
        return OS_NET_PING_E_NAME;
    }
    memcpy(to, found->ai_addr, sizeof *to);
    NET(freeaddrinfo)(found);
    char ip[16] = "";
    inet_ntop(AF_INET, &to->sin_addr, ip, sizeof ip);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    memcpy(run->r.ip, ip, sizeof run->r.ip);
    xSemaphoreGive(s_lock);
    const bool may = appload_net_is_lan(to) ? run->lan : run->internet;
    return may ? OS_NET_PING_BUSY : OS_NET_PING_E_DENIED;
}

static os_net_ping_state_t echoes(run_t *run)
{
    struct sockaddr_in to;
    const os_net_ping_state_t st = find(run, &to);
    if (st != OS_NET_PING_BUSY) {
        return st;
    }
    const int fd = NET(socket)(AF_INET, ICMP_SOCKET, IPPROTO_ICMP);
    if (fd < 0) {
        ESP_LOGW(TAG, "no socket for the ping: errno %d", errno);
        return OS_NET_PING_E_FAILED;
    }
    for (uint16_t i = 0; i < run->count && !atomic_load(&run->drop); i++) {
        const int64_t next = esp_timer_get_time() + (int64_t)run->interval_ms * 1000;
        note(run, one_echo(fd, &to, (uint16_t)(i + 1), &run->drop));
        while (i + 1 < run->count && !atomic_load(&run->drop) && esp_timer_get_time() < next) {
            vTaskDelay(pdMS_TO_TICKS(20) ? pdMS_TO_TICKS(20) : 1);
        }
    }
    NET(close)(fd);
    return OS_NET_PING_DONE;
}

static void ping_task(void *arg)
{
    run_t *run = arg;
    const os_net_ping_state_t st = echoes(run);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (atomic_load(&run->drop)) {
        free(run);
    } else {
        run->r.state = st;
    }
    xSemaphoreGive(s_lock);
    vTaskDelete(NULL);
}

void os_net_ping_stop(void)
{
    if (!s_lock) {
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_run && s_run->r.state == OS_NET_PING_BUSY) {
        atomic_store(&s_run->drop, true); /* its task frees it */
    } else {
        free(s_run);
    }
    s_run = NULL;
    xSemaphoreGive(s_lock);
}

bool os_net_ping_start(const char *host, uint16_t count, uint32_t interval_ms)
{
    const bool lan = appload_running_uses("lan");
    const bool internet = appload_running_uses("internet");
    if (!lan && !internet) {
        ESP_LOGW(TAG, "ping refused: the manifest names neither \"internet\" nor \"lan\"");
        return false;
    }
    if (!host || !*host || strlen(host) >= HOST_MAX || !count || count > OS_NET_PING_MAX ||
        interval_ms < INTERVAL_MS) {
        return false;
    }
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
    }
    run_t *run = s_lock ? calloc(1, sizeof *run) : NULL;
    if (!run) {
        return false;
    }
    os_net_ping_stop();
    run->lan = lan;
    run->internet = internet;
    run->count = count;
    run->interval_ms = interval_ms;
    run->r = (os_net_ping_t){
        .state = OS_NET_PING_BUSY, .last_us = -1, .min_us = -1, .avg_us = -1, .max_us = -1};
    strlcpy(run->host, host, sizeof run->host);
    if (xTaskCreate(ping_task, "app_ping", STACK, run, PRIO, NULL) != pdPASS) {
        free(run);
        return false;
    }
    s_run = run;
    return true;
}

bool os_net_ping_get(os_net_ping_t *out)
{
    if (!out || out->size < sizeof out->size) {
        return false;
    }
    os_net_ping_t now = {.last_us = -1, .min_us = -1, .avg_us = -1, .max_us = -1};
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        if (s_run) {
            now = s_run->r;
        }
        xSemaphoreGive(s_lock);
    }
    now.size = out->size;
    memcpy(out, &now, out->size < sizeof now ? out->size : sizeof now);
    return now.state != OS_NET_PING_IDLE;
}
