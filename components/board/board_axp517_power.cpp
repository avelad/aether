#include "board_axp517_power.h"
#include "esp_log.h"

using Pmu = cpp_bus_driver::Axp517;
using Sink = cpp_bus_driver::Axp517Sink;

BoardAxp517Power::BoardAxp517Power(Pmu &pmu, const Sink::Config *pd_config) : pmu_(pmu)
{
    if (!pd_config) {
        return;
    }
    /* As LILYGO's own firmware does: the board config lets the sink write the
     * charge current on contract and fallback, but the ChargeProfile below
     * already owns it (including its paused, zero-current state). */
    Sink::Config config = *pd_config;
    config.manage_charge_current = false;
    sink_.emplace(pmu, config);
}

bool BoardAxp517Power::start()
{
    /* LILYGO's AXP517 ChargeProfile: 4.2 V, 512 mA in runtime/suspend/shutdown,
     * 128 mA precharge and 64 mA termination. The board driver has already
     * configured its 10 kOhm/B3950 NTC charge/work protection; retain it.
     * Pausing uses a zero charge current, never disabling the system buck. */
    const Pmu::ChargeProfile profile;
    ready_ = pmu_.ConfigureCharging(profile) && pmu_.SetChargeEnable(true);
    if (!ready_) {
        pmu_.SetChargeCurrent(0);
        ESP_LOGW("board", "charging: profile setup failed; paused");
    }
    return ready_;
}

bool BoardAxp517Power::poll(uint64_t now_ms)
{
    if (!ready_) {
        return false;
    }
    if (!sink_) {
        return true;  /* AIR: retain the initialized 5 V input path. */
    }
    const bool ok = sink_->Poll(now_ms, true);
    last_poll_ok_ = ok;
    const auto &status = sink_->status();
    if (status.state != previous_state_) {
        if (status.state == Sink::State::kReady) {
            ESP_LOGI("board", "PD: %u mV, %u mA, %s", status.voltage_mv, status.current_ma,
                status.pps ? "PPS" : "fixed");
        } else if (status.state == Sink::State::kError) {
            ESP_LOGW("board", "PD: negotiation failed; fallback input limits");
        }
        previous_state_ = status.state;
    }
    return ok;
}

bool BoardAxp517Power::can_sample() const
{
    if (!sink_) {
        return true;
    }
    const auto state = sink_->status().state;
    /* NTC stabilization can take several transactions. Do not sample it
     * inside PD's 30 ms sender-response window or while voltage is settling. */
    return state == Sink::State::kDisabled || state == Sink::State::kReady || state == Sink::State::kError;
}

uint32_t BoardAxp517Power::poll_interval_ms() const
{
    /* LILYGO's cadence: 2 ms while a PD exchange may be in flight (the
     * sender's 30 ms response window), 10 ms on a contract (PPS renewal every
     * 5 s), 20 ms with no attached source, 100 ms after a failed poll. */
    if (!sink_) {
        return 0;
    }
    if (!last_poll_ok_) {
        return 100;
    }
    switch (sink_->status().state) {
    case Sink::State::kReady:
        return 10;
    case Sink::State::kDisabled:
        return 20;
    default:
        return 2;
    }
}

bool BoardAxp517Power::stop(uint64_t now_ms)
{
    /* Exit a high-voltage contract before the worker relinquishes the PMU.
     * The configured autonomous 512 mA charging/NTC protection continues
     * after shutdown. Do not interrupt the buck that powers a cable-only P4. */
    return !sink_ || sink_->Poll(now_ms, false);
}
