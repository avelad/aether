/* SPDX-License-Identifier: GPL-3.0-or-later
 * Adapted from Xinyuan-LilyGO/lilygobox-espidf (LILYGO_L).
 * Hardware topology, configuration selection and teardown follow that source.
 */
#include "usb_ethernet_manager.h"

#include <atomic>
#include <cstdlib>
#include <mutex>
#include <utility>

#include "usb_log.h"
#include "esp_event.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "usb_ethernet_transport.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "usb_host_service.h"
#include "svc_net.h"
#include "iot_eth.h"
#include "iot_usbh_ecm.h"

namespace aether
{
namespace transport = usb_ethernet::internal;
namespace
{
ESP_EVENT_DEFINE_BASE(USB_ETH_DRAIN_EVENT);
}

struct EthernetNetifDriver : esp_netif_driver_base_t {
    UsbEthernetState *owner = nullptr;
};

struct UsbEthernetState {
    explicit UsbEthernetState(UsbEthernetManager::PowerControl control) : power_control(std::move(control))
    {
    }

    UsbEthernetManager::PowerControl power_control;
    std::mutex control_mutex;
    std::mutex status_mutex;
    std::atomic<bool> requested{false};
    std::atomic<bool> active{false};
    EthernetStatus status;
    EthernetNetifDriver netif_driver = {};
    iot_eth_handle_t handle = nullptr;
    iot_eth_driver_t *ecm_driver = nullptr;
    esp_event_handler_instance_t ethernet_events = nullptr;
    esp_event_handler_instance_t ip_events = nullptr;
    bool host_acquired = false;
    bool cdc_installed = false;
    bool driver_started = false;

