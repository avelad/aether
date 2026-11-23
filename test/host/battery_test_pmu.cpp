#include "battery_test_pmu.h"

BatteryTestPmu test_pmu;
namespace cpp_bus_driver
{
bool Axp517::Init(int32_t)
{
    return true;
}
bool Axp517::Deinit(bool)
{
    return true;
}
bool Axp517::GetStatus(Status &out)
{
    ++test_pmu.reads;
    out = test_pmu.status;
    return test_pmu.status_ok;
}
bool Axp517::GetBatteryVoltage(uint16_t &out)
{
    ++test_pmu.reads;
    out = test_pmu.voltage;
    return test_pmu.voltage_ok;
}
bool Axp517::GetBatteryLevel(uint8_t &out)
{
    ++test_pmu.reads;
    ++test_pmu.level_reads;
    out = test_pmu.percent;
    return test_pmu.percent_ok;
}
bool Axp517::GetBatteryCurrent(float &out)
{
    ++test_pmu.reads;
    out = test_pmu.current;
    return test_pmu.current_ok;
}
bool Axp517::GetBatterySoh(uint8_t &out)
{
    ++test_pmu.reads;
    out = test_pmu.health;
    return test_pmu.health_ok;
}
bool Axp517::GetCycleCount(uint16_t &out)
{
    ++test_pmu.reads;
    out = test_pmu.cycles;
    return test_pmu.cycles_ok;
}
bool Axp517::GetBatteryTemperature(float &out)
{
    ++test_pmu.reads;
    out = test_pmu.temperature;
    return test_pmu.temperature_ok;
}
bool Axp517::ConfigureCharging(const ChargeProfile &profile)
{
    ++test_pmu.setups;
    test_pmu.profile = profile;
    return test_pmu.configure_ok;
}
bool Axp517::SetChargeEnable(bool enable)
{
    return enable && test_pmu.enable_ok;
}
bool Axp517::SetChargeCurrent(uint16_t value)
{
    test_pmu.charge_limit = value;
    return test_pmu.write_ok;
}
bool Axp517::SetInputCurrentLimit(uint16_t value)
{
    test_pmu.input_limit = value;
    return test_pmu.write_ok;
}
bool Axp517::ApplyNegotiatedInputVoltage(uint16_t value, uint16_t)
{
    test_pmu.negotiated_voltage = value;
    return test_pmu.write_ok;
}
bool Axp517::GetCcStatus(CcStatus &out)
{
    out = test_pmu.cc;
    return true;
}
bool Axp517::SetPolarity(Polarity)
{
    return test_pmu.write_ok;
}
bool Axp517::SetPdMessageHeader(bool, bool, PdRevision)
{
    return test_pmu.write_ok;
}
bool Axp517::ClearPdAlerts(uint16_t mask)
{
    test_pmu.alerts &= ~mask;
    return test_pmu.write_ok;
}
bool Axp517::SetVbusPath(bool, bool)
{
    return test_pmu.write_ok;
}
bool Axp517::SetPdReceiveMask(uint8_t mask)
{
    test_pmu.receive_mask = mask;
    return test_pmu.write_ok;
}
bool Axp517::GetPdAlerts(uint16_t &out)
{
    out = test_pmu.alerts;
    return true;
}
bool Axp517::ReceivePdMessage(PdMessage &out)
{
    out = test_pmu.rx;
    test_pmu.alerts &= ~4;
    return true;
}
bool Axp517::TransmitPdMessage(PdTransmitType type, const PdMessage *message, PdRevision)
{
    if (type == PdTransmitType::kHardReset) {
        ++test_pmu.hard_resets;
    }
    if (message) {
        test_pmu.tx.push_back(*message);
    }
    return test_pmu.write_ok;
}
bool Axp517::GetTcpcStatus(TcpcStatus &out)
{
    out = {};
    return true;
}
bool Axp517::ClearTcpcFaults(uint8_t)
{
    return test_pmu.write_ok;
}
bool Axp517::GetVbusVoltage(uint16_t &out)
{
    out = test_pmu.input_voltage;
    return true;
}
bool Axp517::GetTcpcVbusVoltage(uint16_t &out)
{
    out = test_pmu.tcpc_voltage;
    return true;
}
bool Axp517::SetTypeCRole(TypeCRole, RpCurrent)
{
    return test_pmu.write_ok;
}
} // namespace cpp_bus_driver
