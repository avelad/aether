#pragma once
#include "esp_err.h"
void esp_restart(void);

typedef enum {
    ESP_RST_UNKNOWN,
    ESP_RST_POWERON,
    ESP_RST_EXT,
    ESP_RST_SW,
    ESP_RST_PANIC,
    ESP_RST_INT_WDT,
    ESP_RST_TASK_WDT,
    ESP_RST_WDT,
    ESP_RST_DEEPSLEEP,
    ESP_RST_BROWNOUT,
    ESP_RST_SDIO,
} esp_reset_reason_t;

/* Power-on, unless AETHER_SIM_RESET_REASON=panic says the last session
 * crashed (os_appload's safe mode reads it). */
esp_reset_reason_t esp_reset_reason(void);
