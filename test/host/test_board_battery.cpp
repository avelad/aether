/* Independent examples from LILYGO's battery providers: SOH scales
 * nominal capacity; VBUS remains true at
 * ChargeDone. Aether keeps ChargeDone separate from active charging and uses
 * -1 for unknown values. Exercise the production worker and cached C API. */
#include "board_battery_axp517.h"
#include "lilygo_device_driver.h"
#include "freertos/task.h"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>

static bool create_ok = true, finishing, at_boundary;
static int polls;
static std::atomic<int64_t> now_us{1000000};
static std::thread worker;
static std::mutex scheduler;
static std::condition_variable clock_tick;
static std::function<void()> after_poll;
struct TaskDeleted {
};

#if defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4) && \
    defined(CONFIG_LILYGO_DEVICE_DRIVER_DEVICE_VERSION_V2)
/* USB hardware has its own production-policy test; retain the worker seam
 * here so the battery/PD timing test exercises the V2 integration too. */
static int usb_polls;
void board_usb_power_poll()
{
    ++usb_polls;
}
void board_usb_power_reset()
{
}
bool board_usb_power_stop()
{
    return true;
}
#endif

int64_t esp_timer_get_time(void)
{
    return now_us;
}
int xTaskCreate(TaskFunction_t fn, const char *, uint32_t stack, void *, uint32_t priority, TaskHandle_t *out)
{
    assert(stack == 4096 && priority == 2);
    if (!create_ok) {
        return pdFAIL;
    }
    *out = reinterpret_cast<void *>(1);
    worker = std::thread([fn] {
        {
            std::unique_lock<std::mutex> lock(scheduler);
            clock_tick.wait(lock, [] { return polls > 0 || finishing; });
        }
        try {
            fn(nullptr);
        } catch (const TaskDeleted &) {
        }
    });
    return pdPASS;
}
void vTaskDelete(TaskHandle_t task)
{
    assert(!task);
    throw TaskDeleted{};
}
void vTaskDelay(TickType_t ticks)
{
    if (std::this_thread::get_id() == worker.get_id()) {
        now_us += ticks * 1000LL;
        if (after_poll) {
            after_poll();
        }
        std::unique_lock<std::mutex> lock(scheduler);
        --polls;
        at_boundary = true;
        clock_tick.notify_all();
        clock_tick.wait(lock, [] { return polls > 0 || finishing; });
        at_boundary = false;
    } else {
        {
            std::lock_guard<std::mutex> lock(scheduler);
            finishing = true;
            clock_tick.notify_all();
        }
        if (worker.joinable()) {
            worker.join();
        }
    }
}
static void run_polls(int count = 1)
{
    std::unique_lock<std::mutex> lock(scheduler);
    polls = count;
    at_boundary = false;
    clock_tick.notify_all();
    clock_tick.wait(lock, [] { return at_boundary && polls == 0; });
}
static board_battery_t read_cache()
{
    auto &d = lilygo_device_driver::BatteryTestDriver::GetInstance();
    const int reads = test_pmu.reads;
    const int inits = d.init_calls;
    board_battery_t b;
    assert(board_axp517_battery_read(&b));
    assert(test_pmu.reads == reads);
    assert(d.init_calls == inits);
    return b;
}
static void assert_unknown(const board_battery_t &b)
{
    assert(b.percent == -1 && b.health == -1 && b.cycles == -1);
    assert(b.current_ma == -1 && b.power_mw == -1 && b.voltage_mv == -1);
    assert(b.design_mah == -1 && b.full_mah == -1 && b.capacity_mah == -1);
    assert(b.minutes_left == -1 && !b.has_temp);
}

