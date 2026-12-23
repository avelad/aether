#pragma once
#include <cstdarg>
#include "esp_log.h"
namespace aether
{
enum class LogLevel {
    kInfo,
    kWarning,
    kError
};
inline void LogMessage(LogLevel level, const char *, int, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    esp_log_level_t esp_level = ESP_LOG_INFO;
    if (level == LogLevel::kError) {
        esp_level = ESP_LOG_ERROR;
    } else if (level == LogLevel::kWarning) {
        esp_level = ESP_LOG_WARN;
    }
    esp_log_writev(esp_level, "usb", format, args);
    va_end(args);
}
} // namespace aether
