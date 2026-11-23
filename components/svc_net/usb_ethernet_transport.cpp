/* SPDX-License-Identifier: GPL-3.0-or-later
 * Adapted from Xinyuan-LilyGO/lilygobox-espidf (LILYGO_L).
 * Hardware topology, configuration selection and teardown follow that source.
 */
#include "usb_ethernet_transport.h"

#include <atomic>
#include <mutex>

#include "usb_log.h"
#include "esp_err.h"
#include "freertos/task.h"
#include "usb/usb_host.h"

extern "C" esp_err_t __real_usb_host_client_register(
    const usb_host_client_config_t *config, usb_host_client_handle_t *client_ret);
extern "C" esp_err_t __real_usb_host_transfer_submit(usb_transfer_t *transfer);
extern "C" esp_err_t __real_usb_host_client_handle_events(
    usb_host_client_handle_t client, TickType_t timeout_ticks);

namespace
{

constexpr uint16_t kBoardHubVid = 0x05E3;
constexpr uint16_t kBoardHubPid = 0x0610;

constexpr uint8_t kOnboardPort = 2;
std::atomic<bool> s_device_events_cancelled{false};

std::atomic<TaskHandle_t> s_installing_task{nullptr};
std::atomic<usb_device_handle_t> s_selected_device{nullptr};
std::atomic<bool> s_device_events_enabled{false};
std::atomic<bool> s_device_scan_pending{false};
std::atomic<usb_host_client_handle_t> s_cdc_client{nullptr};
const iot_eth_driver_t *s_ecm_driver = nullptr;
uint8_t s_selected_address = 0;
usb_host_client_event_cb_t s_cdc_callback = nullptr;
void *s_cdc_callback_arg = nullptr;
std::mutex s_device_event_mutex;
std::mutex s_control_request_mutex;

esp_err_t GetBoardHubPort(usb_device_handle_t device, uint8_t *port)
{
    for (int depth = 0; depth < 7; ++depth) {
        usb_device_info_t info = {};
        esp_err_t result = usb_host_device_info(device, &info);
        if (result != ESP_OK) {
            aether::LogMessage(aether::LogLevel::kError, __FILE__, __LINE__,
                "Read USB device topology failed: %s\n", esp_err_to_name(result));
            return result;
        }
        if (info.parent.dev_hdl == nullptr) {
            return ESP_ERR_NOT_FOUND;
        }

        usb_device_info_t parent_info = {};
        result = usb_host_device_info(info.parent.dev_hdl, &parent_info);
        if (result != ESP_OK) {
            aether::LogMessage(aether::LogLevel::kError, __FILE__, __LINE__,
                "Read parent USB device topology failed: %s\n", esp_err_to_name(result));
            return result;
        }
        if (parent_info.parent.dev_hdl == nullptr) {
            const usb_device_desc_t *descriptor = nullptr;
            result = usb_host_get_device_descriptor(info.parent.dev_hdl, &descriptor);
            if (result != ESP_OK) {
                aether::LogMessage(aether::LogLevel::kError, __FILE__, __LINE__,
                    "Read root hub descriptor failed: %s\n", esp_err_to_name(result));
                return result;
            }
            if (descriptor->bDeviceClass != USB_CLASS_HUB || descriptor->idVendor != kBoardHubVid ||
                descriptor->idProduct != kBoardHubPid) {
                return ESP_ERR_NOT_SUPPORTED;
            }
            *port = info.parent.port_num;
            return ESP_OK;
        }
        device = info.parent.dev_hdl;
    }
    return ESP_ERR_NOT_SUPPORTED;
}

void SelectedDeviceEvent(const usb_host_client_event_msg_t *event, void *arg)
{
    (void)arg;
    std::unique_lock<std::mutex> lock(s_device_event_mutex, std::defer_lock);
    while (!lock.try_lock()) {
        if (s_device_events_cancelled.load()) {
            return;
        }
        vTaskDelay(pdMS_TO_TICKS(1));
    }
    if (s_device_events_cancelled.load()) {
        return;
    }
    if (event->event == USB_HOST_CLIENT_EVENT_NEW_DEV) {
        while (!s_device_events_enabled.load() && !s_device_events_cancelled.load()) {
            vTaskDelay(pdMS_TO_TICKS(10));
        }
        if (s_device_events_cancelled.load()) {
            return;
        }

        if (event->new_dev.address == s_selected_address) {
            return;
        }
        usb_device_handle_t device = nullptr;
        const esp_err_t open_result =
            usb_host_device_open(s_cdc_client.load(), event->new_dev.address, &device);
        if (open_result != ESP_OK) {
            const auto level = open_result == ESP_ERR_NOT_FOUND || open_result == ESP_ERR_INVALID_STATE
                                   ? aether::LogLevel::kWarning
                                   : aether::LogLevel::kError;
            aether::LogMessage(level, __FILE__, __LINE__, "Open USB device %u for filtering failed: %s\n",
                event->new_dev.address, esp_err_to_name(open_result));
            return;
        }

        const usb_device_desc_t *descriptor = nullptr;
        esp_err_t result = usb_host_get_device_descriptor(device, &descriptor);
        uint8_t port = 0;
        bool selected = false;
        bool is_rtl8152 = false;
        if (result == ESP_OK && descriptor->bDeviceClass != USB_CLASS_HUB) {
            is_rtl8152 = descriptor->idVendor == 0x0BDA && descriptor->idProduct == 0x8152;
            result = GetBoardHubPort(device, &port);
            selected = is_rtl8152 && result == ESP_OK && port == kOnboardPort;
            aether::LogMessage(aether::LogLevel::kInfo, __FILE__, __LINE__,
                "%s USB device: address=%u, VID:%04X PID:%04X, "
                "board hub port=%u, topology=%s\n",
                selected ? "Select Ethernet" : "Skip device", event->new_dev.address, descriptor->idVendor,
                descriptor->idProduct, port, esp_err_to_name(result));
        } else if (result != ESP_OK) {
            aether::LogMessage(aether::LogLevel::kError, __FILE__, __LINE__,
                "Read USB device descriptor failed: %s\n", esp_err_to_name(result));
        }

        if (usb_host_device_close(s_cdc_client.load(), device) != ESP_OK) {
            aether::LogMessage(
                aether::LogLevel::kError, __FILE__, __LINE__, "Close USB device after filtering failed\n");
            return;
        }
        if (!selected) {
            return;
        }
        if (is_rtl8152) {
            s_selected_device.store(device);
        }
    } else if (event->event == USB_HOST_CLIENT_EVENT_DEV_GONE) {
        usb_device_handle_t device = event->dev_gone.dev_hdl;
        if (!s_selected_device.compare_exchange_strong(device, nullptr)) {
            return;
        }
        s_selected_address = 0;
    }
    s_cdc_callback(event, s_cdc_callback_arg);
    if (event->event == USB_HOST_CLIENT_EVENT_NEW_DEV) {
        if (usb_ecm_get_cdc_port_handle(s_ecm_driver) != nullptr) {
            s_selected_address = event->new_dev.address;
        } else {
            s_selected_device.store(nullptr);
        }
    }
}

void ScanExistingDevices()
{
    constexpr int kMaxDeviceAddresses = 127;
    uint8_t addresses[kMaxDeviceAddresses] = {};
    int count = 0;
    const esp_err_t result = usb_host_device_addr_list_fill(kMaxDeviceAddresses, addresses, &count);
    if (result != ESP_OK) {
        aether::LogMessage(aether::LogLevel::kError, __FILE__, __LINE__,
            "Scan existing USB devices failed: %s\n", esp_err_to_name(result));
        return;
    }
    aether::LogMessage(
        aether::LogLevel::kInfo, __FILE__, __LINE__, "Ethernet scan existing USB devices: count=%d\n", count);
    for (int index = 0; index < count; ++index) {
        if (s_device_events_cancelled.load()) {
            return;
        }
        usb_host_client_event_msg_t event = {};
        event.event = USB_HOST_CLIENT_EVENT_NEW_DEV;
        event.new_dev.address = addresses[index];
        SelectedDeviceEvent(&event, nullptr);
    }
}

} // namespace