    bool netif_started = false;
    bool link_connected = false;
};

namespace
{

void ClearAddress(EthernetStatus &status)
{
    status.got_ip = false;
    status.ip_address = 0;
    status.netmask = 0;
    status.gateway = 0;
}

void SetFailure(UsbEthernetState &state, esp_err_t error)
{
    std::lock_guard<std::mutex> lock(state.status_mutex);
    state.status.start_failed = true;
    state.status.last_error = error;
    LogMessage(
        LogLevel::kError, __FILE__, __LINE__, "Ethernet operation failed: %s\n", esp_err_to_name(error));
}

esp_err_t ReceiveFrame(iot_eth_handle_t, uint8_t *buffer, size_t length, void *context)
{
    return esp_netif_receive(static_cast<esp_netif_t *>(context), buffer, length, nullptr);
}

void FreeFrame(void *, void *buffer)
{
    std::free(buffer);
}

esp_err_t AttachNetif(esp_netif_t *netif, void *args)
{
    auto *state = static_cast<EthernetNetifDriver *>(static_cast<esp_netif_driver_base_t *>(args))->owner;
    state->netif_driver.netif = netif;
    esp_netif_driver_ifconfig_t config = {};
    config.handle = state->handle;
    config.transmit = iot_eth_transmit;
    config.driver_free_rx_buffer = FreeFrame;
  /* ECM already accepts multicast; esp-netif may request an IGMP filter. */
    config.driver_set_mac_filter = [](void *, const uint8_t *, size_t, bool) -> esp_err_t { return ESP_OK; };
    esp_err_t result = esp_netif_set_driver_config(netif, &config);
    if (result == ESP_OK) {
        result = iot_eth_update_input_path(state->handle, ReceiveFrame, netif);
    }
    return result;
}

void ConnectNetif(UsbEthernetState &state)
{
    if (state.netif_started && state.link_connected && state.requested.load()) {
        esp_netif_action_connected(
            state.netif_driver.netif, IOT_ETH_EVENT, IOT_ETH_EVENT_CONNECTED, &state.handle);
    }
}

void EthernetEvent(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    auto &state = *static_cast<UsbEthernetState *>(arg);
    if (data == nullptr) {
        return;
    }
    std::lock_guard<std::mutex> lock(state.status_mutex);
    if (base == IP_EVENT) {
        if (id == IP_EVENT_ETH_GOT_IP) {
            const auto *event = static_cast<ip_event_got_ip_t *>(data);
            if (event->esp_netif != state.netif_driver.netif || !state.requested.load() ||
                !state.netif_started || !state.link_connected) {
                return;
            }
            state.status.got_ip = true;
            state.status.ip_address = event->ip_info.ip.addr;
            state.status.netmask = event->ip_info.netmask.addr;
            state.status.gateway = event->ip_info.gw.addr;
            LogMessage(LogLevel::kInfo, __FILE__, __LINE__, "RTL8152B got IP: " IPSTR "\n",
                IP2STR(&event->ip_info.ip));
        } else if (id == IP_EVENT_ETH_LOST_IP &&
                   static_cast<ip_event_got_ip_t *>(data)->esp_netif == state.netif_driver.netif) {
            ClearAddress(state.status);
        }
        return;
    }
    if (base != IOT_ETH_EVENT || *static_cast<iot_eth_handle_t *>(data) != state.handle) {
        return;
    }
    switch (id) {
    case IOT_ETH_EVENT_START:
        if (!state.requested.load()) {
            break;
        }
        esp_netif_action_start(state.netif_driver.netif, base, id, data);
        state.netif_started = true;
        state.status.running = true;
        ConnectNetif(state);
        break;
    case IOT_ETH_EVENT_CONNECTED:
        state.link_connected = true;
        state.status.link_up = true;
        ClearAddress(state.status);
        ConnectNetif(state);
        break;
    case IOT_ETH_EVENT_DISCONNECTED:
        state.link_connected = false;
        state.status.link_up = false;
        ClearAddress(state.status);
        if (state.netif_started) {
            esp_netif_action_disconnected(state.netif_driver.netif, base, id, data);
        }
        break;
    case IOT_ETH_EVENT_STOP:
        esp_netif_action_stop(state.netif_driver.netif, base, id, data);
        state.netif_started = false;
        state.link_connected = false;
        state.status.running = false;
        state.status.link_up = false;
        ClearAddress(state.status);
        break;
    default:
        break;
    }
}

esp_err_t Initialize(UsbEthernetState &state)
{
    esp_err_t result = esp_netif_init();
    if (result != ESP_OK && result != ESP_ERR_INVALID_STATE) {
        return result;
    }
    result = esp_event_loop_create_default();
    if (result != ESP_OK && result != ESP_ERR_INVALID_STATE) {
        return result;
    }
    result = usb_host_service::Acquire();
    if (result != ESP_OK) {
        return result;
    }
    state.host_acquired = true;
    transport::EnableEcmPromiscuousMode(true);
    const usbh_cdc_driver_config_t cdc_config = {
        .task_stack_size = 4096,
        .task_priority = 5,
        .task_coreid = tskNO_AFFINITY,
        .skip_init_usb_host_driver = true,
    };
    result = transport::InstallCdc(&cdc_config);
    if (result != ESP_OK) {
        return result;
    }
    state.cdc_installed = true;

    static usb_device_match_id_t matches[2] = {};
    matches[0].match_flags = USB_DEVICE_ID_MATCH_VID_PID;
    matches[0].idVendor = 0x0BDA;
    matches[0].idProduct = 0x8152;
    iot_usbh_ecm_config_t ecm_config = {};
    ecm_config.match_id_list = matches;
    iot_eth_driver_t *driver = nullptr;
    result = iot_eth_new_usb_ecm(&ecm_config, &driver);
    if (result != ESP_OK) {
        return result;
    }
    iot_eth_config_t eth_config = {};
    eth_config.driver = driver;
    LogMessage(LogLevel::kInfo, __FILE__, __LINE__, "Ethernet CDC ready; installing ECM driver\n");
    result = iot_eth_install(&eth_config, &state.handle);
    if (result != ESP_OK) {
        std::free(driver);
        return result;
    }
    state.ecm_driver = driver;
    LogMessage(LogLevel::kInfo, __FILE__, __LINE__, "Ethernet ECM installed; creating network interface\n");

    esp_netif_inherent_config_t inherent = ESP_NETIF_INHERENT_DEFAULT_ETH();
    inherent.if_key = "ETH_DEF";
    inherent.if_desc = "rtl8152b";
    inherent.route_prio = 50;
    const esp_netif_config_t netif_config = {
        .base = &inherent,
        .driver = nullptr,
        .stack = ESP_NETIF_NETSTACK_DEFAULT_ETH,
    };
    if (!state.netif_driver.netif) {
        state.netif_driver.netif = esp_netif_new(&netif_config);
    }
    if (state.netif_driver.netif == nullptr) {
        return ESP_ERR_NO_MEM;
    }
    char hostname[32];
    svc_net_hostname(hostname, sizeof hostname);
    if (hostname[0]) {
        esp_netif_set_hostname(state.netif_driver.netif, hostname);
    }
    state.netif_driver.post_attach = AttachNetif;
    state.netif_driver.owner = &state;
    result = esp_netif_attach(
        state.netif_driver.netif, static_cast<esp_netif_driver_base_t *>(&state.netif_driver));
    if (result != ESP_OK) {
        return result;
    }

    uint8_t mac[6] = {};
    result = esp_efuse_mac_get_default(mac);
    if (result != ESP_OK) {
        return result;
    }

    mac[0] = static_cast<uint8_t>((mac[0] | 0x02) & 0xFE);
    result = esp_netif_set_mac(state.netif_driver.netif, mac);
    if (result != ESP_OK) {
        return result;
    }
    {
        std::lock_guard<std::mutex> lock(state.status_mutex);
    }
    result = esp_event_handler_instance_register(
        IOT_ETH_EVENT, ESP_EVENT_ANY_ID, EthernetEvent, &state, &state.ethernet_events);
    if (result != ESP_OK) {
        return result;
    }
    result = esp_event_handler_instance_register(
        IP_EVENT, ESP_EVENT_ANY_ID, EthernetEvent, &state, &state.ip_events);
    if (result != ESP_OK) {
        return result;
    }
    result = iot_eth_start(state.handle);
    if (result == ESP_OK) {
        state.driver_started = true;
        LogMessage(LogLevel::kInfo, __FILE__, __LINE__,
            "Ethernet network interface ready; enabling USB device discovery\n");
        result = transport::EnableDeviceEvents(state.ecm_driver);
    }
    return result;
}

void DrainEvent(void *arg, esp_event_base_t, int32_t, void *)
{
    xTaskNotifyGive(static_cast<TaskHandle_t>(arg));
}

void DrainEvents()
{
    esp_event_handler_instance_t instance = nullptr;
    if (esp_event_handler_instance_register(
            USB_ETH_DRAIN_EVENT, 0, DrainEvent, xTaskGetCurrentTaskHandle(), &instance) != ESP_OK) {
        return;
    }
    if (esp_event_post(USB_ETH_DRAIN_EVENT, 0, nullptr, 0, portMAX_DELAY) == ESP_OK) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    }
    esp_event_handler_instance_unregister(USB_ETH_DRAIN_EVENT, 0, instance);
}

esp_err_t Cleanup(UsbEthernetState &state)
{
    transport::CancelDeviceEvents();

    if (state.ethernet_events != nullptr) {
        esp_event_handler_instance_unregister(IOT_ETH_EVENT, ESP_EVENT_ANY_ID, state.ethernet_events);
        state.ethernet_events = nullptr;
    }
    if (state.ip_events != nullptr) {
        esp_event_handler_instance_unregister(IP_EVENT, ESP_EVENT_ANY_ID, state.ip_events);
        state.ip_events = nullptr;
    }
    if (state.netif_started) {
        esp_netif_action_stop(state.netif_driver.netif, IOT_ETH_EVENT, IOT_ETH_EVENT_STOP, &state.handle);
        state.netif_started = false;
    }
    if (state.driver_started) {
        const esp_err_t result = iot_eth_stop(state.handle);
        if (result != ESP_OK) {
            return result;
        }
        state.driver_started = false;
    }
    if (state.netif_driver.netif != nullptr) {
    /* ETH_DEF outlives each USB session: routing and mDNS retain this
     * pointer. Replace the freed transport hooks before releasing the driver. */
        static const esp_netif_driver_ifconfig_t idle = {
            .handle = (void *)&idle,
            .transmit = [](void *, void *, size_t) -> esp_err_t { return ESP_FAIL; },
            .transmit_wrap = nullptr,
            .driver_free_rx_buffer = FreeFrame,
            .driver_set_mac_filter = [](void *, const uint8_t *, size_t, bool) -> esp_err_t {
                return ESP_OK;
            },
        };
        esp_netif_set_driver_config(state.netif_driver.netif, &idle);
    }
    if (state.handle != nullptr) {
        esp_err_t result = transport::CloseEcmPort(state.ecm_driver);
        if (result != ESP_OK) {
            return result;
        }
        result = iot_eth_uninstall(state.handle);
        if (result != ESP_OK) {
            return result;
        }
        state.handle = nullptr;
        state.ecm_driver = nullptr;
    }
    if (state.cdc_installed) {
        const esp_err_t result = usbh_cdc_driver_uninstall();
        if (result != ESP_OK) {
            return result;
        }
        state.cdc_installed = false;
        transport::ResetTransport();
    }
    if (state.host_acquired) {
        const esp_err_t result = usb_host_service::Release();
        state.host_acquired = false;
        if (result != ESP_OK) {
            LogMessage(LogLevel::kWarning, __FILE__, __LINE__, "Shared USB Host release: %s\n",
                esp_err_to_name(result));
        }
    }
    transport::EnableEcmPromiscuousMode(false);
    state.link_connected = false;
    DrainEvents();
    return ESP_OK;
}

void EthernetTask(void *arg)
{
    auto &state = *static_cast<UsbEthernetState *>(arg);
    while (true) {
        {
            std::lock_guard<std::mutex> lock(state.status_mutex);
            state.status = {};
            state.status.init_task_running = true;
        }
        const bool powered = state.power_control(true);
        esp_err_t result = powered ? Initialize(state) : ESP_FAIL;
        if (result != ESP_OK) {
            SetFailure(state, result);
            std::lock_guard<std::mutex> lock(state.control_mutex);
            state.requested.store(false);
        }
        {
            std::lock_guard<std::mutex> lock(state.status_mutex);
            state.status.init_task_running = false;
            state.status.driver_initialized = result == ESP_OK && state.requested.load();
        }
        while (state.requested.load()) {
            vTaskDelay(pdMS_TO_TICKS(20));
        }

        while ((result = Cleanup(state)) != ESP_OK) {
            SetFailure(state, result);
            vTaskDelay(pdMS_TO_TICKS(100));
        }
        {
      /* Also cancel a request whose enable timed out part-way through. */
            while (!state.power_control(false)) {
                SetFailure(state, ESP_FAIL);
                vTaskDelay(pdMS_TO_TICKS(100));
            }
        }
        {
            std::lock_guard<std::mutex> lock(state.status_mutex);
            state.status.driver_initialized = false;
            state.status.running = false;
            state.status.link_up = false;
            ClearAddress(state.status);
        }
        {
            std::lock_guard<std::mutex> lock(state.control_mutex);
            if (!state.requested.load()) {
                state.active.store(false);
                break;
            }
        }
    }
    vTaskDelete(nullptr);
}
} // namespace

