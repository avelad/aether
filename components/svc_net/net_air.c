/* AIR has no wired Ethernet controller. Keep the common networking API while
 * leaving V1's IP101/EMAC and V2's USB Ethernet out of this image. */
#include "svc_net.h"
#include "os_setup.h"

#include <string.h>

bool svc_net_start(void)
{
    return false;
}
bool svc_net_available(void)
{
    return false;
}
bool svc_net_eth_enabled(void)
{
    return false;
}
void svc_net_eth_enable(bool on)
{
    (void)on;
}
struct esp_netif_obj *svc_net_eth_netif(void)
{
    return NULL;
}

bool svc_net_eth_status(net_status_t *out)
{
    if (out != NULL) {
        memset(out, 0, sizeof *out);
    }
    return false;
}

void svc_net_get(net_status_t *out)
{
    if (out == NULL) {
        return;
    }
    memset(out, 0, sizeof *out);
    svc_net_wifi_status(out);
}

/* Match the hostname used by the other variants and the hosted Wi-Fi link. */
void svc_net_hostname(char *out, size_t cap)
{
    if (out == NULL || cap == 0) {
        return;
    }
    size_t n = 0;
    for (const char *p = os_setup_device_name(); *p && n + 1 < cap; p++) {
        char c = *p;
        if (c >= 'A' && c <= 'Z') {
            c = (char)(c - 'A' + 'a');
        }
        bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
        if (!ok && c == ' ') {
            c = '-', ok = true;
        }
        if (ok) {
            out[n++] = c;
        }
    }
    out[n] = '\0';
}
