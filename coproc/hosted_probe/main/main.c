/* What firmware is the co-processor running?
 *
 * The answer decides how Aether's C6 firmware gets onto the board for the
 * first time. esp-hosted can update its own slave over the existing SDIO link
 * -- "without any additional hardware or physical access", in Espressif's
 * words -- and that path needs no USB-TTL adapter and no button presses, which
 * the base T-Display-P4 would otherwise require: only EN and WakeUp reach the
 * C6, and neither is the GPIO9 boot strap, so the P4 cannot put it into serial
 * download mode itself.
 *
 * LILYGO publish esp-hosted v2.12.3 for this board, comfortably past the
 * v2.5.x that esp_hosted_slave_ota_activate() needs. What is published and
 * what is on THIS board are different claims, and only the board can settle
 * the second one. */
#include <stdio.h>
#include "esp_log.h"
#include "driver/i2c_master.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_hosted.h"
#include "nvs_flash.h"

static const char *TAG = "probe";

/* THE CO-PROCESSOR BOOTS HELD IN RESET, and nothing here was releasing it --
 * the first attempt got "sdmmc_card_init failed" over and over because there
 * was nothing on the other end of the bus.
 *
 * Its EN line is XL9535 IO14, and the driver's own InitXl9535() drives that
 * pin LOW. LILYGO's coprocessor_download_mode example releases it explicitly
 * before doing anything else, and so must this.
 *
 * Done with plain I2C rather than by pulling the whole LILYGO driver into a
 * probe: the XL9535 is PCA9535-compatible, so output port 1 is register 0x03
 * and its direction is 0x07, and IO14 is port 1 bit 4. The chip sits at 0x20
 * on I2C port 1 -- SDA 7, SCL 8. */
#define XL9535_ADDR      0x20
#define XL9535_OUT_P1    0x03
#define XL9535_CFG_P1    0x07
#define C6_EN_BIT        (1 << 4)      /* IO14 = port 1, bit 4 */

static bool release_coprocessor_reset(void)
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
    if (i2c_new_master_bus(&bc, &bus) != ESP_OK) return false;

    i2c_device_config_t dc = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = XL9535_ADDR,
        .scl_speed_hz = 100000,
    };
    i2c_master_dev_handle_t dev;
    if (i2c_master_bus_add_device(bus, &dc, &dev) != ESP_OK) return false;

    /* A PULSE, NOT A RELEASE.
     *
     * Merely driving EN high does nothing when it is already high -- the C6
     * carries on running whatever state it was in, never reboots, and never
     * announces itself. esp-hosted expects to reset its slave and wait for it
     * to come up; with the reset pointed at a decoy GPIO it waits for an
     * announcement that is not coming, times out, and restarts the host:
     * "SW_CPU_RESET" straight after "Try to communicate with ESP-Hosted slave".
     *
     * So the co-processor is reset HERE, where the line actually is, just
     * before the host connects. Read-modify-write throughout: the other seven
     * bits on this port belong to things this probe must not disturb. */
    uint8_t reg, val;
    bool ok = true;

    reg = XL9535_CFG_P1;
    ok &= i2c_master_transmit_receive(dev, &reg, 1, &val, 1, 200) == ESP_OK;
    uint8_t cfg[2] = { XL9535_CFG_P1, (uint8_t)(val & ~C6_EN_BIT) };  /* output */
    ok &= i2c_master_transmit(dev, cfg, 2, 200) == ESP_OK;

    reg = XL9535_OUT_P1;
    ok &= i2c_master_transmit_receive(dev, &reg, 1, &val, 1, 200) == ESP_OK;

    uint8_t low[2]  = { XL9535_OUT_P1, (uint8_t)(val & ~C6_EN_BIT) };
    uint8_t high[2] = { XL9535_OUT_P1, (uint8_t)(val |  C6_EN_BIT) };
    ok &= i2c_master_transmit(dev, low, 2, 200) == ESP_OK;
    vTaskDelay(pdMS_TO_TICKS(50));
    ok &= i2c_master_transmit(dev, high, 2, 200) == ESP_OK;

    if (ok) ESP_LOGI(TAG, "co-processor reset pulsed (XL9535 IO14)");
    else    ESP_LOGE(TAG, "could not reach the XL9535 at 0x20");

    /* Its own boot has to finish before the SDIO card answers, and 1200 ms
     * was not enough for a freshly written esp-hosted to have its SDIO slave
     * up: the host reported "transport up" and then waited for a card that
     * had not finished starting. */
    vTaskDelay(pdMS_TO_TICKS(4000));
    return ok;
}

