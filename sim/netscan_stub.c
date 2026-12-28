#include <string.h>
#include "svc_netscan.h"
#include "lan_live.h"

/* LAN and Services use the host network. Diagnostic jobs retain UI fixtures. */
static bool s_started[NETSCAN_PORTS + 1];
static char s_target[NETSCAN_PORTS + 1][96];

bool svc_netscan_start(netscan_job_t job, const char *target)
{
    if (job < NETSCAN_SCAN || job > NETSCAN_PORTS) {
        return false;
    }
    if (job == NETSCAN_SCAN || job == NETSCAN_MDNS) {
        return sim_lan_start(job);
    }
    s_started[job] = true;
    snprintf(s_target[job], sizeof s_target[job], "%s", target && *target ? target : "example.org");
    return true;
}
void svc_netscan_cancel(netscan_job_t job)
{
    if (job == NETSCAN_SCAN || job == NETSCAN_MDNS) {
        sim_lan_cancel(job);
    }
}
uint32_t svc_netscan_busy_mask(void)
{
    return sim_lan_busy_mask();
}
void svc_netscan_snapshot(netscan_job_t job, netscan_snapshot_t *out)
{
    if (!out) {
        return;
    }
    memset(out, 0, sizeof *out);
    if (job == NETSCAN_SCAN || job == NETSCAN_MDNS) {
        sim_lan_snapshot(job, out);
        return;
    }
    if (job < NETSCAN_SCAN || job > NETSCAN_PORTS) {
        return;
    }

    out->job = s_started[job] ? job : NETSCAN_IDLE;
    if (out->job == NETSCAN_PING || out->job == NETSCAN_ROUTE || out->job == NETSCAN_PORTS) {
        snprintf(out->target, sizeof out->target, "%s", s_target[job]);
        snprintf(out->resolved, sizeof out->resolved, "%s",
            strchr(s_target[job], '.') && strspn(s_target[job], "0123456789.") == strlen(s_target[job])
                ? s_target[job]
                : "192.0.2.10");
    }
    if (out->job == NETSCAN_PING) {
        static const int16_t ms[] = {18, 22, 16, 24, 19, 27, -1, 21, 17, 20, 23, 18};
        out->ping_count = out->sent = sizeof ms / sizeof ms[0];
        for (unsigned i = 0; i < out->ping_count; ++i) {
            out->ping_ms[i] = ms[i];
            if (ms[i] >= 0) {
                ++out->received;
            }
        }
    } else if (out->job == NETSCAN_ROUTE) {
        out->hop_count = 4;
        strcpy(out->hops[0].ip, "192.168.1.1");
        out->hops[0].rtt_ms = 2;
        strcpy(out->hops[1].ip, "198.51.100.1");
        out->hops[1].rtt_ms = 12;
        strcpy(out->hops[3].ip, out->resolved);
        out->hops[3].rtt_ms = 24;
    } else if (out->job == NETSCAN_PORTS) {
        out->port_count = NETSCAN_PORT_MAX;
        for (unsigned i = 0; i < out->port_count; ++i) {
            out->ports[i] = (netscan_port_t){.port = netscan_common_ports[i].port,
                .state = netscan_common_ports[i].port == 80 || netscan_common_ports[i].port == 443
                             ? NETSCAN_PORT_OPEN
                         : netscan_common_ports[i].port == 631 ? NETSCAN_PORT_TIMEOUT
                                                               : NETSCAN_PORT_CLOSED};
        }
    }
}

void svc_netscan_look(netscan_job_t job, void (*fn)(const netscan_snapshot_t *now, void *ctx), void *ctx)
{
    static netscan_snapshot_t now;
    svc_netscan_snapshot(job, &now);
    fn(&now, ctx);
}

bool svc_netscan_announce(const char *name, const char *type, uint16_t port, char *host, size_t cap)
{
    (void)name;
    (void)type;
    (void)port;
    snprintf(host, cap, "aether-0000");
    return true;
}

void svc_netscan_withdraw(void)
{
}
