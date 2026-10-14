#pragma once

#include <stdbool.h>

#ifndef AETHER_SIM
#include "sdkconfig.h"
#endif

/* V1 has no front LED: even the notification flags and hooks disappear. */
#if defined(AETHER_SIM) || \
    defined(CONFIG_LILYGO_DEVICE_DRIVER_DEVICE_VERSION_V2) || \
    defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4_AIR)
#define OS_FRONT_LED_SUPPORTED 1
#else
#define OS_FRONT_LED_SUPPORTED 0
#endif

#if OS_FRONT_LED_SUPPORTED
void os_front_led_init(void);
/* Publish while holding the UI lock. This only wakes a worker, never I2C. */
void os_front_led_pending(bool pending);
void os_front_led_set_screen_on(bool on);
bool os_front_led_screen_is_on(void);
#endif
