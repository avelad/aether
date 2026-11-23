/* USB PD fixed PDO/RDO and PPS APDO/RDO known-answer words. The production
 * LILYGO Sink consumes these bytes; no production encoder builds fixtures.
 * Board limits are LILYGO's V2 config: 12 V / 2 A, 512 mA charge. That config
 * asks the sink to manage the charge current; LILYGO's firmware clears it
 * (lilygobox-espidf fast_charge.cpp), so a charge-current write here fails. */
/* Independent unit definitions: TI SLVA842 Table 2 (fixed PDO 50 mV/10 mA)
 * https://www.ti.com/lit/an/slva842/slva842.pdf
 * USB-IF Power Delivery presentation pp. 31/41 (PPS RDO 20 mV/50 mA)
 * https://www.usb.org/sites/default/files/D2T2-1%20-%20USB%20Power%20Delivery.pdf */
#include "board_axp517_power.h"
#include "battery_test_pmu.h"
#include <cassert>
#include <cstdio>

using Pmu = cpp_bus_driver::Axp517;
using Sink = cpp_bus_driver::Axp517Sink;

static Sink::Config v2_config()
{
    Sink::Config c;
    c.max_input_voltage_mv = c.preferred_voltage_mv = 12000;
    c.max_input_current_ma = c.fallback_input_current_ma = 2000;
    c.contract_charge_current_ma = c.fallback_charge_current_ma = 512;
    c.manage_charge_current = c.require_battery_present = c.enable_pps = true;
    c.enable_debounce_ms = 100;
    return c;
}
static constexpr uint16_t kUntouched = 0xBEEF;
static void attached()
{
    test_pmu = BatteryTestPmu{};
    test_pmu.charge_limit = kUntouched;
    test_pmu.cc.sink_attached = test_pmu.status.vbus_good = true;
    test_pmu.cc.cc1 = Pmu::CcState::kRp3000Ma;
}
static void rx(
    BoardAxp517Power &power, uint64_t ms, uint16_t header, std::initializer_list<uint32_t> words = {})
{
    test_pmu.rx = {};
    test_pmu.rx.header = header;
    test_pmu.rx.data_object_count = words.size();
    std::copy(words.begin(), words.end(), test_pmu.rx.data_objects.begin());
    test_pmu.alerts |= 4;
    assert(power.poll(ms));
}
static void request(BoardAxp517Power &power, bool pps)
{
    assert(power.start());
    assert(power.poll(0) && power.poll(100));
    assert(!power.can_sample() && power.poll_interval_ms() == 2);
    /* 5 V/3 A, 9 V/2 A, and either 12 V/3 A + 15 V/3 A or PPS 5–12 V/3 A.
     * The 15 V option must be excluded; every selected current caps at 2 A. */
    if (pps) {
        rx(power, 102, 0x31a1, {0x0001912c, 0x0002d0c8, 0xc0f0323c});
    } else {
        rx(power, 102, 0x41a1, {0x0001912c, 0x0002d0c8, 0x0003c12c, 0x0004b12c});
    }
    assert(test_pmu.tx.back().data_objects[0] == (pps ? 0x3104b028u : 0x310320c8u));
    test_pmu.alerts = 0x0040;  /* TX success */
    assert(power.poll(104));
}
static void ready(BoardAxp517Power &power)
{
    rx(power, 106, 0x03a3); /* Accept, ID 1 */
    rx(power, 108, 0x05a6); /* PS_RDY, ID 2; PMIC still at 5 V */
    assert(!power.can_sample() && power.pd_status()->state == Sink::State::kWaitingVoltageStable);
    assert(test_pmu.negotiated_voltage == 5000);
    test_pmu.input_voltage = test_pmu.tcpc_voltage = 12000;
    assert(power.poll(110));
    assert(power.can_sample() && power.pd_status()->state == Sink::State::kReady);
    assert(power.poll_interval_ms() == 10);
    assert(power.pd_status()->voltage_mv == 12000 && power.pd_status()->current_ma == 2000);
    assert(test_pmu.negotiated_voltage == 12000 && test_pmu.charge_limit == kUntouched);
}
int main()
{
    auto config = v2_config();
    Pmu pmu(nullptr);
    {
        attached();
        BoardAxp517Power power(pmu, &config);
        request(power, false);
        ready(power);
        assert(!power.pd_status()->pps);
        assert(test_pmu.profile.voltage_mv == 4200 && test_pmu.profile.runtime_current_ma == 512);
        assert(test_pmu.profile.suspend_current_ma == 512 && test_pmu.profile.shutdown_current_ma == 512);
        assert(test_pmu.profile.precharge_current_ma == 128 && test_pmu.profile.termination_current_ma == 64);
        assert(power.stop(112));
        assert(test_pmu.hard_resets == 1 && test_pmu.receive_mask == 0);
        assert(test_pmu.negotiated_voltage == 5000);
    }
    {
        attached();
        BoardAxp517Power power(pmu, &config);
        request(power, true);
        ready(power);
        assert(power.pd_status()->pps);
        const auto requests = test_pmu.tx.size();
        assert(power.poll(5109) && test_pmu.tx.size() == requests);
        assert(power.poll(5110) && test_pmu.tx.size() == requests + 1);
        assert(test_pmu.tx.back().data_objects[0] == 0x3104b028u);
        assert(!power.can_sample());
        assert(!power.poll(5210)); /* No TX completion: fall back, hard reset. */
        assert(power.pd_status()->state == Sink::State::kError);
        assert(power.poll_interval_ms() == 100 && test_pmu.charge_limit == kUntouched);
        assert(test_pmu.negotiated_voltage == 5000 && test_pmu.hard_resets == 1);
        assert(power.stop(5212));
    }
    {
        attached();
        BoardAxp517Power power(pmu, &config);
        request(power, false);
        ready(power);
        test_pmu.cc.sink_attached = test_pmu.status.vbus_good = false;
        assert(power.poll(112));
        assert(power.pd_status()->state == Sink::State::kDisabled);
        assert(power.poll_interval_ms() == 20);
        assert(test_pmu.negotiated_voltage == 5000 && test_pmu.receive_mask == 0);
        test_pmu.cc.sink_attached = test_pmu.status.vbus_good = true;
        assert(power.poll(114) && power.poll(214));
        assert(power.pd_status()->state == Sink::State::kWaitingCapabilities);
        test_pmu.write_ok = false;
        assert(!power.stop(216)); /* Failed withdrawal must fail shutdown. */
    }
    {
        attached();
        BoardAxp517Power power(pmu, &config);
        request(power, true);
        rx(power, 106, 0x03a4); /* Reject PPS; request the fixed 9 V/2 A PDO. */
        assert(test_pmu.tx.back().data_objects[0] == 0x210320c8u);
        assert(!power.pd_status()->requested_pps);
        assert(power.stop(108));
    }
    {
        attached();
        BoardAxp517Power power(pmu, &config);
        request(power, false);
        rx(power, 106, 0x03a3);
        rx(power, 108, 0x05a6);
        assert(!power.poll(1108)); /* PS_RDY never became the measured input. */
        assert(power.pd_status()->state == Sink::State::kError);
        assert(test_pmu.negotiated_voltage == 5000);
    }
    {
        attached();
        test_pmu.status.battery_present = false;
        BoardAxp517Power power(pmu, &config);
        assert(power.start() && power.poll(0) && power.poll(100));
        assert(test_pmu.tx.empty() && power.pd_status()->state == Sink::State::kDisabled);
    }
    {
        attached();
        test_pmu.configure_ok = false;
        BoardAxp517Power power(pmu, nullptr);
        assert(!power.start() && !power.poll(0) && test_pmu.charge_limit == 0);
        assert(test_pmu.tx.empty());
        test_pmu.configure_ok = true;
        assert(power.start() && power.poll(100) && power.can_sample());
        assert(!power.has_pd() && !power.pd_status() && power.poll_interval_ms() == 0);
        assert(power.stop(102));
    }
    puts("AXP517 power: charging profile, fixed/PPS wire vectors, deadlines, fallback and stop pass");
}
