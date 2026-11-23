#pragma once
#include <algorithm>
#include <cstdint>
#include <memory>
#include <vector>

namespace nfc_test
{
struct Transfer {
    std::vector<uint8_t> tx;
    size_t rx_length;
    bool i2c;
};
inline std::vector<Transfer> transfers;
inline std::vector<uint8_t> reply;
inline bool fail;
} // namespace nfc_test

namespace cpp_bus_driver
{
class HardwareSpi
{
public:
    bool Write(const uint8_t *data, size_t length)
    {
        nfc_test::transfers.push_back({{data, data + length}, 0, false});
        return !nfc_test::fail;
    }
    bool WriteRead(const uint8_t *tx, uint8_t *rx, size_t length)
    {
        nfc_test::transfers.push_back({{tx, tx + length}, length, false});
        std::fill(rx, rx + length, 0);
        if (nfc_test::reply.size() <= length) {
            std::copy(nfc_test::reply.begin(), nfc_test::reply.end(), rx + length - nfc_test::reply.size());
        }
        return !nfc_test::fail;
    }
};
class HardwareI2c
{
public:
    bool Write(const uint8_t *data, size_t length)
    {
        nfc_test::transfers.push_back({{data, data + length}, 0, true});
        return !nfc_test::fail;
    }
    bool WriteRead(const uint8_t *tx, size_t tx_length, uint8_t *rx, size_t rx_length)
    {
        nfc_test::transfers.push_back({{tx, tx + tx_length}, rx_length, true});
        std::fill(rx, rx + rx_length, 0);
        std::copy_n(nfc_test::reply.begin(), std::min(rx_length, nfc_test::reply.size()), rx);
        return !nfc_test::fail;
    }
};
} // namespace cpp_bus_driver

namespace lilygo_device_driver
{
class TDisplayP4Driver
{
public:
    static TDisplayP4Driver &GetInstance()
    {
        static TDisplayP4Driver driver;
        return driver;
    }
    struct Bus {
        std::shared_ptr<cpp_bus_driver::HardwareSpi> st25r3916_spi_bus =
            std::make_shared<cpp_bus_driver::HardwareSpi>();
    };
    Bus &bus()
    {
        return bus_;
    }

private:
    Bus bus_;
};
class TDisplayP4AirDriver
{
public:
    static TDisplayP4AirDriver &GetInstance()
    {
        static TDisplayP4AirDriver driver;
        return driver;
    }
    struct Bus {
        std::shared_ptr<cpp_bus_driver::HardwareI2c> st25r3916_i2c_bus =
            std::make_shared<cpp_bus_driver::HardwareI2c>();
    };
    Bus &bus()
    {
        return bus_;
    }

private:
    Bus bus_;
};
} // namespace lilygo_device_driver
