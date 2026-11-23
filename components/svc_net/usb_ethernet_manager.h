#pragma once
#include <functional>
#include <memory>
#include "esp_netif.h"
namespace aether
{
struct EthernetStatus {
    bool got_ip = false, running = false, link_up = false;
    bool init_task_running = false, driver_initialized = false, start_failed = false;
    uint32_t ip_address = 0, netmask = 0, gateway = 0;
    esp_err_t last_error = ESP_OK;
};
struct UsbEthernetState;
class UsbEthernetManager final
{
public:
    using PowerControl = std::function<bool(bool)>;
    explicit UsbEthernetManager(PowerControl power_control);
    ~UsbEthernetManager();
    bool SetEnabled(bool enabled);
    bool ReadStatus(EthernetStatus *status) const;
    bool IsActive() const;
    esp_netif_t *Netif() const;

private:
    std::unique_ptr<UsbEthernetState> state_;
};
} // namespace aether