extern "C" esp_err_t __wrap_usb_host_client_register(
    const usb_host_client_config_t *config, usb_host_client_handle_t *client_ret)
{
    if (s_installing_task.load() != xTaskGetCurrentTaskHandle()) {
        return __real_usb_host_client_register(config, client_ret);
    }
    if (config == nullptr || client_ret == nullptr || config->is_synchronous ||
        config->async.client_event_callback == nullptr) {
        return ESP_ERR_INVALID_ARG;
    }

    usb_host_client_config_t filtered_config = *config;
    s_cdc_callback = config->async.client_event_callback;
    s_cdc_callback_arg = config->async.callback_arg;
    filtered_config.async.client_event_callback = SelectedDeviceEvent;
    filtered_config.async.callback_arg = nullptr;
    const esp_err_t result = __real_usb_host_client_register(&filtered_config, client_ret);
    if (result == ESP_OK) {
        s_cdc_client.store(*client_ret);
    }
    return result;
}

extern "C" esp_err_t __wrap_usb_host_client_handle_events(
    usb_host_client_handle_t client, TickType_t timeout_ticks)
{
    const esp_err_t result = __real_usb_host_client_handle_events(client, timeout_ticks);
    if (client != nullptr && client == s_cdc_client.load() && s_device_events_enabled.load() &&
        !s_device_events_cancelled.load() && s_device_scan_pending.exchange(false)) {
        ScanExistingDevices();
    }
    return result;
}

extern "C" esp_err_t __wrap_usb_host_transfer_submit(usb_transfer_t *transfer)
{
    const usb_device_handle_t device = s_selected_device.load();
    const bool is_ethernet = transfer != nullptr && device != nullptr && transfer->device_handle == device;
    if (is_ethernet && transfer->bEndpointAddress != 0 && (transfer->bEndpointAddress & 0x80) == 0) {
        transfer->flags |= USB_TRANSFER_FLAG_ZERO_PACK;
    }
    const esp_err_t result = __real_usb_host_transfer_submit(transfer);
    if (is_ethernet && result != ESP_OK) {
        aether::LogMessage(aether::LogLevel::kError, __FILE__, __LINE__,
            "Ethernet USB submit failed: endpoint=0x%02X, bytes=%d, %s\n", transfer->bEndpointAddress,
            transfer->num_bytes, esp_err_to_name(result));
    }
    return result;
}

