/* Hand the co-processor to the flashing buttons.
 *
 * The C6 boots HELD IN RESET: its EN is XL9535 IO14 and the LILYGO driver
 * drives that pin low. Until something releases it, the chip is not merely
 * unreachable over SDIO -- it is not running, and a USB-TTL adapter on the
 * co-processor UART header sees nothing at all.
 *
 * This is LILYGO's coprocessor_download_mode for the base board, without the
 * driver: release EN, then let go of the line entirely so the board's own BOOT
 * and RESET buttons own it. That last step matters -- holding EN as an output
 * would fight the reset button.
 *
 * The P4 cannot put the C6 into download mode itself. Only EN and WakeUp reach
 * it and neither is the GPIO9 boot strap, which is the whole reason the first
 * flash needs an adapter and two buttons.
 *
 * XL9535 is PCA9535-compatible at 0x20 on I2C port 1 (SDA 7, SCL 8): output
 * port 1 is register 0x03, its direction 0x07, and IO14 is port 1 bit 4. */
#include <stdio.h>
#include "esp_log.h"
#include "driver/i2c_master.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define XL9535_ADDR   0x20
#define OUT_P1        0x03
#define CFG_P1        0x07
#define C6_EN_BIT     (1 << 4)

static const char *TAG = "prepare";

void app_main(void)
{
    i2c_master_bus_config_t bc = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = 7,
        .scl_io_num = 8,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    i2c_master_bus_handle_t bus;
    if (i2c_new_master_bus(&bc, &bus) != ESP_OK) {
        ESP_LOGE(TAG, "no I2C bus"); return;
    }
    i2c_device_config_t dc = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = XL9535_ADDR,
        .scl_speed_hz = 100000,
    };
    i2c_master_dev_handle_t dev;
    if (i2c_master_bus_add_device(bus, &dc, &dev) != ESP_OK) {
        ESP_LOGE(TAG, "no XL9535 at 0x20"); return;
    }

    /* RELEASED TO HIGH IMPEDANCE, which is what LILYGO's example does and what
     * actually worked here: with EN free, the board's own RESET button can
     * pull it, and BOOT + RESET puts the co-processor into download mode.
     *
     * A version of this held EN high instead and pulsed it from software,
     * on the theory that the line was floating and the chip was dying. That
     * theory came from watching esptool go silent, and it was wrong twice
     * over: the first --before no_reset CANNOT enter download mode by itself,
     * so silence was exactly what a perfectly healthy chip running its own
     * firmware looks like. Holding EN then disabled the RESET button -- the
     * one thing that had worked -- and made the real entry impossible.
     *
     * The P4 drives it high first and only then lets go, so the release does
     * not hand over a line that is still being pulled low. */
    uint8_t reg, val;
    bool ok = true;

    reg = CFG_P1;
    ok &= i2c_master_transmit_receive(dev, &reg, 1, &val, 1, 200) == ESP_OK;
    uint8_t as_out[2] = { CFG_P1, (uint8_t)(val & ~C6_EN_BIT) };
    ok &= i2c_master_transmit(dev, as_out, 2, 200) == ESP_OK;

    reg = OUT_P1;
    ok &= i2c_master_transmit_receive(dev, &reg, 1, &val, 1, 200) == ESP_OK;
    uint8_t high[2] = { OUT_P1, (uint8_t)(val | C6_EN_BIT) };
    ok &= i2c_master_transmit(dev, high, 2, 200) == ESP_OK;

    vTaskDelay(pdMS_TO_TICKS(20));

    reg = CFG_P1;
    ok &= i2c_master_transmit_receive(dev, &reg, 1, &val, 1, 200) == ESP_OK;
    uint8_t as_in[2] = { CFG_P1, (uint8_t)(val | C6_EN_BIT) };   /* high-Z */
    ok &= i2c_master_transmit(dev, as_in, 2, 200) == ESP_OK;

    if (!ok) { ESP_LOGE(TAG, "the XL9535 did not take the sequence"); return; }

    ESP_LOGW(TAG, "Coprocessor preparation completed");
    ESP_LOGW(TAG, "hold BOOT, tap RESET, release BOOT -- the board's buttons");

    while (true) vTaskDelay(portMAX_DELAY);
}
