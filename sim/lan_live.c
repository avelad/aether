/* The host's LAN bridge runs off the LVGL thread. Only locked snapshots cross
 * the seam; cancellation terminates its whole subprocess group. */
#include "lan_live.h"
#include "svc_net.h"
#include "vendor_db.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <limits.h>
#include <net/if.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;
static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t s_spawn_lock = PTHREAD_MUTEX_INITIALIZER;
static bool s_vendor_checked[NETSCAN_HOST_MAX];
static netscan_snapshot_t s_results[NETSCAN_MDNS + 1];
static pid_t s_pid[NETSCAN_MDNS + 1];
static bool s_cancel[NETSCAN_MDNS + 1];
static pthread_once_t s_cleanup = PTHREAD_ONCE_INIT;
typedef struct { netscan_job_t job; net_status_t net; } request_t;

static bool interface_for_ip(const char *ip, char name[IF_NAMESIZE])
{
    struct ifaddrs *list = NULL;
    if (getifaddrs(&list)) return false;
    bool found = false;
    for (struct ifaddrs *p = list; p; p = p->ifa_next) {
        if (!p->ifa_addr || p->ifa_addr->sa_family != AF_INET || !(p->ifa_flags & IFF_UP)) continue;
        char address[INET_ADDRSTRLEN];
        struct sockaddr_in *addr = (struct sockaddr_in *)p->ifa_addr;
        inet_ntop(AF_INET, &addr->sin_addr, address, sizeof address);
        if (!strcmp(address, ip)) {
            snprintf(name, IF_NAMESIZE, "%s", p->ifa_name); found = true; break;
        }
    }
    freeifaddrs(list);
    return found;
}

static void stop_all(void)
{
    for (int job = NETSCAN_SCAN; job <= NETSCAN_MDNS; ++job) sim_lan_cancel(job);
}
static void register_cleanup(void) { atexit(stop_all); }

static void consume(request_t *request, char *line)
{
    char *fields[7], *save = NULL;
    unsigned count = 0;
    for (char *f = strtok_r(line, "\t\r\n", &save); f && count < 7;
         f = strtok_r(NULL, "\t\r\n", &save)) fields[count++] = f;
    if (!count) return;
    pthread_mutex_lock(&s_lock);
    netscan_snapshot_t *d = &s_results[request->job];
    if (s_cancel[request->job]) { pthread_mutex_unlock(&s_lock); return; }
    if (!strcmp(fields[0], "P") && count == 3) {
        d->progress = (unsigned)strtoul(fields[1], NULL, 10);
        d->total = (unsigned)strtoul(fields[2], NULL, 10);
    } else if (!strcmp(fields[0], "H") && count == 6) {
        struct in_addr address;
        if (inet_pton(AF_INET, fields[1], &address) != 1) { pthread_mutex_unlock(&s_lock); return; }
        netscan_snapshot_t *lan = &s_results[NETSCAN_SCAN];
        unsigned i = 0;
        while (i < lan->host_count && strcmp(lan->hosts[i].ip, fields[1])) ++i;
        if (i < NETSCAN_HOST_MAX) {
            if (i == lan->host_count) {
                memset(&lan->hosts[i], 0, sizeof lan->hosts[i]); ++lan->host_count;
                snprintf(lan->hosts[i].ip, sizeof lan->hosts[i].ip, "%s", fields[1]);
            }
            netscan_host_t *h = &lan->hosts[i];
            h->is_self = !strcmp(h->ip, request->net.ip);
            h->is_gateway = !strcmp(h->ip, request->net.gw);
            if (strcmp(fields[4], "-")) snprintf(h->name, sizeof h->name, "%s", fields[4]);
            h->evidence |= (uint8_t)strtoul(fields[5], NULL, 10);
            int rtt = atoi(fields[3]);
            if (rtt >= 0 && rtt <= INT16_MAX) { h->rtt_ms = rtt; h->has_rtt = true; }
            unsigned mac[6];
            if (sscanf(fields[2], "%2x:%2x:%2x:%2x:%2x:%2x",
                       &mac[0], &mac[1], &mac[2], &mac[3], &mac[4], &mac[5]) == 6) {
                for (unsigned k = 0; k < 6; ++k) {
                    if (h->mac[k] != (uint8_t)mac[k]) s_vendor_checked[i] = false;
                    h->mac[k] = (uint8_t)mac[k];
                }
                h->has_mac = true;
            }
        }
    } else if (!strcmp(fields[0], "S") && count == 6 && request->job == NETSCAN_MDNS &&
               d->service_count < NETSCAN_SERVICE_MAX) {
        netscan_service_t *s = &d->services[d->service_count++];
        snprintf(s->instance, sizeof s->instance, "%s", fields[1]);
        snprintf(s->type, sizeof s->type, "%s", fields[2]);
        snprintf(s->host, sizeof s->host, "%s", fields[3]);
        s->port = (uint16_t)strtoul(fields[4], NULL, 10);
        if (strcmp(fields[5], "-")) snprintf(s->ip, sizeof s->ip, "%s", fields[5]);
    } else if (!strcmp(fields[0], "E")) d->error = NETSCAN_ERROR_INTERFACE;
    pthread_mutex_unlock(&s_lock);
}

