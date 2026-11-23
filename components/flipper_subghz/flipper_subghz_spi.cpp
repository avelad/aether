/* ESP-IDF bridge for the CC1101's half of furi_hal_spi, plus the deadline timer
 * Flipper's driver uses while it waits for the chip. See docs/apps/SUBGHZ.md.
 *
 * SIMPLER THAN THE NFC BRIDGE, and for a reason worth writing down: every
 * CC1101 access in Flipper's driver is ONE full-duplex burst of 1-9 bytes --
 * strobe, register pair, PA table, FIFO -- so each maps exactly onto one
 * hardware-CS transaction of our bus. The ST25R3916 needed a buffered window
 * because its driver holds CS low across several ops; nothing here does.
 *
 * THE BUS OBJECT IS LILYGO'S, AND STAYS LILYGO'S. `chip().cc1101` owns the SPI
 * *device* on that bus; tearing it down is what broke the NFC handoff
 * (docs/apps/NFC.md), so board_subghz wakes that object and leaves it
 * alive while we drive the registers through it. */
#include "radio_bus.h"
#include "sdkconfig.h"

/* The CC1101 rides the keyboard accessory, which both T-Display-P4 revisions
 * take (V2 on its own pins); the AIR has no such connector and links the
 * stubs below, which the LR2021 path never reaches. Same gating as the NFC bridge, for the same reason: without it this
 * file would fail to compile against a driver that has no cc1101 member. */
#if defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4)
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

extern "C" FuriHalCortexTimer furi_hal_cortex_timer_get(uint32_t timeout_us)
{
    FuriHalCortexTimer timer;
    timer.deadline_us = (uint64_t)esp_timer_get_time() + timeout_us;
    return timer;
}

extern "C" bool furi_hal_cortex_timer_is_expired(FuriHalCortexTimer timer)
{
    return (uint64_t)esp_timer_get_time() >= timer.deadline_us;
}

extern "C" void furi_hal_cortex_delay_us(uint32_t microseconds)
{
    esp_rom_delay_us(microseconds);
}

/* --- the bus -------------------------------------------------------------- */

#if FSG_BASE

#include "driver/gpio.h"
#include "lilygo_device_driver.h"

using Driver = lilygo_device_driver::TDisplayP4Driver;
namespace cc1101_pins = lilygo_device_driver::t_display_p4::keyboard_expansion::gpio::t_mix_rf::cc1101;

/* CHIP SELECT IS OURS TO DRIVE, and finding out the hard way is what this
 * comment exists to prevent. The ST25R3916 sits on a bus configured with a
 * hardware CS (the boot log prints `HardwareSpi config cs: 27`), but the
 * CC1101's bus is initialised with `kPinNotConnected` -- LILYGO's own driver
 * lowers the pin by hand around every transfer (cc1101.cpp, Cc1101::Transfer).
 * With CS left high our transfers never reached the chip at all: the reply
 * bytes were whatever the idle line gave, so the very first cc1101_write_reg
 * tripped its CHIP_RDYn assert and the app aborted the moment it opened.
 *
 * So `cs` is a real pin here. Flipper's driver toggles it directly in
 * cc1101_reset(), which is the datasheet's SPI-resync pulse, and the transfer
 * below brackets every burst with it -- one CS assertion per access, which is
 * exactly what the chip's status-byte protocol means by a transaction. */
static const GpioPin s_subghz_cs = {cc1101_pins::kCs};

/* MISO stays a sentinel, and that is not laziness. Flipper's cc1101_spi_trx
 * polls MISO for CHIP_RDYn *before* the transfer, when CS is still high and the
 * line means nothing; a real read there would spin until its timeout on every
 * access. flipper_core answers a sentinel with false ("ready"), and the poll
 * that actually matters -- MISO low while CS is low -- is done below, where
 * LILYGO does it too. */
static const GpioPin s_subghz_miso = {-1};

FuriHalSpiBusHandle furi_hal_spi_bus_handle_subghz = {&s_subghz_cs, &s_subghz_miso};

static cpp_bus_driver::HardwareSpi *fsg_spi(void)
{
    return Driver::GetInstance().bus().cc1101_spi_bus.get();
}

/* The pin is already an output by the time any of this runs -- LILYGO's
 * InitCc1101 configures it and parks it high -- but claiming it once here keeps
 * the bridge independent of that ordering. */
