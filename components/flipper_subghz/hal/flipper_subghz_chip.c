/* The CC1101, driven through Flipper's own register driver.
 *
 * This is the file that replaces upstream's targets/f7/furi_hal/furi_hal_subghz.c
 * -- the one STM32-specific piece of their sub-GHz stack. Everything it does to
 * the chip is theirs (their driver, their preset tables); what changed is the
 * timing engine underneath (RMT, see flipper_subghz_rmt.c) and the bus
 * (flipper_subghz_spi.cpp). See docs/SUBGHZ-PORT.md.
 *
 * ASYNCHRONOUS SERIAL MODE IS THE POINT. The preset tables set PKTCTRL0 to
 * async continuous and IOCFG0 to 0x0D, which turns GDO0 from a status line into
 * the raw demodulator output in RX and the modulator's data input in TX. The
 * FIFO is not used at all: there are no packets in a gate remote's air. */
#include "flipper_subghz_chip.h"

#include <string.h>

#include "esp_log.h"

#include "furi.h"

#include <cc1101.h>
#include <lib/subghz/devices/cc1101_configs.h>

static const char* TAG = "subghz_chip";

#define HANDLE (&furi_hal_spi_bus_handle_subghz)

static uint8_t s_version;
static bool s_connected;

static const uint8_t* preset_regs(flipper_subghz_preset_t preset) {
    switch(preset) {
    case FLIPPER_SUBGHZ_PRESET_OOK270:
        return subghz_device_cc1101_preset_ook_270khz_async_regs;
    case FLIPPER_SUBGHZ_PRESET_FM238:
        return subghz_device_cc1101_preset_2fsk_dev2_38khz_async_regs;
    case FLIPPER_SUBGHZ_PRESET_FM476:
        return subghz_device_cc1101_preset_2fsk_dev47_6khz_async_regs;
    case FLIPPER_SUBGHZ_PRESET_OOK650:
    default:
        return subghz_device_cc1101_preset_ook_650khz_async_regs;
    }
}

bool flipper_subghz_chip_begin(void) {
    furi_hal_spi_acquire(HANDLE);
    cc1101_reset(HANDLE);
    cc1101_write_reg(HANDLE, CC1101_IOCFG0, CC1101IocfgHighImpedance);

    const uint8_t partnumber = cc1101_get_partnumber(HANDLE);
    s_version = cc1101_get_version(HANDLE);
    furi_hal_spi_release(HANDLE);

    /* TI's part number for a CC1101 is 0 and the version is 0x14 on every
     * sample anyone has reported -- but 0x00 and 0xFF are what a bus with
     * nothing on it returns, so those two are the test, not an equality
     * against a version we would then have to chase. */
    s_connected = (partnumber == 0) && (s_version != 0x00) && (s_version != 0xFF);
    if(!s_connected) {
        ESP_LOGE(TAG, "no CC1101: partnum=0x%02X version=0x%02X", partnumber, s_version);
        return false;
    }
    ESP_LOGI(TAG, "CC1101 version 0x%02X", s_version);
    return true;
}

void flipper_subghz_chip_end(void) {
    furi_hal_spi_acquire(HANDLE);
    cc1101_switch_to_idle(HANDLE);
    cc1101_write_reg(HANDLE, CC1101_IOCFG0, CC1101IocfgHighImpedance);
    cc1101_shutdown(HANDLE);
    furi_hal_spi_release(HANDLE);
    s_connected = false;
}

bool flipper_subghz_chip_is_connected(void) {
    return s_connected;
}

uint8_t flipper_subghz_chip_version(void) {
    return s_version;
}

void flipper_subghz_chip_load_preset(flipper_subghz_preset_t preset) {
    const uint8_t* data = preset_regs(preset);

    furi_hal_spi_acquire(HANDLE);
    cc1101_reset(HANDLE);
    size_t i = 0;
    while(data[i]) { /* the table is address/value pairs, 0-terminated */
        cc1101_write_reg(HANDLE, data[i], data[i + 1]);
        i += 2;
    }
    /* The eight PA values sit straight after the terminator -- upstream's
     * layout, so the power a preset implies travels with it. */
    uint8_t pa[8];
    memcpy(pa, &data[i + 2], sizeof(pa));
    cc1101_set_pa_table(HANDLE, pa);
    furi_hal_spi_release(HANDLE);
}

uint32_t flipper_subghz_chip_set_frequency(uint32_t hz) {
    furi_hal_spi_acquire(HANDLE);
    cc1101_switch_to_idle(HANDLE);
    const uint32_t real = cc1101_set_frequency(HANDLE, hz);
    cc1101_calibrate(HANDLE);
    /* Calibration parks the state machine back in IDLE; if it did not, every
     * later strobe would be answered from the wrong state. */
    cc1101_wait_status_state(HANDLE, CC1101StateIDLE, 10000);
    furi_hal_spi_release(HANDLE);
    return real;
}

void flipper_subghz_chip_rx(void) {
    furi_hal_spi_acquire(HANDLE);
    cc1101_switch_to_rx(HANDLE);
    furi_hal_spi_release(HANDLE);
}

void flipper_subghz_chip_tx(void) {
    furi_hal_spi_acquire(HANDLE);
    cc1101_switch_to_tx(HANDLE);
    furi_hal_spi_release(HANDLE);
}

void flipper_subghz_chip_idle(void) {
    furi_hal_spi_acquire(HANDLE);
    cc1101_switch_to_idle(HANDLE);
    furi_hal_spi_release(HANDLE);
}

float flipper_subghz_chip_rssi(void) {
    furi_hal_spi_acquire(HANDLE);
    const uint8_t raw = cc1101_get_rssi(HANDLE);
    furi_hal_spi_release(HANDLE);

    /* The datasheet's conversion: two's complement, half-dB steps, minus the
     * 74 dB offset for the 868 MHz front end. */
    int8_t signed_raw = (int8_t)raw;
    return ((float)signed_raw / 2.0f) - 74.0f;
}
