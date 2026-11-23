/* V2/AIR battery reporting, adapted from LILYGO's lilygobox-espidf,
 * both boards' battery.cpp.
 * ChargeDone means external power and a full pack; Aether's charging flag
 * means charge is still going in. Capacity/time are estimates, as upstream. */
#include "board_battery_axp517.h"
#include "board_axp517_power.h"

#include <cmath>

#include "sdkconfig.h"
#if defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4) && \
    defined(CONFIG_LILYGO_DEVICE_DRIVER_DEVICE_VERSION_V2)
#include "board_usb_power.h"
#endif
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lilygo_device_driver.h"

#if defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4_AIR)
using BatteryDriver = lilygo_device_driver::TDisplayP4AirDriver;
#else
using BatteryDriver = lilygo_device_driver::TDisplayP4Driver;
#endif
using Pmu = cpp_bus_driver::Axp517;

static constexpr int kPollMs = 1000;
static constexpr int64_t kRetryUs = 5LL * 1000 * 1000;
static constexpr int kMissedPolls = 3;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static board_battery_t s_cache;
static bool s_valid;
static bool s_primed;
static bool s_stopping;
static bool s_shutdown_ok = true;
static TaskHandle_t s_task;

static void battery_defaults(board_battery_t *out)
{
    *out = board_battery_t{};
    out->percent = out->health = out->cycles = out->minutes_left = -1;
    out->current_ma = out->power_mw = out->voltage_mv = -1;
    out->capacity_mah = out->full_mah = out->design_mah = -1;
}

enum class ChargeState {
    kIdle,
    kCharging,
    kFull
};
/* After LILYGO's axp517_charge_filter.h: one owner here, so no extra mutex.
 * A displayed 100% is not ChargeDone. Net discharge overrides charging,
 * and the +/-30 mA ADC dead zone retains the previous stable state. */
static ChargeState battery_charge_state(const Pmu::Status &status, float current)
{
    static bool initialized;
    static ChargeState state = ChargeState::kIdle;
    if (!status.battery_present || !status.vbus_good) {
        initialized = false;
        return state = ChargeState::kIdle;
    }
    if (status.charge == Pmu::ChargeStatus::kChargeDone) {
        initialized = true;
        return state = ChargeState::kFull;
    }
    const bool active = status.charge == Pmu::ChargeStatus::kTrickleCharge ||
                        status.charge == Pmu::ChargeStatus::kPrecharge ||
                        status.charge == Pmu::ChargeStatus::kConstantCurrent ||
                        status.charge == Pmu::ChargeStatus::kConstantVoltage;
    if (!initialized) {
        initialized = true;
        state = active && current >= -30 ? ChargeState::kCharging : ChargeState::kIdle;
    } else if (std::fabs(current) > 30) {
        state = active && current > 30 ? ChargeState::kCharging : ChargeState::kIdle;
    }
    return state;
}

static bool battery_sample(board_battery_t *out)
{
    battery_defaults(out);
    auto &d = BatteryDriver::GetInstance();
    if (!d.IsAxp517Ready() || !d.chip().axp517) {
        return false;
    }
    auto &pmu = *d.chip().axp517;
    Pmu::Status status;
    if (!pmu.GetStatus(status)) {
        return false;
    }

    out->present = status.battery_present;
    out->external = status.vbus_good;
    if (!out->present) {
        battery_charge_state(status, 0);
        return true;
    }

    uint16_t voltage;
    uint8_t percent;
    float current;
    if (!pmu.GetBatteryVoltage(voltage) || !pmu.GetBatteryLevel(percent) || percent > 100 ||
        !pmu.GetBatteryCurrent(current) || !std::isfinite(current)) {
        return false;
    }

    out->percent = percent;
    out->voltage_mv = voltage;
    out->current_ma = static_cast<int>(std::lround(std::fabs(current)));
    out->power_mw = out->voltage_mv * out->current_ma / 1000;
    const auto charge = battery_charge_state(status, current);
    out->full = charge == ChargeState::kFull;
    out->charging = charge == ChargeState::kCharging;

    uint8_t health;
    if (pmu.GetBatterySoh(health) && health > 0 && health <= 100) {
        out->health = health;
    }
    uint16_t cycles;
    if (pmu.GetCycleCount(cycles)) {
        out->cycles = cycles;
    }
    float temperature;
    if (pmu.GetBatteryTemperature(temperature) && std::isfinite(temperature)) {
        out->has_temp = true;
        out->temp_c10 = static_cast<int>(std::lround(temperature * 10.0f));
    }

    int nominal = d.battery_info().capacity_mah;
#if defined(CONFIG_LILYGO_DEVICE_DRIVER_DEVICE_VERSION_V2)
    /* GPIO 8 selects EX_VBAT, not a known capacity. The driver's 1000 mAh
     * metadata describes the internal pack only. */
    if (d.IsExternalBatterySelected()) {
        nominal = 0;
    }
#endif
    if (nominal > 0) {
        out->design_mah = nominal;
        out->full_mah = out->health > 0 ? nominal * out->health / 100 : nominal;
        if (out->full_mah < 1) {
            out->full_mah = 1;
        }
        out->capacity_mah = out->full_mah * percent / 100;
        /* Upstream now excludes the +/-30 mA dead zone for time estimates.
         * Require a net current in the same direction as the estimate.
         * Its raw gauge time registers have no documented units; do not call
         * them minutes.
         * An idle cable has no countdown to empty or to full. */
        if ((out->charging && current >= 31) || (!out->external && current <= -31)) {
            const int remaining = out->charging ? 100 - percent : percent;
            out->minutes_left = static_cast<int>(
                static_cast<int64_t>(out->full_mah) * remaining * 60 / (100LL * out->current_ma));
        }
    }
    return true;
}

