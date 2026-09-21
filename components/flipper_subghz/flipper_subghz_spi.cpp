/* ESP-IDF bridge for the CC1101's half of furi_hal_spi, plus the deadline timer
 * Flipper's driver uses while it waits for the chip. See docs/SUBGHZ-PORT.md.
 *
 * SIMPLER THAN THE NFC BRIDGE, and for a reason worth writing down: every
 * CC1101 access in Flipper's driver is ONE full-duplex burst of 1-9 bytes --
 * strobe, register pair, PA table, FIFO -- so each maps exactly onto one
 * hardware-CS transaction of our bus. The ST25R3916 needed a buffered window
 * because its driver holds CS low across several ops; nothing here does.
 *
 * THE BUS OBJECT IS LILYGO'S, AND STAYS LILYGO'S. `chip().cc1101` owns the SPI
 * *device* on that bus; tearing it down is what broke the NFC handoff
 * (docs/FLIPPER-NFC-PORT.md), so board_subghz wakes that object and leaves it
 * alive while we drive the registers through it. */
#include "sdkconfig.h"

/* The CC1101 rides the keyboard accessory, which exists on the V1 base board
 * only -- V2 has no expansion connector for it and the AIR is a different
 * board. Same gating as the NFC bridge, for the same reason: without it this
 * file would fail to compile against a driver that has no cc1101 member. */
#if defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4) && \
    !defined(CONFIG_LILYGO_DEVICE_DRIVER_DEVICE_VERSION_V2)
#define FSG_BASE 1
#else
#define FSG_BASE 0
#endif

extern "C" {
#include "furi.h"
#include "furi_hal_cortex.h"
}

#include "esp_timer.h"

/* --- the deadline timer (furi_hal_cortex) --------------------------------- */

extern "C" FuriHalCortexTimer furi_hal_cortex_timer_get(uint32_t timeout_us) {
    FuriHalCortexTimer timer;
    timer.deadline_us = (uint64_t)esp_timer_get_time() + timeout_us;
    return timer;
}

extern "C" bool furi_hal_cortex_timer_is_expired(FuriHalCortexTimer timer) {
    return (uint64_t)esp_timer_get_time() >= timer.deadline_us;
}

extern "C" void furi_hal_cortex_delay_us(uint32_t microseconds) {
    esp_rom_delay_us(microseconds);
}

/* --- the bus -------------------------------------------------------------- */

/* Two sentinels, not pins. CS is driven by the bus in hardware, and MISO is not
 * reachable while it is low -- flipper_core's GPIO shim answers a sentinel read
 * with false, which for the CC1101's CHIP_RDYn poll reads as "ready". */
static const GpioPin s_subghz_cs = {-1};
static const GpioPin s_subghz_miso = {-1};
FuriHalSpiBusHandle furi_hal_spi_bus_handle_subghz = {&s_subghz_cs, &s_subghz_miso};

#if FSG_BASE

#include "lilygo_device_driver.h"

using Driver = lilygo_device_driver::TDisplayP4Driver;

static cpp_bus_driver::HardwareSpi* fsg_spi(void) {
    return Driver::GetInstance().bus().cc1101_spi_bus.get();
}

extern "C" bool furi_hal_spi_bus_trx(
    const FuriHalSpiBusHandle* handle,
    uint8_t* tx_buffer,
    uint8_t* rx_buffer,
    size_t size,
    uint32_t timeout_ms) {
    (void)handle;
    (void)timeout_ms;
    auto* spi = fsg_spi();
    if(!spi || size == 0) return false;
    /* WriteRead is full duplex over one CS assertion, which is what the chip's
     * status byte protocol expects: byte 0 of the reply is the status for the
     * command in byte 0 of the request. */
    return spi->WriteRead(tx_buffer, rx_buffer, size);
}

#else /* no keyboard accessory on this board */

extern "C" bool furi_hal_spi_bus_trx(
    const FuriHalSpiBusHandle* handle,
    uint8_t* tx_buffer,
    uint8_t* rx_buffer,
    size_t size,
    uint32_t timeout_ms) {
    (void)handle;
    (void)tx_buffer;
    (void)rx_buffer;
    (void)size;
    (void)timeout_ms;
    return false;
}

#endif
