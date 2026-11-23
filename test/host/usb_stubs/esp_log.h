#pragma once
#include <cstdarg>
#include <cstdio>
enum esp_log_level_t {
    ESP_LOG_ERROR,
    ESP_LOG_WARN,
    ESP_LOG_INFO
};
inline void esp_log_writev(esp_log_level_t, const char *, const char *fmt, va_list args)
{
    vfprintf(stderr, fmt, args);
}
