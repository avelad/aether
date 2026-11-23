#pragma once
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef enum {
    NET_USB_OFF,
    NET_USB_STARTING,
    NET_USB_NO_DEVICE,
    NET_USB_NO_LINK,
    NET_USB_DHCP,
    NET_USB_CONNECTED,
    NET_USB_ERROR,
} net_usb_phase_t;
typedef struct {
    net_usb_phase_t phase;
    bool type_a_requested, type_a_powered, power_known, power_failed;
    int32_t error;
} net_usb_status_t;
/* Implemented and linked only on V2 (and simulated on the host). */
void svc_net_usb_status(net_usb_status_t *out);
bool svc_net_usb_power_enabled(void);
void svc_net_usb_power_enable(bool on);
bool svc_net_usb_stop(void);
#ifdef __cplusplus
}
#endif
