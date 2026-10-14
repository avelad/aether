#pragma once

#include <optional>
#include "chip/i2c/axp517.h"

/* One worker owns charger settings, PD messages and battery sampling. Board
 * voltage ratings come from metadata, never from the PMU's chip rating. */
class BoardAxp517Power {
public:
    BoardAxp517Power(cpp_bus_driver::Axp517 &pmu,
                    const cpp_bus_driver::Axp517Sink::Config *pd_config);
    bool start();
    bool poll(uint64_t now_ms);
    bool can_sample() const;
    bool stop(uint64_t now_ms);
    bool has_pd() const { return sink_.has_value(); }
    const cpp_bus_driver::Axp517Sink::Status *pd_status() const {
        return sink_ ? &sink_->status() : nullptr;
    }
private:
    cpp_bus_driver::Axp517 &pmu_;
    std::optional<cpp_bus_driver::Axp517Sink> sink_;
    bool ready_ = false;
    cpp_bus_driver::Axp517Sink::State previous_state_ =
        cpp_bus_driver::Axp517Sink::State::kDisabled;
};
