#pragma once
#include <stddef.h>
namespace cpp_bus_driver
{
class Logger
{
public:
    enum class LogLevel {
        kDebug,
        kInfo,
        kWarning,
        kError,
        kNone
    };
    void LogMessage(LogLevel, const char *, size_t, const char *, ...)
    {
    }
};
} // namespace cpp_bus_driver
