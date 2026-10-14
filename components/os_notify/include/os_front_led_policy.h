#pragma once

#include <stdbool.h>
#include <stdint.h>

#define OS_FRONT_LED_PULSE_MS 150u
#define OS_FRONT_LED_PERIOD_MS 3000u

typedef struct {
    bool active;
    uint32_t started_ms;
} os_front_led_policy_t;

/* Returns the output and the milliseconds until the next edge. An inactive
 * policy returns wait_ms = 0, meaning wait for a notification-state change. */
bool os_front_led_policy_step(os_front_led_policy_t *p, bool pending,
                              uint32_t now_ms, uint32_t *wait_ms);
