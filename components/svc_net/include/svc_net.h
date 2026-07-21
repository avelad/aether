/*
 * svc_net — wired Ethernet (base board only). Brings up the IP101 PHY over RMII,
 * gets a DHCP lease, and starts SNTP so the clock syncs over the network. The
 * co-processor radios are not touched (this is the base board's RJ45/PHY).
 * Runtime-gated: svc_net_start() returns false if the PHY isn't present.
 */
#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool connected;
    char ip[16];
    char gw[16];
    char netmask[16];
} net_status_t;

bool svc_net_start(void);      /* init Ethernet; false if unavailable */
bool svc_net_available(void);  /* the driver installed OK */
void svc_net_get(net_status_t *out);

#ifdef __cplusplus
}
#endif
