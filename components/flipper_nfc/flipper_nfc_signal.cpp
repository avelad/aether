/* Hardware-timed NFC-A encrypted-parity TX over the ST25R3916 MOSI pin.
 * The shared SPI device stays alive; only its output routing changes while
 * radio_bus excludes every other radio user. Transparent mode exits on the
 * next SPI command's CS edge, matching Flipper's STM32 implementation. */
#include "sdkconfig.h"
#include "flipper_nfc_signal.h"
#include "flipper_nfc_v_signal.h"
#if !defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4_AIR)
#include "driver/gpio.h"
#include "driver/rmt_tx.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_rom_sys.h"
#include "soc/soc.h"
#include "soc/gpio_reg.h"
#include "soc/io_mux_reg.h"
#include "radio_bus.h"
#include "furi_hal_nfc_i.h"

static constexpr gpio_num_t kMosi = GPIO_NUM_3;
// board_nfc.cpp checks the shared MOSI pin against both board configurations.
static rmt_channel_handle_t s_channel;
static rmt_encoder_handle_t s_encoder;
static uint32_t *s_symbols;
static uint32_t s_spi_route, s_spi_mux, s_rmt_route, s_rmt_mux;
static bool s_pin_saved, s_output_enabled;
static constexpr uint32_t route_reg = GPIO_FUNC0_OUT_SEL_CFG_REG + 4 * kMosi;

