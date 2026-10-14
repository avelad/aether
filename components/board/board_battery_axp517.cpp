/* V2/AIR battery reporting, adapted from LILYGO's lilygobox-espidf
 * c16d7df9a0303a2e90e39d24fdf6255c5109f680, both boards' battery.cpp.
 * ChargeDone means external power and a full pack; Aether's charging flag
 * means charge is still going in. Capacity/time are estimates, as upstream. */
#include "board_battery_axp517.h"

#include <cmath>

#include "sdkconfig.h"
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
static constexpr int64_t kRetryUs = 5 * 1000 * 1000;
static constexpr int kMissedPolls = 3;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static board_battery_t s_cache;
static bool s_valid;
static bool s_primed;
static bool s_stopping;
static TaskHandle_t s_task;

static void battery_defaults(board_battery_t *out)
{
    *out = board_battery_t{};
    out->percent = out->health = out->cycles = out->minutes_left = -1;
    out->current_ma = out->power_mw = out->voltage_mv = -1;
    out->capacity_mah = out->full_mah = out->design_mah = -1;
}

static bool battery_sample(board_battery_t *out)
{
    battery_defaults(out);
    auto &d = BatteryDriver::GetInstance();
    if (!d.IsAxp517Ready() || !d.chip().axp517) return false;
    auto &pmu = *d.chip().axp517;
    Pmu::Status status;
    if (!pmu.GetStatus(status)) return false;

    out->present = status.battery_present;
    out->external = status.vbus_good;
    if (!out->present) return true;

    uint16_t voltage;
    uint8_t percent;
    float current;
    if (!pmu.GetBatteryVoltage(voltage) || !pmu.GetBatteryLevel(percent) ||
        percent > 100 || !pmu.GetBatteryCurrent(current) ||
        !std::isfinite(current)) return false;

    out->percent = percent;
    out->voltage_mv = voltage;
    out->current_ma = static_cast<int>(std::lround(std::fabs(current)));
    out->power_mw = out->voltage_mv * out->current_ma / 1000;
    out->full = status.charge == Pmu::ChargeStatus::kChargeDone || percent == 100;
    out->charging = out->external && !out->full &&
        (status.charge == Pmu::ChargeStatus::kTrickleCharge ||
         status.charge == Pmu::ChargeStatus::kPrecharge ||
         status.charge == Pmu::ChargeStatus::kConstantCurrent ||
         status.charge == Pmu::ChargeStatus::kConstantVoltage);

    uint8_t health;
    if (pmu.GetBatterySoh(health) && health > 0 && health <= 100) out->health = health;
    uint16_t cycles;
    if (pmu.GetCycleCount(cycles)) out->cycles = cycles;
    float temperature;
    if (pmu.GetBatteryTemperature(temperature) && std::isfinite(temperature)) {
        out->has_temp = true;
        out->temp_c10 = static_cast<int>(std::lround(temperature * 10.0f));
    }

    int nominal = d.battery_info().capacity_mah;
#if defined(CONFIG_LILYGO_DEVICE_DRIVER_DEVICE_VERSION_V2)
    /* GPIO 8 selects EX_VBAT, not a known capacity. The driver's 1000 mAh
     * metadata describes the internal pack only. */
    if (d.IsExternalBatterySelected()) nominal = 0;
#endif
    if (nominal > 0) {
        out->design_mah = nominal;
        out->full_mah = out->health > 0 ? nominal * out->health / 100 : nominal;
        if (out->full_mah < 1) out->full_mah = 1;
        out->capacity_mah = out->full_mah * percent / 100;
        /* Upstream uses 5 mA as the minimum for an estimate. Its raw gauge
         * time registers have no documented units; do not call them minutes.
         * An idle cable has no countdown to empty or to full. */
        if (out->current_ma >= 5 && (!out->external || out->charging)) {
            const int remaining = out->charging ? 100 - percent : percent;
            out->minutes_left = static_cast<int>(
                static_cast<int64_t>(out->full_mah) * remaining * 60 /
                (100LL * out->current_ma));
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
    int missed = 0;
    int64_t next_init = 0;
    for (;;) {
        portENTER_CRITICAL(&s_mux);
        const bool stopping = s_stopping;
        portEXIT_CRITICAL(&s_mux);
        if (stopping) break;
        const int64_t now = esp_timer_get_time();
        if (!d.IsAxp517Ready() && now >= next_init) {
            next_init = now + kRetryUs;
            d.InitAxp517();
        }
        board_battery_t b;
        if (battery_sample(&b)) {
            missed = 0;
            battery_publish(&b, true);
        } else if (++missed >= kMissedPolls) {
            missed = kMissedPolls;
            battery_defaults(&b);
            /* Unlike V1's battery-powered gauge, a silent PMU does not prove
             * cable-only power. Invalidate stale data and keep polling. */
            battery_publish(&b, false);
        }
        vTaskDelay(pdMS_TO_TICKS(kPollMs));
    }
    portENTER_CRITICAL(&s_mux);
    s_task = nullptr;
    portEXIT_CRITICAL(&s_mux);
    vTaskDelete(nullptr);
}

bool board_axp517_battery_read(board_battery_t *out)
{
    if (!out) return false;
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
            if (!valid) battery_defaults(&b);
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
        portEXIT_CRITICAL(&s_mux);
        if (stopped) return true;
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    return false;
}