int main(int argc, char **argv)
{
    auto &d = lilygo_device_driver::BatteryTestDriver::GetInstance();
    auto &pmu = test_pmu;
    assert(!board_axp517_battery_read(nullptr));
    board_battery_t b;
    if (argc > 1 && !strcmp(argv[1], "missing")) {
        d.chips.axp517.reset();
        assert(!board_axp517_battery_read(&b));
        assert_unknown(b);
        d.chips.axp517 = std::make_unique<cpp_bus_driver::Axp517>(nullptr);
        run_polls();
        assert(read_cache().percent == 50);
    } else if (argc > 1 && !strcmp(argv[1], "init")) {
        d.ready = d.init_ok = false;
        assert(!board_axp517_battery_read(&b));
        assert_unknown(b);
        run_polls(6);
        assert(d.init_calls == 2);  /* at t=1 s and t=6 s, not every poll */
        d.init_ok = true;
        run_polls(5);
        assert(d.init_calls == 3);
        assert(read_cache().percent == 50);
#if defined(CONFIG_LILYGO_DEVICE_DRIVER_DEVICE_VERSION_V2)
    } else if (argc > 1 && !strcmp(argv[1], "pd")) {
        cpp_bus_driver::Axp517Sink::Config config;
        config.max_input_voltage_mv = config.preferred_voltage_mv = 12000;
        config.max_input_current_ma = config.fallback_input_current_ma = 2000;
        config.contract_charge_current_ma = config.fallback_charge_current_ma = 512;
        config.manage_charge_current = config.require_battery_present = config.enable_pps = true;
        d.info.default_pd_config = &config;
        assert(board_axp517_battery_read(&b));
        /* No source attached: LILYGO's 20 ms idle cadence. 51 polls span
         * 1.02 s: two 1 Hz samples plus the boot sample. */
        const int64_t start = now_us;
        run_polls(51);
        assert(now_us - start == 51 * 20 * 1000LL);
        assert(read_cache().percent == 50);
        assert(pmu.setups == 1 && pmu.level_reads == 3);
        assert(board_axp517_battery_stop());
        d.info.default_pd_config = nullptr;
#endif
    } else if (argc > 1 && !strcmp(argv[1], "task")) {
        create_ok = false;
        assert(!board_axp517_battery_read(&b));
        assert_unknown(b);
        const int reads = pmu.reads;
        assert(!board_axp517_battery_read(&b));
        assert(pmu.reads == reads); /* retries never sample on the UI thread */
        create_ok = true;
        assert(board_axp517_battery_read(&b));
    } else {
        assert(board_axp517_battery_read(&b));
        b = read_cache();
        assert(b.present && !b.external && !b.charging && !b.full);
        assert(b.percent == 50 && b.health == 90 && b.cycles == 42);
        assert(b.voltage_mv == 4000 && b.current_ma == 300 && b.power_mw == 1200);
        assert(b.has_temp && b.temp_c10 == -125);
        assert(b.design_mah == 1000 && b.full_mah == 900 && b.capacity_mah == 450);
        assert(b.minutes_left == 90); /* 450 mAh / 300 mA = 1.5 h */

        pmu.status.vbus_good = true;
        pmu.percent = 64;
        pmu.voltage = 4100;
        pmu.current = 512;
        for (auto state : {cpp_bus_driver::Axp517::ChargeStatus::kTrickleCharge,
                 cpp_bus_driver::Axp517::ChargeStatus::kPrecharge,
                 cpp_bus_driver::Axp517::ChargeStatus::kConstantCurrent,
                 cpp_bus_driver::Axp517::ChargeStatus::kConstantVoltage}) {
            pmu.status.charge = state;
            run_polls();
            b = read_cache();
            assert(b.external && b.charging && !b.full);
            assert(b.capacity_mah == 576 && b.minutes_left == 37 && b.power_mw == 2099);
        }
        pmu.current = -200;
        run_polls();
        b = read_cache();
        assert(b.external && !b.charging && b.minutes_left == -1);
        pmu.current = 512;
        run_polls();
        assert(read_cache().charging);
        pmu.current = -10;
        pmu.status.charge = cpp_bus_driver::Axp517::ChargeStatus::kNotCharging;
        run_polls();
        b = read_cache();
        assert(b.charging && b.minutes_left == -1); /* retain state in ADC dead zone */
        pmu.current = 512;
        pmu.status.charge = cpp_bus_driver::Axp517::ChargeStatus::kChargeDone;
        run_polls();
        b = read_cache();
        assert(b.external && b.full && !b.charging && b.minutes_left == -1);
        pmu.status.charge = cpp_bus_driver::Axp517::ChargeStatus::kNotCharging;
        run_polls();
        b = read_cache();
        assert(b.external && !b.charging && !b.full && b.minutes_left == -1);
        pmu.percent = 100;
        run_polls();
        assert(!read_cache().full); /* Display SOC does not prove termination. */
        pmu.status.vbus_good = false;
        pmu.current = -300;
        run_polls();
        b = read_cache();
        assert(!b.external && !b.full && b.minutes_left == 180);

        pmu.status.battery_present = false;
        pmu.status.vbus_good = true;
        pmu.percent_ok = pmu.current_ok = false; /* irrelevant without a pack */
        run_polls();
        b = read_cache();
        assert(!b.present && b.external && !b.charging && !b.full);
        assert_unknown(b);
        pmu.status.battery_present = true;
        pmu.status.vbus_good = false;
        pmu.percent_ok = pmu.current_ok = true;
        pmu.percent = 0;
        pmu.current = -4;
        run_polls();
        assert(read_cache().minutes_left == -1);
        pmu.current = -5;
        run_polls();
        assert(read_cache().minutes_left == -1);
        pmu.current = -31; /* LILYGO's charge filter excludes the +/-30 mA dead zone. */
        run_polls();
        b = read_cache();
        assert(b.minutes_left == 0 && b.percent == 0);

        pmu.percent = 50;
        pmu.current = -300;
        pmu.health_ok = pmu.cycles_ok = pmu.temperature_ok = false;
        run_polls();
        b = read_cache();
        assert(b.health == -1 && b.cycles == -1 && !b.has_temp);
        assert(b.full_mah == 1000 && b.capacity_mah == 500 && b.minutes_left == 100);
        pmu.health_ok = pmu.temperature_ok = true;
        for (int health : {0, 101}) {
            pmu.health = health;
            pmu.temperature = NAN;
            run_polls();
            b = read_cache();
            assert(b.health == -1 && !b.has_temp && b.full_mah == 1000);
        }
        pmu.health = 90;
#if defined(CONFIG_LILYGO_DEVICE_DRIVER_DEVICE_VERSION_V2)
        d.external_pack = true;
        run_polls();
        b = read_cache();
        assert(b.present && b.percent == 50 && b.health == 90);
        assert(b.capacity_mah == -1 && b.full_mah == -1 && b.design_mah == -1);
        assert(b.minutes_left == -1);
        d.external_pack = false;
#endif
        /* A missed read preserves a good sample for two polls; after the
         * third it is unknown, never invented cable-only power. */
        pmu.status_ok = false;
        int missed = 0;
        after_poll = [&] {
            if (++missed < 3) {
                assert(read_cache().present);
            }
        };
        run_polls(3);
        after_poll = {};
        assert(!board_axp517_battery_read(&b));
        assert_unknown(b);
        pmu.status_ok = true;
        run_polls();
        assert(read_cache().percent == 50);
        for (int failure = 0; failure < 5; ++failure) {
            pmu.voltage_ok = failure != 0;
            pmu.percent_ok = failure != 1;
            pmu.current = failure == 2 ? INFINITY : -300;
            pmu.current_ok = failure != 4;
            pmu.percent = failure == 3 ? 101 : 50;
            run_polls(3);
            assert(!board_axp517_battery_read(&b));
            assert_unknown(b);
            pmu.voltage_ok = pmu.percent_ok = true;
            pmu.current_ok = true;
            pmu.current = -300;
            pmu.percent = 50;
            run_polls();
            assert(read_cache().percent == 50);
        }
    }
    assert(board_axp517_battery_stop());
    assert(!board_axp517_battery_read(&b));
    assert_unknown(b);
    assert(board_axp517_battery_stop());
    puts("AXP517 battery: states, estimates, faults, cache and shutdown pass");
}
