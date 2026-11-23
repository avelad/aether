/* Exercise the production event task. Configuration answers come from the
 * RTL8152B configuration selection in LILYGO's firmware; lifecycle expectations
 * come from IDF 5.5.5's USB Host Library client/device ownership contract. */
#include "usb_host_service.h"
#include "usb/usb_host.h"
#include "freertos/task.h"
#include <atomic>
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <thread>
#include <vector>

struct Task {
    std::mutex mutex;
    std::condition_variable changed;
    uint32_t notification = 0;
    std::thread thread;
};
static thread_local Task *current;
static std::vector<Task *> tasks;
static std::atomic<unsigned> clients{0}, installed{0}, uninstalled{0}, pumps{0};
static bool create_ok = true, install_ok = true;
static usb_host_config_t configuration;
struct TaskExit {
};

int xTaskCreate(
    TaskFunction_t function, const char *, uint32_t stack, void *, uint32_t priority, TaskHandle_t *out)
{
    assert(stack == 4096 && priority == 5);
    if (!create_ok) {
        return 0;
    }
    auto *task = new Task;
    tasks.push_back(task);
    *out = task;
    task->thread = std::thread([task, function] {
        current = task;
        try {
            function(nullptr);
        } catch (TaskExit &) {
        }
    });
    return pdPASS;
}
void vTaskDelete(TaskHandle_t)
{
    throw TaskExit{};
}
void vTaskDelay(TickType_t)
{
    std::this_thread::sleep_for(std::chrono::microseconds(100));
}
int xTaskNotifyWait(uint32_t, uint32_t, uint32_t *value, TickType_t)
{
    std::unique_lock<std::mutex> lock(current->mutex);
    current->changed.wait(lock, [] { return current->notification != 0; });
    *value = current->notification;
    return 1;
}
int xTaskNotify(TaskHandle_t handle, uint32_t value, int)
{
    auto *task = static_cast<Task *>(handle);
    std::lock_guard<std::mutex> lock(task->mutex);
    task->notification = value;
    task->changed.notify_all();
    return 1;
}
esp_err_t usb_host_install(const usb_host_config_t *config)
{
    configuration = *config;
    if (!install_ok) {
        return ESP_FAIL;
    }
    ++installed;
    return ESP_OK;
}
esp_err_t usb_host_uninstall()
{
    ++uninstalled;
    return ESP_OK;
}
esp_err_t usb_host_lib_handle_events(TickType_t, uint32_t *flags)
{
    *flags = 0; /* Cleanup must also work without a one-shot ALL_FREE event. */
    ++pumps;
    vTaskDelay(1);
    return ESP_OK;
}
esp_err_t usb_host_lib_info(usb_host_lib_info_t *info)
{
    info->num_clients = clients;
    return ESP_OK;
}
esp_err_t usb_host_device_free_all()
{
    return clients ? ESP_ERR_INVALID_STATE : ESP_OK;
}
static void wait_idle()
{
    for (int i = 0; i < 10000 && !aether::usb_host_service::Idle(); ++i) {
        vTaskDelay(1);
    }
    assert(aether::usb_host_service::Idle());
}
int main()
{
    using namespace aether::usb_host_service;
    assert(Release() == ESP_ERR_INVALID_STATE);
    create_ok = false;
    assert(Acquire() == ESP_ERR_NO_MEM && Idle());
    create_ok = true;
    install_ok = false;
    assert(Acquire() == ESP_FAIL && Idle());
    install_ok = true;
    assert(Acquire() == ESP_OK);
    uint8_t value = 0;
    usb_device_desc_t ethernet{0x0bda, 0x8152, 2};
    usb_device_desc_t hub{0x05e3, 0x0610, 1};
    assert(configuration.enum_filter_cb(&ethernet, &value) && value == 2);
    assert(configuration.enum_filter_cb(&hub, &value) && value == 1);
    ethernet.bNumConfigurations = 1;
    assert(!configuration.enum_filter_cb(&ethernet, &value));
    assert(!configuration.enum_filter_cb(nullptr, &value));
    assert(!configuration.enum_filter_cb(&hub, nullptr));
    assert(Acquire() == ESP_OK && installed == 1);
    assert(Release() == ESP_OK && !Idle() && uninstalled == 0);
    clients = 1;
    assert(Release() == ESP_ERR_TIMEOUT && !Idle());
    const unsigned events_before = pumps;
    for (int i = 0; i < 20; ++i) {
        vTaskDelay(1);
    }
    assert(pumps > events_before); /* Timeout retains a live event pump. */
    assert(Acquire() == ESP_ERR_INVALID_STATE);
    clients = 0;
    wait_idle();
    assert(uninstalled == 1);
    assert(Acquire() == ESP_OK && installed == 2);
    assert(Release() == ESP_OK);
    wait_idle();
    for (auto *task : tasks) {
        task->thread.join();
        delete task;
    }
    puts("USB host: ECM config, shared ownership, rollback, deferred cleanup and restart pass");
}
