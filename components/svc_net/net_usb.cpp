/* V2's onboard RTL8152B; native RMII remains in svc_net.c for V1. */
#include "sdkconfig.h"
#if !defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4) || \
    !defined(CONFIG_LILYGO_DEVICE_DRIVER_DEVICE_VERSION_V2)
#error "USB Ethernet is exclusive to T-Display-P4 V2"
#endif
#include "svc_net.h"
#include "svc_net_usb.h"
#include "board_usb_power.h"
#include "usb_ethernet_manager.h"
#include "usb_ethernet_transport.h"
#include "usb_host_service.h"
#include "os_setup.h"
#include "os_svc.h"
#include "os_time.h"
#include "esp_sntp.h"
#include "esp_event.h"
#include "esp_timer.h"
#include "freertos/task.h"
#include <atomic>
#include <cstring>
#include <ctime>

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static net_status_t s_net;
static net_usb_status_t s_usb;
static std::atomic<bool> s_available{false}, s_stopping{false}, s_task_up{false};
static std::atomic<bool> s_eth_wanted{false}, s_type_a_wanted{false};
static std::atomic<esp_netif_t *> s_netif{nullptr};
static bool s_sntp_started;

static bool power_control(uint8_t user, bool on)
{
    if (!board_usb_power_request(user, on)) {
        return false;
    }
    for (unsigned waited = 0; waited < 5000; waited += 20) {
        board_usb_power_status_t power;
        board_usb_power_status(&power);
        if (power.known && ((power.applied & user) != 0) == on) {
            return true;
        }
        if (power.failed) {
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    return false;
}

static aether::UsbEthernetManager s_manager([](bool on) { return power_control(BOARD_USB_ETH, on); });

static void sync_time(struct timeval *tv)
{
    os_time_set_utc(tv ? tv->tv_sec : time(nullptr));
}
/* The Type-A port's host stack is held exactly while the port is wanted. */
static void type_a_follow(bool type_a, bool *type_a_host)
{
    if (type_a && !*type_a_host && aether::usb_host_service::Acquire() == ESP_OK) {
        *type_a_host = true;
    }
    if (*type_a_host) {
        power_control(BOARD_USB_TYPE_A, type_a);
    }
    if (!type_a && *type_a_host) {
        aether::usb_host_service::Release();
        *type_a_host = false;
    }
}
static net_usb_phase_t usb_phase(bool eth, const aether::EthernetStatus &status)
{
    if (!eth) {
        return NET_USB_OFF;
    }
    if (status.start_failed) {
        return NET_USB_ERROR;
    }
    if (!status.driver_initialized) {
        return NET_USB_STARTING;
    }
    if (!aether::usb_ethernet::internal::DevicePresent()) {
        return NET_USB_NO_DEVICE;
    }
    if (!status.link_up) {
        return NET_USB_NO_LINK;
    }
    if (!status.got_ip) {
        return NET_USB_DHCP;
    }
    return NET_USB_CONNECTED;
}
/* An address: the clock is set from the network, and the addresses are
 * shown. */
static void usb_connected(const aether::EthernetStatus &status, esp_netif_t *netif, net_status_t *net)
{
    net->connected = true;
    if (!s_sntp_started) {
        esp_sntp_set_time_sync_notification_cb(sync_time);
        esp_sntp_setoperatingmode(ESP_SNTP_OPMODE_POLL);
        esp_sntp_setservername(0, "pool.ntp.org");
        esp_sntp_init();
        s_sntp_started = true;
    }
    esp_ip4_addr_t ip = {.addr = status.ip_address};
    esp_ip4_addr_t gw = {.addr = status.gateway};
    esp_ip4_addr_t mask = {.addr = status.netmask};
    esp_ip4addr_ntoa(&ip, net->ip, sizeof net->ip);
    esp_ip4addr_ntoa(&gw, net->gw, sizeof net->gw);
    esp_ip4addr_ntoa(&mask, net->netmask, sizeof net->netmask);
    esp_netif_dns_info_t dns;
    if (netif && esp_netif_get_dns_info(netif, ESP_NETIF_DNS_MAIN, &dns) == ESP_OK) {
        esp_ip4addr_ntoa(&dns.ip.u_addr.ip4, net->dns, sizeof net->dns);
    }
}
static void usb_publish(bool eth, bool type_a, const aether::EthernetStatus &status)
{
    esp_netif_t *netif = status.driver_initialized ? s_manager.Netif() : nullptr;
    if (netif) {
        s_netif.store(netif);
    }
    net_status_t net = {};
    net.backend = NET_BACKEND_ETH;
    net_usb_status_t usb = {};
    usb.error = status.last_error;
    usb.phase = usb_phase(eth, status);
    if (eth && status.driver_initialized && status.got_ip) {
        usb_connected(status, netif, &net);
    }
    board_usb_power_status_t power;
    board_usb_power_status(&power);
    usb.type_a_requested = type_a;
    usb.type_a_powered = (power.applied & BOARD_USB_TYPE_A) != 0;
    usb.power_known = power.known;
    usb.power_failed = power.failed;
    portENTER_CRITICAL(&s_mux);
    s_net = net;
    s_usb = usb;
    portEXIT_CRITICAL(&s_mux);
}
static void usb_task(void *)
{
    bool type_a_host = false;
    int64_t next_eth_retry = 0;
    for (;;) {
        const bool stopping = s_stopping.load();
        const bool eth = !stopping && s_eth_wanted.load();
        const bool type_a = !stopping && s_type_a_wanted.load();
        type_a_follow(type_a, &type_a_host);
        if (!eth) {
            s_manager.SetEnabled(false);
        } else if (!s_manager.IsActive() && esp_timer_get_time() >= next_eth_retry) {
            s_manager.SetEnabled(true);
            next_eth_retry = esp_timer_get_time() + 5000000;
        }
        aether::EthernetStatus status;
        if (s_manager.ReadStatus(&status)) {
            usb_publish(eth, type_a, status);
        }
        if (stopping && !s_manager.IsActive() && !type_a_host) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    s_task_up.store(false);
    vTaskDelete(nullptr);
}

extern "C" bool svc_net_start(void)
{
    if (s_available.load()) {
        return true;
    }
    auto result = esp_netif_init();
    if (result != ESP_OK && result != ESP_ERR_INVALID_STATE) {
        return false;
    }
    result = esp_event_loop_create_default();
    if (result != ESP_OK && result != ESP_ERR_INVALID_STATE) {
        return false;
    }
    s_eth_wanted.store(os_svc_enabled(OS_SVC_ETH, OS_SVC_ETH_DFLT));
    s_type_a_wanted.store(os_svc_enabled("usb_type_a", false));
    s_task_up.store(true);
    if (xTaskCreate(usb_task, "usb_control", 4096, nullptr, 3, nullptr) != pdPASS) {
        s_task_up.store(false);
        return false;
    }
    board_usb_power_set_shutdown(svc_net_usb_stop);
    s_available.store(true);
    return true;
}
extern "C" bool svc_net_available(void)
{
    return s_available.load();
}
extern "C" bool svc_net_eth_enabled(void)
{
    return os_svc_enabled(OS_SVC_ETH, OS_SVC_ETH_DFLT);
}
extern "C" void svc_net_eth_enable(bool on)
{
    os_svc_set_enabled(OS_SVC_ETH, on);
    if (!s_stopping.load()) {
        s_eth_wanted.store(on);
    }
}
extern "C" bool svc_net_eth_status(net_status_t *out)
{
    if (!out) {
        return false;
    }
    portENTER_CRITICAL(&s_mux);
    *out = s_net;
    portEXIT_CRITICAL(&s_mux);
    if (!s_available.load() || !s_eth_wanted.load() || s_stopping.load()) {
        *out = {};
        return false;
    }
    return true;
}
extern "C" esp_netif_t *svc_net_eth_netif(void)
{
    return s_available.load() && s_eth_wanted.load() && !s_stopping.load() ? s_netif.load() : nullptr;
}
extern "C" void svc_net_get(net_status_t *out)
{
    if (!out) {
        return;
    }
    if (svc_net_eth_status(out) && out->connected) {
        return;
    }
    *out = {};
    svc_net_wifi_status(out);
}
extern "C" void svc_net_hostname(char *out, size_t cap)
{
    if (!out || !cap) {
        return;
    }
    size_t n = 0;
    for (const char *p = os_setup_device_name(); *p && n + 1 < cap; ++p) {
        char c = *p;
        if (c >= 'A' && c <= 'Z') {
            c += 'a' - 'A';
        }
        if (c == ' ') {
            c = '-';
        }
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-') {
            out[n++] = c;
        }
    }
    out[n] = 0;
}
extern "C" void svc_net_usb_status(net_usb_status_t *out)
{
    if (!out) {
        return;
    }
    portENTER_CRITICAL(&s_mux);
    *out = s_usb;
    portEXIT_CRITICAL(&s_mux);
}
extern "C" bool svc_net_usb_power_enabled(void)
{
    return os_svc_enabled("usb_type_a", false);
}
extern "C" void svc_net_usb_power_enable(bool on)
{
    os_svc_set_enabled("usb_type_a", on);
    if (!s_stopping.load()) {
        s_type_a_wanted.store(on);
    }
}
extern "C" bool svc_net_usb_stop(void)
{
    s_stopping.store(true);
    for (unsigned waited = 0; waited < 6000; waited += 20) {
        if (!s_task_up.load() && aether::usb_host_service::Idle()) {
            return true;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    return false;
}
