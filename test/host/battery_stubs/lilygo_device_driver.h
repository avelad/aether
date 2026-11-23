#pragma once
#include "chip/i2c/axp517.h"
#include "battery_test_pmu.h"

namespace lilygo_device_driver
{
class BatteryTestDriver
{
public:
    struct Chips {
        std::unique_ptr<cpp_bus_driver::Axp517> axp517;
    } chips;
    struct BatteryInfo {
        uint16_t capacity_mah = 1000;
        const cpp_bus_driver::Axp517Sink::Config *default_pd_config = nullptr;
    } info;
    bool ready = true, init_ok = true, external_pack = false;
    int init_calls = 0;
    BatteryTestDriver()
    {
        chips.axp517 = std::make_unique<cpp_bus_driver::Axp517>(nullptr);
    }
    static BatteryTestDriver &GetInstance()
    {
        static BatteryTestDriver driver;
        return driver;
    }
    bool IsAxp517Ready() const
    {
        return ready && chips.axp517 != nullptr;
    }
    bool InitAxp517()
    {
        ++init_calls;
        ready = init_ok;
        return ready;
    }
    Chips &chip()
    {
        return chips;
    }
    const BatteryInfo &battery_info() const
    {
        return info;
    }
#if defined(CONFIG_LILYGO_DEVICE_DRIVER_DEVICE_VERSION_V2)
    bool IsExternalBatterySelected() const
    {
        return external_pack;
    }
#endif
};
using TDisplayP4Driver = BatteryTestDriver;
using TDisplayP4AirDriver = BatteryTestDriver;
} // namespace lilygo_device_driver
