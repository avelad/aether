#include <string.h>
#include "svc_netscan.h"

/* The simulator has no bounded LAN interface corresponding to the device's
 * Ethernet/Wi-Fi route. Keep its UI available without probing the developer's
 * workstation network. */
static bool s_started[NETSCAN_PORTS + 1];
static char s_target[NETSCAN_PORTS + 1][96];

bool svc_netscan_start(netscan_job_t job, const char *target)
{
    if (job < NETSCAN_SCAN || job > NETSCAN_PORTS) return false;
    s_started[job] = true;
    snprintf(s_target[job], sizeof s_target[job], "%s",
             target && *target ? target : "example.org");
    return true;
}
void svc_netscan_cancel(netscan_job_t job) { (void)job; }
uint32_t svc_netscan_busy_mask(void) { return 0; }
void svc_netscan_snapshot(netscan_job_t job, netscan_snapshot_t *out)
{
    if (!out) return;
    memset(out, 0, sizeof *out);
    if (job == NETSCAN_SCAN) out->host_count = 3;
    strcpy(out->hosts[0].ip, "192.168.1.1");
    strcpy(out->hosts[0].name, "router.local");
    out->hosts[0].is_gateway = true;
    out->hosts[0].evidence = 3;
    out->hosts[0].has_rtt = true;
    out->hosts[0].rtt_ms = 2;
    out->hosts[0].has_mac = true;
    out->hosts[0].mac[0] = 0x3c; out->hosts[0].mac[1] = 0x84;
    out->hosts[0].mac[2] = 0x6a; out->hosts[0].mac[3] = 0x12;
    out->hosts[0].mac[4] = 0x34; out->hosts[0].mac[5] = 0x56;
    strcpy(out->hosts[1].ip, "192.168.1.28");
    strcpy(out->hosts[1].name, "printer.local");
    strcpy(out->hosts[1].vendor, "Example Printer Co.");
    out->hosts[1].evidence = 9;
    strcpy(out->hosts[2].ip, "192.168.1.35");
    strcpy(out->hosts[2].name, "nas.local");
    out->hosts[2].evidence = 3;
    out->hosts[2].has_rtt = true;
    out->hosts[2].rtt_ms = 4;
    if (job == NETSCAN_MDNS) out->service_count = 2;
    strcpy(out->services[0].instance, "Office printer");
    strcpy(out->services[0].host, "printer.local");
    strcpy(out->services[0].type, "_ipp._tcp");
    out->services[0].port = 631;
    strcpy(out->services[1].instance, "NAS web");
    strcpy(out->services[1].host, "nas.local");
    strcpy(out->services[1].type, "_http._tcp");
    out->services[1].port = 80;

    out->job = s_started[job] ? job : NETSCAN_IDLE;
    if (out->job == NETSCAN_PING || out->job == NETSCAN_ROUTE || out->job == NETSCAN_PORTS) {
        snprintf(out->target, sizeof out->target, "%s", s_target[job]);
        snprintf(out->resolved, sizeof out->resolved, "%s",
                 strchr(s_target[job], '.') &&
                 strspn(s_target[job], "0123456789.") == strlen(s_target[job])
                     ? s_target[job] : "192.0.2.10");
    }
    if (out->job == NETSCAN_PING) {
        static const int16_t ms[] = {18, 22, 16, 24, 19, 27, -1, 21, 17, 20, 23, 18};
        out->ping_count = out->sent = sizeof ms / sizeof ms[0];
        for (unsigned i = 0; i < out->ping_count; ++i) {
            out->ping_ms[i] = ms[i];
            if (ms[i] >= 0) ++out->received;
        }
    } else if (out->job == NETSCAN_ROUTE) {
        out->hop_count = 4;
        strcpy(out->hops[0].ip, "192.168.1.1"); out->hops[0].rtt_ms = 2;
        strcpy(out->hops[1].ip, "198.51.100.1"); out->hops[1].rtt_ms = 12;
        strcpy(out->hops[3].ip, out->resolved); out->hops[3].rtt_ms = 24;
    } else if (out->job == NETSCAN_PORTS) {
        static const uint16_t ports[] = {22, 53, 80, 443, 445, 631, 3389, 8080};
        out->port_count = sizeof ports / sizeof ports[0];
        for (unsigned i = 0; i < out->port_count; ++i)
            out->ports[i] = (netscan_port_t){.port = ports[i],
                .state = i == 2 || i == 3 ? NETSCAN_PORT_OPEN :
                         i == 5 ? NETSCAN_PORT_TIMEOUT : NETSCAN_PORT_CLOSED};
    }
}
