/* SPDX-License-Identifier: GPL-3.0-or-later
 * Adapted from Xinyuan-LilyGO/lilygobox-espidf (LILYGO_L).
 * Hardware topology, configuration selection and teardown follow that source.
 */
#include "usb_host_service.h"

#include <atomic>
#include <cstdint>
#include <mutex>

#include "usb_log.h"
#include "esp_intr_alloc.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#include "usb/usb_host.h"

namespace aether::usb_host_service
{
namespace
{
std::mutex mutex;
unsigned users = 0;
std::atomic<bool> installed{false};
std::atomic<bool> stopping{false};

#if defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4) && \
    defined(CONFIG_LILYGO_DEVICE_DRIVER_DEVICE_VERSION_V2)
#if !CONFIG_USB_HOST_ENABLE_ENUM_FILTER_CALLBACK || !CONFIG_USB_HOST_HUBS_SUPPORTED
#error "P4 V2 Ethernet requires USB Host hubs and enumeration filter callback"
#endif

bool SelectConfiguration(const usb_device_desc_t *descriptor, uint8_t *value)
{
    if (descriptor == nullptr || value == nullptr) {
        return false;
    }
    if (descriptor->idVendor == 0x0BDA && descriptor->idProduct == 0x8152) {
        if (descriptor->bNumConfigurations < 2) {
            return false;
        }
        *value = 2;
    } else {
        *value = 1;
    }
    return true;
}
#endif

void HostTask(void *)
{
    uint32_t ready = 0;
    xTaskNotifyWait(0, UINT32_MAX, &ready, portMAX_DELAY);
    if (ready != 1) {
        vTaskDelete(nullptr);
        return;
    }
    while (true) {
        uint32_t flags = 0;
        usb_host_lib_handle_events(pdMS_TO_TICKS(20), &flags);
        if (!stopping.load()) {
            continue;
        }

        usb_host_lib_info_t info = {};
        if (usb_host_lib_info(&info) != ESP_OK || info.num_clients != 0) {
            continue;
        }
        const esp_err_t result = usb_host_device_free_all();
        if (result == ESP_OK && usb_host_uninstall() == ESP_OK) {
            installed.store(false);
            break;
        }
    }
    vTaskDelete(nullptr);
}
} // namespace

esp_err_t Acquire()
{
    std::lock_guard<std::mutex> lock(mutex);
    if (installed.load() && stopping.load()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!installed.load()) {
        TaskHandle_t task = nullptr;
        if (xTaskCreate(HostTask, "usb_host", 4096, nullptr, 5, &task) != pdPASS) {
            return ESP_ERR_NO_MEM;
        }
        usb_host_config_t config = {};
        config.intr_flags = ESP_INTR_FLAG_LEVEL1;
#if defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4) && \
    defined(CONFIG_LILYGO_DEVICE_DRIVER_DEVICE_VERSION_V2)
        config.enum_filter_cb = SelectConfiguration;
#endif
        const esp_err_t result = usb_host_install(&config);
        if (result != ESP_OK) {
            xTaskNotify(task, 2, eSetValueWithOverwrite);
            return result;
        }
        stopping.store(false);
        installed.store(true);
        xTaskNotify(task, 1, eSetValueWithOverwrite);
    }
    ++users;
    return ESP_OK;
}

esp_err_t Release()
{
    std::lock_guard<std::mutex> lock(mutex);
    if (users == 0) {
        return ESP_ERR_INVALID_STATE;
    }
    if (--users != 0) {
        return ESP_OK;
    }
    stopping.store(true);
    for (unsigned elapsed = 0; elapsed < 3000; elapsed += 20) {
        if (!installed.load()) {
            return ESP_OK;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }

    LogMessage(LogLevel::kWarning, __FILE__, __LINE__, "USB Host shutdown is still pending\n");
    return ESP_ERR_TIMEOUT;
}

bool Idle()
{
    return !installed.load();
}
} // namespace aether::usb_host_service
