#pragma once
#include <memory>
#include <stdint.h>

namespace cpp_bus_driver {
class Axp517 {
 public:
    enum class ChargeStatus {
        kTrickleCharge, kPrecharge, kConstantCurrent, kConstantVoltage,
        kChargeDone, kNotCharging, kInvalid
    };
    struct Status {
        bool battery_present = true;
        bool vbus_good = false;
        ChargeStatus charge = ChargeStatus::kNotCharging;
    };
    Status status;
    uint16_t voltage = 4000, cycles = 42;
    uint8_t percent = 50, health = 90;
    float current = -300.25f, temperature = -12.5f;
    bool status_ok = true, voltage_ok = true, percent_ok = true, current_ok = true;
    bool health_ok = true, cycles_ok = true, temperature_ok = true;
    int reads = 0;

    bool GetStatus(Status &out) { ++reads; out = status; return status_ok; }
    bool GetBatteryVoltage(uint16_t &out) { ++reads; out = voltage; return voltage_ok; }
    bool GetBatteryLevel(uint8_t &out) { ++reads; out = percent; return percent_ok; }
    bool GetBatteryCurrent(float &out) { ++reads; out = current; return current_ok; }
    bool GetBatterySoh(uint8_t &out) { ++reads; out = health; return health_ok; }
    bool GetCycleCount(uint16_t &out) { ++reads; out = cycles; return cycles_ok; }
    bool GetBatteryTemperature(float &out) {
        ++reads; out = temperature; return temperature_ok;
    }
};
}

namespace lilygo_device_driver {
class BatteryTestDriver {
 public:
    struct Chips { std::unique_ptr<cpp_bus_driver::Axp517> axp517; } chips;
    struct BatteryInfo { uint16_t capacity_mah = 1000; } info;
    bool ready = true, init_ok = true, external_pack = false;
    int init_calls = 0;
    BatteryTestDriver() { chips.axp517 = std::make_unique<cpp_bus_driver::Axp517>(); }
    static BatteryTestDriver &GetInstance() {
        static BatteryTestDriver driver;
        return driver;
    }
    bool IsAxp517Ready() const { return ready && chips.axp517 != nullptr; }
    bool InitAxp517() { ++init_calls; ready = init_ok; return ready; }
    Chips &chip() { return chips; }
    const BatteryInfo &battery_info() const { return info; }
#if defined(CONFIG_LILYGO_DEVICE_DRIVER_DEVICE_VERSION_V2)
    bool IsExternalBatterySelected() const { return external_pack; }
#endif
};
using TDisplayP4Driver = BatteryTestDriver;
using TDisplayP4AirDriver = BatteryTestDriver;
}