static void fsg_cs_init(void)
{
    static bool done = false;
    if (done) {
        return;
    }
    gpio_set_direction((gpio_num_t)cc1101_pins::kCs, GPIO_MODE_OUTPUT);
    gpio_set_level((gpio_num_t)cc1101_pins::kCs, 1);
    done = true;
}

/* CHIP_RDYn: the chip pulls MISO low once its regulator and crystal are up.
 * Only meaningful with CS asserted. */
static bool fsg_wait_ready(uint32_t timeout_ms)
{
    const int64_t deadline = esp_timer_get_time() + (int64_t)timeout_ms * 1000;
    while (gpio_get_level((gpio_num_t)cc1101_pins::kMiso)) {
        if (esp_timer_get_time() >= deadline) {
            return false;
        }
        esp_rom_delay_us(1);
    }
    return true;
}

/* The datasheet's manual reset (10.3.1), with the delays LILYGO measured on
 * this board: CSn high, low, high, low, wait for CHIP_RDYn, strobe SRES, wait
 * again. Flipper's cc1101_reset() does the same dance with 1 us between edges,
 * which their STM32 stretches and this bus does not -- the chip came out of it
 * unsynchronised, and the register write that followed read back a status byte
 * with CHIP_RDYn still set, which is the assert that aborted the firmware.
 *
 * It lives in the bridge rather than in flipper_subghz_chip.c because the two
 * lines it needs, CS and MISO, are the two this file owns. */
extern "C" bool flipper_subghz_bus_reset(void)
{
    auto *spi = fsg_spi();
    if (!spi) {
        return false;
    }
    fsg_cs_init();
    radio_bus_lock();   /* CS is low across all of this: see radio_bus.h */

    const gpio_num_t cs = (gpio_num_t)cc1101_pins::kCs;
    gpio_set_level(cs, 1);
    esp_rom_delay_us(5);
    gpio_set_level(cs, 0);
    esp_rom_delay_us(10);
    gpio_set_level(cs, 1);
    esp_rom_delay_us(50);
    gpio_set_level(cs, 0);

    bool ok = fsg_wait_ready(10);
    if (ok) {
        uint8_t cmd = 0x30; /* CC1101_STROBE_SRES */
        uint8_t status = 0xFF;
        ok = spi->WriteRead(&cmd, &status, 1);
    }
    /* SRES restarts the crystal; the chip says so by pulling MISO low again. */
    if (ok) {
        ok = fsg_wait_ready(10);
    }

    gpio_set_level(cs, 1);
    radio_bus_unlock();
    esp_rom_delay_us(100);
    return ok;
}

extern "C" bool furi_hal_spi_bus_trx(const FuriHalSpiBusHandle *handle, uint8_t *tx_buffer,
    uint8_t *rx_buffer, size_t size, uint32_t timeout_ms)
{
    (void)handle;
    auto *spi = fsg_spi();
    if (!spi || size == 0) {
        return false;
    }

    fsg_cs_init();
    /* THE BUS IS OURS FROM CS LOW TO CS HIGH, not only for the transaction:
     * the SX1262 shares it, and LoRa clocked while CS is low and we wait for
     * CHIP_RDYn reaches the CC1101 as commands (radio_bus.h). */
    radio_bus_lock();
    gpio_set_level((gpio_num_t)cc1101_pins::kCs, 0);
    bool ok = fsg_wait_ready(timeout_ms ? timeout_ms : 5);
    /* WriteRead is full duplex over one CS assertion, which is what the chip's
     * status byte protocol expects: byte 0 of the reply is the status for the
     * command in byte 0 of the request. */
    if (ok) {
        ok = spi->WriteRead(tx_buffer, rx_buffer, size);
    }
    gpio_set_level((gpio_num_t)cc1101_pins::kCs, 1);
    radio_bus_unlock();
    return ok;
}

#else /* no keyboard accessory on this board */

static const GpioPin s_subghz_cs = {-1};
static const GpioPin s_subghz_miso = {-1};
FuriHalSpiBusHandle furi_hal_spi_bus_handle_subghz = {&s_subghz_cs, &s_subghz_miso};

extern "C" bool furi_hal_spi_bus_trx(const FuriHalSpiBusHandle *handle, uint8_t *tx_buffer,
    uint8_t *rx_buffer, size_t size, uint32_t timeout_ms)
{
    (void)handle;
    (void)tx_buffer;
    (void)rx_buffer;
    (void)size;
    (void)timeout_ms;
    return false;
}

extern "C" bool flipper_subghz_bus_reset(void)
{
    return false;
}

#endif
