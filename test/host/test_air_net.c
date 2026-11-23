/* AIR's hardware inventory has no wired controller. Its public connection
 * must still expose the hosted Wi-Fi address and the device's DHCP hostname. */
#include "svc_net.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static net_status_t wifi;
static unsigned wifi_reads;
static const char *device_name = "AIR Lab / 42!";

const char *os_setup_device_name(void)
{
    return device_name;
}
bool svc_net_wifi_status(net_status_t *out)
{
    ++wifi_reads;
    *out = wifi;
    return wifi.connected;
}

int main(void)
{
    assert(!svc_net_start());
    assert(!svc_net_available());
    assert(!svc_net_eth_enabled());
    svc_net_eth_enable(true);
    assert(!svc_net_eth_enabled());
    svc_net_eth_enable(false);
    assert(svc_net_eth_netif() == NULL);

    net_status_t status, empty = {0};
    memset(&status, 0xa5, sizeof status);
    assert(!svc_net_eth_status(&status));
    assert(memcmp(&status, &empty, sizeof status) == 0);
    assert(!svc_net_eth_status(NULL));

    wifi.connected = true;
    wifi.backend = NET_BACKEND_WIFI;
    strcpy(wifi.ip, "192.0.2.17");
    strcpy(wifi.ssid, "AIR test network");
    svc_net_get(&status);
    assert(memcmp(&status, &wifi, sizeof status) == 0);
    assert(wifi_reads == 1);
    svc_net_get(NULL);
    assert(wifi_reads == 1);
    memset(&wifi, 0, sizeof wifi);
    svc_net_get(&status);
    assert(memcmp(&status, &empty, sizeof status) == 0);

    char host[32];
    svc_net_hostname(host, sizeof host);
    assert(strcmp(host, "air-lab--42") == 0);
    svc_net_hostname(host, 4);
    assert(strcmp(host, "air") == 0);
    host[0] = 'x';
    svc_net_hostname(host, 1);
    assert(host[0] == '\0');
    host[0] = 'x';
    svc_net_hostname(host, 0);
    assert(host[0] == 'x');
    svc_net_hostname(NULL, 32);
    device_name = "?!";
    svc_net_hostname(host, sizeof host);
    assert(host[0] == '\0');
    puts("AIR networking: Wi-Fi-only API and hostname checks passed");
    return 0;
}
