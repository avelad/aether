#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Register the launcher (home) app with os_core. */
void app_launcher_register(void);

/* Home background colour (0xRRGGBB), persisted in NVS. Settings uses these. */
uint32_t app_launcher_bg(void);
void app_launcher_set_bg(uint32_t color);

/* Forget the arranged home order and go back to the shipped one.
 *
 * The order is the only thing on this device that is laid out by dragging, and
 * a drag that lands somewhere unintended has no undo. Settings > Home is where
 * that undo lives. Takes effect the next time the launcher is built. */
void app_launcher_reset_order(void);
#ifdef __cplusplus
}
#endif