static void battery_publish(const board_battery_t *out, bool valid)
{
    portENTER_CRITICAL(&s_mux);
    s_cache = *out;
    s_valid = valid;
    portEXIT_CRITICAL(&s_mux);
}

static void battery_task(void *)
{
    auto &d = BatteryDriver::GetInstance();
    std::optional<BoardAxp517Power> power;
    int missed = 0;
    int64_t next_init = 0;
    int64_t next_sample = 0;
    for (;;) {
        portENTER_CRITICAL(&s_mux);
        const bool stopping = s_stopping;
        portEXIT_CRITICAL(&s_mux);
        if (stopping) {
            break;
        }
        const int64_t now = esp_timer_get_time();
        if (!d.IsAxp517Ready() && now >= next_init) {
            power.reset();
            next_init = now + kRetryUs;
            if (d.InitAxp517()) {
                next_init = 0;
#if defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4) && \
    defined(CONFIG_LILYGO_DEVICE_DRIVER_DEVICE_VERSION_V2)
                board_usb_power_reset();
#endif
            }
        }
        if (d.IsAxp517Ready()) {
            if (!power && now >= next_init) {
                const cpp_bus_driver::Axp517Sink::Config *pd_config = nullptr;
#if defined(CONFIG_LILYGO_DEVICE_DRIVER_DEVICE_VERSION_V2)
                pd_config = d.battery_info().default_pd_config;
#endif
                power.emplace(*d.chip().axp517, pd_config);
                if (!power->start()) {
                    power.reset();
                    next_init = now + kRetryUs;
                }
            }
            if (power) {
                power->poll(now / 1000);
            }
        }
#if defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4) && \
    defined(CONFIG_LILYGO_DEVICE_DRIVER_DEVICE_VERSION_V2)
        if (power && power->can_sample()) {
            board_usb_power_poll();
        }
#endif
        if (now >= next_sample && (!power || power->can_sample())) {
            next_sample = now + kPollMs * 1000LL;
            board_battery_t b;
            if (battery_sample(&b)) {
                missed = 0;
                battery_publish(&b, true);
            } else if (++missed >= kMissedPolls) {
                missed = kMissedPolls;
                battery_defaults(&b);
                /* Unlike V1's battery-powered gauge, a silent PMU does not
                 * prove cable-only power. Invalidate and keep polling. */
                battery_publish(&b, false);
            }
        }
        /* The PD sink sets its own cadence (2-100 ms); without one the
         * worker only samples, at 1 Hz. At least one RTOS tick even on a
         * build with a slower tick rate. */
        const uint32_t pd_ms = power ? power->poll_interval_ms() : 0;
        const TickType_t delay = pdMS_TO_TICKS(pd_ms ? pd_ms : kPollMs);
        vTaskDelay(delay > 0 ? delay : 1);
    }
    bool shutdown_ok = !power || power->stop(esp_timer_get_time() / 1000);
#if defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4) && \
    defined(CONFIG_LILYGO_DEVICE_DRIVER_DEVICE_VERSION_V2)
    shutdown_ok = board_usb_power_stop() && shutdown_ok;
#endif
    portENTER_CRITICAL(&s_mux);
    s_shutdown_ok = shutdown_ok;
    s_task = nullptr;
    portEXIT_CRITICAL(&s_mux);
    vTaskDelete(nullptr);
}

bool board_axp517_battery_read(board_battery_t *out)
{
    if (!out) {
        return false;
    }
    portENTER_CRITICAL(&s_mux);
    const bool stopping = s_stopping;
    portEXIT_CRITICAL(&s_mux);
    if (stopping) {
        battery_defaults(out);
        return false;
    }
    if (!s_task) {
        /* Like V1: app_main's battery banner primes the cache before LVGL
         * starts. NTC sampling and initialization retries then belong solely
         * to the worker; UI callers never wait for those bus transactions. */
        if (!s_primed) {
            board_battery_t b;
            const bool valid = battery_sample(&b);
            if (!valid) {
                battery_defaults(&b);
            }
            battery_publish(&b, valid);
            s_primed = true;
        }
        if (xTaskCreate(battery_task, "battery", 4096, nullptr, 2, &s_task) != pdPASS) {
            ESP_LOGE("board", "battery: failed to start worker");
            battery_defaults(out);
            return false;
        }
    }
    portENTER_CRITICAL(&s_mux);
    *out = s_cache;
    const bool valid = s_valid;
    portEXIT_CRITICAL(&s_mux);
    return valid;
}

bool board_axp517_battery_stop(void)
{
    portENTER_CRITICAL(&s_mux);
    s_stopping = true;
    portEXIT_CRITICAL(&s_mux);
    /* Give an in-flight sample or initialization a chance to finish. Never
     * delete a task midway through an I2C transaction. */
    for (int waited = 0; waited < 5000; waited += 10) {
        portENTER_CRITICAL(&s_mux);
        const bool stopped = s_task == nullptr;
        const bool shutdown_ok = s_shutdown_ok;
        portEXIT_CRITICAL(&s_mux);
        if (stopped) {
            return shutdown_ok;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    return false;
}