extern "C" bool flipper_nfc_signal_supported(void)
{
    return true;
}
extern "C" bool flipper_nfc_signal_init(void)
{
    if (s_channel) {
        return true;
    }
    radio_bus_lock();
    s_pin_saved = true;
    s_output_enabled = REG_READ(GPIO_ENABLE_REG) & (1u << kMosi);
    s_spi_route = REG_READ(route_reg);
    s_spi_mux = REG_READ(IO_MUX_GPIO3_REG);
    s_symbols = static_cast<uint32_t *>(heap_caps_malloc(
        FLIPPER_NFC_SIGNAL_MAX_SYMBOLS * sizeof(uint32_t), MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL));
    rmt_tx_channel_config_t config = {};
    config.gpio_num = kMosi;
    config.clk_src = RMT_CLK_SRC_DEFAULT;
    config.resolution_hz = 80000000;
    config.mem_block_symbols = 1024;
    config.trans_queue_depth = 1;
    config.flags.with_dma = true;
    rmt_copy_encoder_config_t copy = {};
    bool ok = s_symbols && rmt_new_tx_channel(&config, &s_channel) == ESP_OK;
    if (ok) {
        ok = rmt_new_copy_encoder(&copy, &s_encoder) == ESP_OK && rmt_enable(s_channel) == ESP_OK;
    }
    s_rmt_route = REG_READ(route_reg);
    s_rmt_mux = REG_READ(IO_MUX_GPIO3_REG);
    REG_WRITE(route_reg, s_spi_route);
    REG_WRITE(IO_MUX_GPIO3_REG, s_spi_mux);
    REG_WRITE(s_output_enabled ? GPIO_ENABLE_W1TS_REG : GPIO_ENABLE_W1TC_REG, 1u << kMosi);
    radio_bus_unlock();
    if (!ok) {
        flipper_nfc_signal_deinit();
    }
    return ok;
}
extern "C" void flipper_nfc_signal_deinit(void)
{
    radio_bus_lock();
    if (!s_pin_saved) {
        radio_bus_unlock();
        return;
    }
    if (s_channel) {
        rmt_disable(s_channel);
        rmt_del_channel(s_channel);
        s_channel = nullptr;
    }
    if (s_encoder) {
        rmt_del_encoder(s_encoder);
        s_encoder = nullptr;
    }
    heap_caps_free(s_symbols);
    s_symbols = nullptr;
    /* Deleting the RMT channel resets the pin; restore its SPI configuration. */
    REG_WRITE(s_output_enabled ? GPIO_ENABLE_W1TS_REG : GPIO_ENABLE_W1TC_REG, 1u << kMosi);
    REG_WRITE(route_reg, s_spi_route);
    REG_WRITE(IO_MUX_GPIO3_REG, s_spi_mux);
    s_pin_saved = false;
    radio_bus_unlock();
}
static bool transmit_symbols(size_t count, uint64_t deadline = 0, int timeout_ms = 20)
{
    radio_bus_lock();
    const FuriHalSpiBusHandle *handle = &furi_hal_spi_bus_handle_nfc;
    st25r3916_direct_cmd(handle, ST25R3916_CMD_TRANSPARENT_MODE);
    REG_WRITE(GPIO_ENABLE_W1TS_REG, 1u << kMosi);
    REG_WRITE(IO_MUX_GPIO3_REG, s_rmt_mux);
    REG_WRITE(route_reg, s_rmt_route);
    rmt_transmit_config_t config = {};
    config.flags.eot_level = 0;
    int64_t remaining = (int64_t)deadline - esp_timer_get_time();
    if (remaining > 0 && remaining < 1000) {
        esp_rom_delay_us((uint32_t)remaining);
    }
    bool ok = rmt_transmit(s_channel, s_encoder, s_symbols, count * sizeof(uint32_t), &config) == ESP_OK;
    if (ok) {
        ok = rmt_tx_wait_all_done(s_channel, timeout_ms) == ESP_OK;
    }
    if (!ok) {
        rmt_disable(s_channel);
        rmt_enable(s_channel);
    }
    gpio_set_level(kMosi, 0);
    REG_WRITE(route_reg, s_spi_route);
    REG_WRITE(IO_MUX_GPIO3_REG, s_spi_mux);
    REG_WRITE(s_output_enabled ? GPIO_ENABLE_W1TS_REG : GPIO_ENABLE_W1TC_REG, 1u << kMosi);
    st25r3916_direct_cmd(handle, ST25R3916_CMD_UNMASK_RECEIVE_DATA);
    radio_bus_unlock();
    return ok;
}
extern "C" bool flipper_nfc_signal_tx(const uint8_t *data, const uint8_t *parity, size_t bits)
{
    if (!s_channel || !s_encoder || !s_symbols) {
        return false;
    }
    size_t count = flipper_nfc_signal_encode(data, parity, bits, s_symbols, FLIPPER_NFC_SIGNAL_MAX_SYMBOLS);
    if (!count) {
        return false;
    }
    return transmit_symbols(count);
}
extern "C" bool flipper_nfc_signal_tx_v(const uint8_t *data, size_t length, bool slow, bool sof_only)
{
    if (!s_channel || !s_symbols) {
        return false;
    }
    size_t count =
        flipper_nfc_v_encode(data, length, slow, sof_only, s_symbols, FLIPPER_NFC_SIGNAL_MAX_SYMBOLS);
    if (!count) {
        return false;
    }
    rmt_carrier_config_t carrier = {};
    carrier.frequency_hz = 423750;
    carrier.duty_cycle = 0.5f;
    if (rmt_apply_carrier(s_channel, &carrier) != ESP_OK) {
        return false;
    }
    bool ok = transmit_symbols(count, flipper_nfc_v_signal_deadline(), slow ? 400 : 110);
    rmt_apply_carrier(s_channel, nullptr);
    return ok;
}

#else
/* AIR's public driver exposes only I2C/IRQ, not a transparent TX pin route.
 * Keep this capability explicit until an AIR route is verified. */
extern "C" bool flipper_nfc_signal_supported(void)
{
    return false;
}
extern "C" bool flipper_nfc_signal_init(void)
{
    return true;
}
extern "C" void flipper_nfc_signal_deinit(void)
{
}
extern "C" bool flipper_nfc_signal_tx(const uint8_t *, const uint8_t *, size_t)
{
    return false;
}
extern "C" bool flipper_nfc_signal_tx_v(const uint8_t *, size_t, bool, bool)
{
    return false;
}
#endif