UsbEthernetManager::UsbEthernetManager(PowerControl power_control)
    : state_(std::make_unique<UsbEthernetState>(std::move(power_control)))
{
}

UsbEthernetManager::~UsbEthernetManager()
{
    SetEnabled(false);

    while (state_->active.load()) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    std::lock_guard<std::mutex> lock(state_->control_mutex);
}

bool UsbEthernetManager::SetEnabled(bool enabled)
{
    std::lock_guard<std::mutex> lock(state_->control_mutex);
    state_->requested.store(enabled);
    if (!enabled) {
        std::lock_guard<std::mutex> status_lock(state_->status_mutex);
        state_->status.driver_initialized = false;
        state_->status.running = false;
        ClearAddress(state_->status);
    }
    if (!enabled || state_->active.load()) {
        return true;
    }
    {
        std::lock_guard<std::mutex> status_lock(state_->status_mutex);
        state_->status = {};
        state_->status.init_task_running = true;
    }
    state_->active.store(true);
    if (xTaskCreate(EthernetTask, "usb_ethernet", 6144, state_.get(), 4, nullptr) != pdPASS) {
        state_->active.store(false);
        state_->requested.store(false);
        {
            std::lock_guard<std::mutex> status_lock(state_->status_mutex);
            state_->status.init_task_running = false;
        }
        SetFailure(*state_, ESP_ERR_NO_MEM);
        return false;
    }
    return true;
}

bool UsbEthernetManager::ReadStatus(EthernetStatus *status) const
{
    if (status == nullptr) {
        return false;
    }
    std::unique_lock<std::mutex> lock(state_->status_mutex, std::try_to_lock);
    if (!lock.owns_lock()) {
        return false;
    }
    *status = state_->status;
    return true;
}

bool UsbEthernetManager::IsActive() const
{
    return state_->active.load();
}

esp_netif_t *UsbEthernetManager::Netif() const
{
    return state_->netif_driver.netif;
}
} // namespace aether
