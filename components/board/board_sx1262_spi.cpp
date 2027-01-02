/* board_sx1262_spi.h has the contract. */
#include "board_sx1262_spi.h"

#include <math.h>

#include "board_lora_lend.h"
#include "driver/gpio.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "sdkconfig.h"
#include "sx126x/sx126x_context.h"
#include "sx126x/sx126x_driver.h"

static constexpr size_t kDmaAlign = CONFIG_CACHE_L1_CACHE_LINE_SIZE;
static constexpr uint8_t kWriteRegister = 0x0D, kGetRssiInst = 0x15, kSetRfFrequency = 0x86;
static constexpr uint16_t kPinsReg = 0x0587, kPowerReg = 0x0883, kFreqReg = 0x088B;

static const char *TAG = "sx1262_spi";

static uint8_t *s_tx, *s_rx;

/* Internal, DMA-capable, and a whole cache line: a read of any other shape
 * makes ESP-IDF allocate a DMA bounce buffer for every transfer (135 us a
 * read, measured on V1). */
bool sx1262_spi_ready(void)
{
    if (!s_tx) {
        s_tx = static_cast<uint8_t *>(
            heap_caps_aligned_calloc(kDmaAlign, 1, kDmaAlign, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL));
    }
    if (!s_rx) {
        s_rx = static_cast<uint8_t *>(
            heap_caps_aligned_calloc(kDmaAlign, 1, kDmaAlign, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL));
    }
    return s_tx && s_rx;
}

usp_cpp_bus_driver::Sx126xContext *sx1262_chip(void)
{
    auto *r = board_lora_lend_sx1262();
    return r ? const_cast<usp_cpp_bus_driver::Sx126xContext *>(
                   static_cast<const usp_cpp_bus_driver::Sx126xContext *>(r->context()))
             : nullptr;
}

static void wait_busy(const usp_cpp_bus_driver::Sx126xContext *c, int us)
{
    if (c->busy_pin >= 0) {
        for (int i = 0; i < us && gpio_get_level((gpio_num_t)c->busy_pin); i++) {
            esp_rom_delay_us(1);
        }
    }
}

float sx1262_read_rssi_locked(usp_cpp_bus_driver::Sx126xContext *c)
{
    wait_busy(c, 100);
    s_tx[0] = kGetRssiInst; /* the rest of the line clocks NOPs */
    if (!c->bus->WriteRead(s_tx, s_rx, kDmaAlign)) {
        return NAN;
    }
    return -(float)s_rx[2] / 2.0f;
}

uint32_t sx1262_freq_word(uint32_t hz)
{
    return (uint32_t)(((uint64_t)hz << 25) / 32000000u);
}

bool sx1262_set_freq_locked(usp_cpp_bus_driver::Sx126xContext *c, uint32_t word)
{
    /* While transmitting the chip stays busy ~35 us after this command: the
     * next one waits for it, not this one, so the caller keeps that time. */
    wait_busy(c, 100);
    s_tx[0] = kSetRfFrequency;
    s_tx[1] = (uint8_t)(word >> 24);
    s_tx[2] = (uint8_t)(word >> 16);
    s_tx[3] = (uint8_t)(word >> 8);
    s_tx[4] = (uint8_t)word;
    return c->bus->Write(s_tx, 5);
}

/* The chip takes register writes while BUSY, and those to its transmitter act
 * at once: no wait, so every one of them has the same latency. */
static bool put_regs(usp_cpp_bus_driver::Sx126xContext *c, uint16_t reg, const uint8_t *v, size_t n)
{
    s_tx[0] = kWriteRegister;
    s_tx[1] = (uint8_t)(reg >> 8);
    s_tx[2] = (uint8_t)reg;
    for (size_t i = 0; i < n; i++) {
        s_tx[3 + i] = v[i];
    }
    return c->bus->Write(s_tx, 3 + n);
}

bool sx1262_tx_power_locked(usp_cpp_bus_driver::Sx126xContext *c, int8_t dbm)
{
    const uint8_t code = (uint8_t)(dbm + 9);
    return put_regs(c, kPowerReg, &code, 1);
}

bool sx1262_tx_shift_locked(usp_cpp_bus_driver::Sx126xContext *c, uint32_t word)
{
    const uint8_t v[4] = {(uint8_t)(word >> 24), (uint8_t)(word >> 16), (uint8_t)(word >> 8), (uint8_t)word};
    return put_regs(c, kFreqReg, v, sizeof v);
}

bool sx1262_pins_put(usp_cpp_bus_driver::Sx126xContext *c, uint8_t value)
{
    s_tx[0] = kWriteRegister;
    s_tx[1] = kPinsReg >> 8;
    s_tx[2] = kPinsReg & 0xFF;
    s_tx[3] = value;
    const bool ok = c->bus->Write(s_tx, 4);
    esp_rom_delay_us(20);
    return ok;
}

bool sx1262_pins_signs(usp_cpp_bus_driver::Sx126xContext *c, uint8_t *was)
{
    return sx126x_read_register(c, kPinsReg, was, 1) == SX126X_STATUS_OK && *was != SX1262_PINS_SIGNS &&
           sx1262_pins_put(c, SX1262_PINS_SIGNS);
}

bool sx1262_pins_back(usp_cpp_bus_driver::Sx126xContext *c, uint8_t was)
{
    for (int i = 0; i < 3; i++) {
        uint8_t now = 0;
        if (sx1262_pins_put(c, was) && sx126x_read_register(c, kPinsReg, &now, 1) == SX126X_STATUS_OK && now == was) {
            return true;
        }
    }
    ESP_LOGE(TAG, "the chip did not give its pins back: reset");
    auto *chip = board_lora_lend_sx1262();
    const int32_t spi_hz = c->frequency_hz;
    if (!chip || !chip->Deinit(false) || !chip->Init(spi_hz)) {
        ESP_LOGE(TAG, "the SX1262 did not come back");
    }
    return false;
}
