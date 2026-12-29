#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <memory>

/* What rx8130ce.cpp uses of cpp_bus_driver's base classes, without a platform. */
namespace cpp_bus_driver
{
class I2cBusBase
{
public:
    virtual ~I2cBusBase() = default;
    virtual bool Init(uint32_t freq_hz, uint16_t address) = 0;
    virtual bool Write(const uint8_t *data, size_t length) = 0;
    virtual bool WriteRead(const uint8_t *out, size_t out_length, uint8_t *in, size_t in_length) = 0;
};

class I2cChipBase
{
public:
    enum class LogLevel {
        kInfo,
        kWarning,
        kError
    };
    I2cChipBase(std::shared_ptr<I2cBusBase> bus, int16_t address) : bus_(bus), address_(address)
    {
    }
    virtual ~I2cChipBase() = default;
    virtual bool Init(int32_t freq_hz)
    {
        return bus_->Init((uint32_t)freq_hz, (uint16_t)address_);
    }
    virtual bool Deinit(bool)
    {
        return true;
    }

protected:
    void LogMessage(LogLevel, const char *, size_t, const char *, ...)
    {
    }
    void DelayMs(uint32_t)
    {
    }
    std::shared_ptr<I2cBusBase> bus_;

private:
    int16_t address_;
};
} // namespace cpp_bus_driver