static void *worker(void *arg)
{
    request_t *request = arg;
    char iface[IF_NAMESIZE];
    int pipes[2];
    int status = -1;
    pid_t pid = 0;
    if (!interface_for_ip(request->net.ip, iface)) goto finish;
    pthread_mutex_lock(&s_spawn_lock);
    if (pipe(pipes)) { pthread_mutex_unlock(&s_spawn_lock); goto finish; }
    fcntl(pipes[0], F_SETFD, FD_CLOEXEC);
    fcntl(pipes[1], F_SETFD, FD_CLOEXEC);
    posix_spawn_file_actions_t actions;
    posix_spawnattr_t attr;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, pipes[1], STDOUT_FILENO);
    posix_spawn_file_actions_addclose(&actions, pipes[0]);
    posix_spawn_file_actions_addclose(&actions, pipes[1]);
    posix_spawnattr_init(&attr);
    posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETPGROUP);
    posix_spawnattr_setpgroup(&attr, 0);
    char *argv[] = {"python3", "-u", AETHER_LAN_BRIDGE_PATH,
        "--ip", request->net.ip, "--mask", request->net.netmask,
        "--gateway", request->net.gw, "--dns", request->net.dns, "--interface", iface,
        request->job == NETSCAN_MDNS ? "--services-only" : NULL, NULL};
    int err = posix_spawnp(&pid, "python3", &actions, &attr, argv, environ);
    posix_spawn_file_actions_destroy(&actions); posix_spawnattr_destroy(&attr);
    close(pipes[1]);
    pthread_mutex_unlock(&s_spawn_lock);
    if (err) { close(pipes[0]); goto finish; }
    pthread_mutex_lock(&s_lock);
    s_pid[request->job] = pid;
    if (s_cancel[request->job]) kill(-pid, SIGTERM);
    pthread_mutex_unlock(&s_lock);
    FILE *stream = fdopen(pipes[0], "r");
    if (stream) {
        char line[1024];
        while (fgets(line, sizeof line, stream)) consume(request, line);
        fclose(stream);
    } else { close(pipes[0]); kill(-pid, SIGTERM); }
    pthread_mutex_lock(&s_lock); s_pid[request->job] = 0; pthread_mutex_unlock(&s_lock);
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
finish:
    pthread_mutex_lock(&s_lock);
    netscan_snapshot_t *d = &s_results[request->job];
    if (!s_cancel[request->job] && (status == -1 || !WIFEXITED(status) || WEXITSTATUS(status)))
        d->error = NETSCAN_ERROR_INTERFACE;
    d->busy = false;
    if (!s_cancel[request->job] && !d->error) d->progress = d->total;
    printf("I sim-lan: job %d, %u hosts, %u services, error %d%s\n", request->job,
           s_results[NETSCAN_SCAN].host_count, d->service_count, d->error,
           s_cancel[request->job] ? ", cancelled" : "");
    pthread_mutex_unlock(&s_lock);
    free(request);
    return NULL;
}

bool sim_lan_start(netscan_job_t job)
{
    request_t *request = calloc(1, sizeof *request);
    if (!request) return false;
    request->job = job;
    svc_net_get(&request->net);
    if (!request->net.connected) { free(request); return false; }
    pthread_once(&s_cleanup, register_cleanup);
    pthread_mutex_lock(&s_lock);
    if (s_results[job].busy) { pthread_mutex_unlock(&s_lock); free(request); return false; }
    memset(&s_results[job], 0, sizeof s_results[job]);
    if (job == NETSCAN_SCAN) memset(s_vendor_checked, 0, sizeof s_vendor_checked);
    s_results[job].job = job; s_results[job].busy = true; s_cancel[job] = false;
    pthread_t thread;
    int err = pthread_create(&thread, NULL, worker, request);
    if (err) { s_results[job].busy = false; s_results[job].error = NETSCAN_ERROR_RESOURCE; }
    pthread_mutex_unlock(&s_lock);
    if (err) { free(request); return false; }
    pthread_detach(thread);
    return true;
}

void sim_lan_cancel(netscan_job_t job)
{
    pthread_mutex_lock(&s_lock);
    s_cancel[job] = true;
    if (s_pid[job]) kill(-s_pid[job], SIGTERM);
    pthread_mutex_unlock(&s_lock);
}
void sim_lan_snapshot(netscan_job_t job, netscan_snapshot_t *out)
{
    pthread_mutex_lock(&s_lock); *out = s_results[job]; pthread_mutex_unlock(&s_lock);
    if (job != NETSCAN_SCAN) return;
    /* vendor_db's cache belongs to the UI thread. Resolve each new MAC once,
     * outside the snapshot lock, rather than racing the other scanner apps. */
    for (unsigned i = 0; i < out->host_count; ++i) {
        netscan_host_t *h = &out->hosts[i];
        pthread_mutex_lock(&s_lock);
        bool needed = h->has_mac && !s_vendor_checked[i];
        pthread_mutex_unlock(&s_lock);
        if (!needed) continue;
        if (!(h->mac[0] & 2)) vendor_db_oui(h->mac, h->vendor, sizeof h->vendor);
        pthread_mutex_lock(&s_lock);
        netscan_host_t *live = &s_results[job].hosts[i];
        if (!strcmp(live->ip, h->ip) && !memcmp(live->mac, h->mac, 6)) {
            snprintf(live->vendor, sizeof live->vendor, "%s", h->vendor);
            s_vendor_checked[i] = true;
        }
        pthread_mutex_unlock(&s_lock);
    }
}
uint32_t sim_lan_busy_mask(void)
{
    pthread_mutex_lock(&s_lock);
    uint32_t mask = 0;
    for (int j = NETSCAN_SCAN; j <= NETSCAN_MDNS; ++j) if (s_results[j].busy) mask |= 1u << j;
    pthread_mutex_unlock(&s_lock);
    return mask;
}
