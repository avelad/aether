/* Known-answer ST25R3916 transactions, not a transport round trip.
 * Reference: ST's STSW-ST25RFAL002 st25r3916_com.c, ReadMultipleRegisters,
 * WriteMultipleRegisters, ReadFifo, ReadPTMem and ExecuteCommand. The I2C
 * command write is followed by a repeated-start read; SPI clocks dummy bytes.
 * Exercise the real Flipper register driver through our actual bridge. */
#include <cassert>
#include <cstdio>
#include <initializer_list>
#include "lilygo_device_driver.h"
extern "C" {
#include "furi.h"
#include "st25r3916_reg.h"
}

static FuriHalGpioMarkerHandler marker;
extern "C" void furi_hal_gpio_set_marker_handler(FuriHalGpioMarkerHandler handler)
{
    marker = handler;
}
extern "C" void furi_hal_gpio_write(const GpioPin *gpio, bool level)
{
    assert(marker);
    marker(gpio, level);
}

static void expect(std::initializer_list<uint8_t> command, size_t read_length = 0)
{
    assert(nfc_test::transfers.size() == 1);
    const auto &transfer = nfc_test::transfers[0];
    std::vector<uint8_t> bytes(command);
#if CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4_AIR
    assert(transfer.i2c);
    assert(transfer.rx_length == read_length);
#else
    assert(!transfer.i2c);
    if (read_length) {
        bytes.resize(bytes.size() + read_length, 0);
    }
    assert(transfer.rx_length == (read_length ? bytes.size() : 0));
#endif
    assert(transfer.tx == bytes);
    nfc_test::transfers.clear();
}

int main()
{
    const auto *handle = &furi_hal_spi_bus_handle_nfc;
    uint8_t value = 0;
    nfc_test::reply = {0x2a};
    st25r3916_read_reg(handle, 0x3f, &value);
    expect({0x7f}, 1);
    assert(value == 0x2a);
    st25r3916_write_reg(handle, 0x02, 0x88);
    expect({0x02, 0x88});

    uint8_t data[4] = {};
    nfc_test::reply = {0x11, 0x22, 0x33, 0x44};
    st25r3916_read_burst_regs(handle, 0x1a, data, 4);
    expect({0x5a}, 4);
    assert(data[0] == 0x11 && data[3] == 0x44);
    st25r3916_write_burst_regs(handle, 0x1a, data, 4);
    expect({0x1a, 0x11, 0x22, 0x33, 0x44});

    st25r3916_read_reg(handle, 0x45, &value);
    expect({0xfb, 0x45}, 1);
    st25r3916_write_reg(handle, 0x45, 0xaa);
    expect({0xfb, 0x05, 0xaa});
    st25r3916_read_test_reg(handle, 0x01, &value);
    expect({0xfc, 0x41}, 1);
    st25r3916_write_test_reg(handle, 0x01, 0xbb);
    expect({0xfc, 0x01, 0xbb});

    st25r3916_reg_write_fifo(handle, data, 4);
    expect({0x80, 0x11, 0x22, 0x33, 0x44});
    st25r3916_reg_read_fifo(handle, data, 4);
    expect({0x9f}, 4);
    st25r3916_write_pta_mem(handle, data, 4);
    expect({0xa0, 0x11, 0x22, 0x33, 0x44});
    st25r3916_write_ptf_mem(handle, data, 4);
    expect({0xa8, 0x11, 0x22, 0x33, 0x44});
    st25r3916_write_pttsn_mem(handle, data, 4);
    expect({0xac, 0x11, 0x22, 0x33, 0x44});

    nfc_test::reply = {0xff, 0x12, 0x34, 0x56, 0x78};
    st25r3916_read_pta_mem(handle, data, 4);
    expect({0xbf}, 5);
    assert(data[0] == 0x12 && data[3] == 0x78);
    st25r3916_direct_cmd(handle, 0x01);
    expect({0xc1});

    uint8_t fifo[512] = {};
    nfc_test::reply.assign(512, 0xa5);
    st25r3916_reg_read_fifo(handle, fifo, sizeof fifo);
    expect({0x9f}, 512);
    assert(fifo[0] == 0xa5 && fifo[511] == 0xa5);

    /* A failed read must be reported by the bridge. The next CS window must
     * discard its command rather than prepend it to the next transaction. */
    nfc_test::fail = true;
    furi_hal_gpio_write(handle->cs, false);
    const uint8_t command = 0x7f;
    assert(furi_hal_spi_bus_tx(handle, &command, 1, 5));
    assert(!furi_hal_spi_bus_rx(handle, &value, 1, 5));
    furi_hal_gpio_write(handle->cs, true);
#if CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4_AIR
    expect({0x7f}, 1); /* A failed I2C read must not be retried as a write. */
#endif
    nfc_test::transfers.clear();
    nfc_test::fail = false;
    st25r3916_direct_cmd(handle, 0x01);
    expect({0xc1});

    std::puts("NFC transport: register banks, FIFO, target memory, commands and failures passed");
}