namespace aether::usb_ethernet::internal
{

esp_err_t InstallCdc(const usbh_cdc_driver_config_t *config)
{
    s_device_events_enabled.store(false);
    s_device_events_cancelled.store(false);
    s_device_scan_pending.store(false);
    s_selected_device.store(nullptr);
    s_selected_address = 0;
    s_ecm_driver = nullptr;
    s_installing_task.store(xTaskGetCurrentTaskHandle());
    const esp_err_t result = usbh_cdc_driver_install(config);
    s_installing_task.store(nullptr);
    return result;
}

esp_err_t EnableDeviceEvents(const iot_eth_driver_t *driver)
{
    const usb_host_client_handle_t client = s_cdc_client.load();
    if (driver == nullptr || client == nullptr) {
        return ESP_ERR_INVALID_STATE;
    }
    s_ecm_driver = driver;
    s_device_scan_pending.store(true);
    s_device_events_enabled.store(true);

    return usb_host_client_unblock(client);
}

void CancelDeviceEvents()
{
    s_device_events_cancelled.store(true);
    s_device_scan_pending.store(false);

    std::lock_guard<std::mutex> lock(s_device_event_mutex);
}

esp_err_t CloseEcmPort(const iot_eth_driver_t *driver)
{
    std::lock_guard<std::mutex> event_lock(s_device_event_mutex);
    std::lock_guard<std::mutex> request_lock(s_control_request_mutex);
    const auto port = usb_ecm_get_cdc_port_handle(driver);
    if (port == nullptr) {
        return ESP_OK;
    }

    const esp_err_t result = usbh_cdc_port_close(port);
    return result == ESP_ERR_INVALID_ARG ? ESP_OK : result;
}

void ResetTransport()
{
    s_selected_device.store(nullptr);
    s_selected_address = 0;
    s_ecm_driver = nullptr;
    s_device_scan_pending.store(false);
    s_device_events_enabled.store(false);
    s_cdc_client.store(nullptr);
    s_cdc_callback = nullptr;
    s_cdc_callback_arg = nullptr;
}

bool DevicePresent()
{
    return s_selected_device.load() != nullptr;
}

} // namespace aether::usb_ethernet::internal

namespace
{

constexpr uint8_t kClassInterfaceOut = 0x21;
constexpr uint8_t kSetEthernetPacketFilter = 0x43;
constexpr uint16_t kDefaultPacketFilter = 0x000E;
constexpr uint16_t kPromiscuousPacketFilter = 0x0001;
std::atomic<bool> promiscuous_mode_enabled{false};

} // namespace

namespace aether::usb_ethernet::internal
{

void EnableEcmPromiscuousMode(bool enabled)
{
    promiscuous_mode_enabled.store(enabled);
}

} // namespace aether::usb_ethernet::internal

extern "C" esp_err_t __real_usbh_cdc_send_custom_request(usbh_cdc_port_handle_t cdc_port_handle,
    uint8_t bm_request_type, uint8_t request, uint16_t value, uint16_t index, uint16_t length, uint8_t *data);

extern "C" esp_err_t __wrap_usbh_cdc_send_custom_request(usbh_cdc_port_handle_t cdc_port_handle,
    uint8_t bm_request_type, uint8_t request, uint16_t value, uint16_t index, uint16_t length, uint8_t *data)
{
    std::lock_guard<std::mutex> lock(s_control_request_mutex);
    if (s_device_events_cancelled.load()) {
        return ESP_ERR_INVALID_STATE;
    }
    const bool override_filter = promiscuous_mode_enabled.load() && cdc_port_handle != nullptr &&
                                 bm_request_type == kClassInterfaceOut &&
                                 request == kSetEthernetPacketFilter && value == kDefaultPacketFilter &&
                                 length == 0 && data == nullptr;
    if (override_filter) {
        value |= kPromiscuousPacketFilter;
    }
    const esp_err_t result = __real_usbh_cdc_send_custom_request(
        cdc_port_handle, bm_request_type, request, value, index, length, data);
    if (override_filter) {
        if (result == ESP_OK) {
            aether::LogMessage(aether::LogLevel::kInfo, __FILE__, __LINE__,
                "ECM packet filter=0x%04X, interface=%u (software MAC)\n", static_cast<unsigned>(value),
                static_cast<unsigned>(index));
        } else {
            aether::LogMessage(aether::LogLevel::kError, __FILE__, __LINE__,
                "Set ECM packet filter=0x%04X, interface=%u failed: %s\n", static_cast<unsigned>(value),
                static_cast<unsigned>(index), esp_err_to_name(result));
        }
    }
    return result;
}