void app_main(void)
{
    /* TEAR DOWN WHAT RAN BEFORE US.
     *
     * esp_hosted 2.12 initialises itself from a C constructor:
     *
     *   static void __attribute__((constructor)) esp_hosted_host_init(void)
     *   { ESP_ERROR_CHECK(esp_hosted_init()); }
     *
     * That runs before app_main(), so by the time anything here executes the
     * transport has already been brought up against a co-processor still held
     * in reset -- and the later esp_hosted_init() is a no-op, which is why
     * calling it changed nothing. There is no Kconfig to turn it off in this
     * version.
     *
     * So: undo it, put the C6 where it needs to be, and bring it up again in
     * the right order. */
    /* TOUCH NOTHING. The co-processor is left exactly as the board powered it
     * up, and esp_hosted's constructor -- which ran before app_main and cannot
     * be turned off in this version -- is left with the transport it built.
     *
     * Two things it took a while to see. esp_hosted_deinit() is not a way out:
     * it asserts inside its own teardown, "heap_caps_free ... target pointer
     * is outside heap areas", while destroying the SDIO mempool. And the
     * XL9535 wakes with its pins as INPUTS, so nothing is holding the C6 in
     * reset at power-on -- it is Aether's own InitXl9535() that drives that
     * line low later. Which means the reset pulse this used to do at 877 ms
     * was not helping the link up: it was pulling the slave out from under a
     * transport that had already been built against it. */
    ESP_LOGI(TAG, "leaving the co-processor as the board powered it");

    esp_err_t rc = nvs_flash_init();
    if (rc != ESP_OK) ESP_LOGW(TAG, "nvs_flash_init: %s", esp_err_to_name(rc));

    rc = esp_hosted_init();
    if (rc != ESP_OK) {
        ESP_LOGE(TAG, "esp_hosted_init failed: %s", esp_err_to_name(rc));
        return;
    }
    ESP_LOGI(TAG, "transport up");

    /* THE TRANSPORT IS NOT THE SESSION. esp_hosted_init() brings up SDIO and
     * nothing else; every RPC -- the version query, the whole OTA -- answers
     * only after this. Without it the card enumerates, TRANSPORT_RX_ACTIVE is
     * reported, and every request returns ESP_FAIL for ever. */
    rc = esp_hosted_connect_to_slave();
    if (rc != ESP_OK) {
        ESP_LOGE(TAG, "esp_hosted_connect_to_slave failed: %s", esp_err_to_name(rc));
        return;
    }
    ESP_LOGI(TAG, "RPC session up");

    /* RETRIED, BECAUSE THE TRANSPORT COMING UP IS NOT THE RPC BEING READY.
     * The first attempt asked at 859 ms and got ESP_FAIL while the link had
     * been active since 469: the slave has its own boot to finish behind a
     * bus that already enumerates. */
    esp_hosted_coprocessor_fwver_t ver = {0};
    rc = ESP_FAIL;
    for (int i = 0; i < 15 && rc != ESP_OK; i++) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        rc = esp_hosted_get_coprocessor_fwversion(&ver);
        ESP_LOGI(TAG, "version query %d: %s", i + 1, esp_err_to_name(rc));
    }
    if (rc != ESP_OK) {
        ESP_LOGE(TAG, "no version after 15 tries -- the link is up but the RPC "
                      "is not answering; host and slave may disagree on it");
        return;
    }
    ESP_LOGW(TAG, "co-processor firmware: %d.%d.%d",
             (int)ver.major1, (int)ver.minor1, (int)ver.patch1);
    ESP_LOGW(TAG, "slave OTA needs >= 2.5.0 for activate; >= 2.0 for the rest");
}
