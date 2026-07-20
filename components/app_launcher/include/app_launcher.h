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
#ifdef __cplusplus
}
#endif
