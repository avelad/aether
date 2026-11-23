#pragma once
#include <memory>
#include <stdint.h>
namespace cpp_bus_driver
{
enum class InitSequenceFormat {
    kWriteC8D8
};
class I2cBusBase
{
};
class I2cChipBase
{
public:
    I2cChipBase(std::shared_ptr<I2cBusBase>, int16_t)
    {
    }
    virtual ~I2cChipBase() = default;
    virtual bool Init(int32_t)
    {
        return true;
    }
    virtual bool Deinit(bool)
    {
        return true;
    }
};
} // namespace cpp_bus_driver
