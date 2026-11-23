#pragma once
#include "chip/i2c/axp517.h"
#include <vector>

struct BatteryTestPmu {
    using Pmu = cpp_bus_driver::Axp517;
    Pmu::Status status;
    Pmu::CcStatus cc;
    Pmu::PdMessage rx;
    std::vector<Pmu::PdMessage> tx;
    uint16_t voltage = 4000, cycles = 42, input_voltage = 5000, tcpc_voltage = 5000;
    uint16_t charge_limit = 512, input_limit = 2000, alerts = 0, negotiated_voltage = 5000;
    uint8_t percent = 50, health = 90, receive_mask = 0;
    float current = -300.25f, temperature = -12.5f;
    bool status_ok = true, voltage_ok = true, percent_ok = true, current_ok = true;
    bool health_ok = true, cycles_ok = true, temperature_ok = true;
    bool configure_ok = true, enable_ok = true, write_ok = true;
    int reads = 0, hard_resets = 0, setups = 0, level_reads = 0;
    Pmu::ChargeProfile profile;
    BatteryTestPmu()
    {
        status.battery_present = true;
        status.charge = Pmu::ChargeStatus::kNotCharging;
    }
};
extern BatteryTestPmu test_pmu;
