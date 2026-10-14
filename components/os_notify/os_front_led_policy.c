#include "os_front_led_policy.h"

bool os_front_led_policy_step(os_front_led_policy_t *p, bool pending,
                              uint32_t now_ms, uint32_t *wait_ms)
{
    if (!pending) {
        p->active = false;
        *wait_ms = 0;
        return false;
    }
    if (!p->active) {
        p->active = true;
        p->started_ms = now_ms;
    }
    const uint32_t phase = (uint32_t)(now_ms - p->started_ms) % OS_FRONT_LED_PERIOD_MS;
    const bool on = phase < OS_FRONT_LED_PULSE_MS;
    *wait_ms = (on ? OS_FRONT_LED_PULSE_MS : OS_FRONT_LED_PERIOD_MS) - phase;
    return on;
}
