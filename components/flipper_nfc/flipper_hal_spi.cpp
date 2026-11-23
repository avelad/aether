/* ESP-IDF bridge for the ST25R3916's half of furi_hal_spi, and the meaning of
 * its chip-select sentinel. See docs/apps/NFC.md.
 *
 * Flipper's st25r3916 driver drives chip-select by hand around a burst of SPI
 * ops. Our bus (cpp_bus_driver, the same object the RFAL path uses) drives CS in
 * hardware, one assertion per transfer, so we cannot lower CS and issue several
 * transfers under it. Instead the shim BUFFERS: the cs marker going low opens a
 * window and clears the accumulator; each tx appends to it; an rx (always the
 * last op of a read) flushes the accumulator plus its own length as ONE
 * full-duplex transfer and returns the tail; the cs marker going high flushes a
 * write-only window as one Write. Every window becomes exactly one hardware-CS
 * transaction, which is what the chip expects. AIR uses the same command
 * windows over I2C: Write, or WriteRead with a repeated start and no SPI dummy
 * clocks. The existing RFAL I2C device supplies its address and shared bus. */
#include "sdkconfig.h"

/* The accessory reader uses SPI on V1/V2; AIR's onboard reader uses I2C. */
#if defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4) || defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4_AIR)
#define FNFC_HAS_CHIP 1
#else
#define FNFC_HAS_CHIP 0
#endif

extern "C" {
#include "furi.h"
}

#include "esp_log.h"
#include "radio_bus.h"

#if FNFC_HAS_CHIP

#include "esp_heap_caps.h"
#include "lilygo_device_driver.h"

#if defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4_AIR)
using Driver = lilygo_device_driver::TDisplayP4AirDriver;
#else
using Driver = lilygo_device_driver::TDisplayP4Driver;
#endif

/* The cs marker. Only its address matters; the value is never used as a pin. */
static const GpioPin s_nfc_cs = {-1};
FuriHalSpiBusHandle furi_hal_spi_bus_handle_nfc = {&s_nfc_cs, &s_nfc_cs};

#define FNFC_BUFCAP 544 /* ST25R3916 FIFO (512) + command headroom */
static uint8_t *s_acc; /* tx accumulator for the open cs window (PSRAM)   */
#if !defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4_AIR)
static uint8_t *s_rx;  /* scratch for the full-duplex flush (PSRAM)       */
#endif
static size_t s_acclen;
static bool s_window;

static bool fnfc_bufs(void)
{
    if (!s_acc) {
        s_acc = (uint8_t *)heap_caps_malloc(FNFC_BUFCAP, MALLOC_CAP_SPIRAM);
    }
#if defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4_AIR)
    return s_acc != nullptr;
#else
    if (!s_rx) {
        s_rx = (uint8_t *)heap_caps_malloc(FNFC_BUFCAP, MALLOC_CAP_SPIRAM);
    }
    return s_acc != nullptr && s_rx != nullptr;
#endif
}

#if defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4_AIR)
static cpp_bus_driver::HardwareI2c *fnfc_i2c(void)
{
    return Driver::GetInstance().bus().st25r3916_i2c_bus.get();
}
#else
static cpp_bus_driver::HardwareSpi *fnfc_spi(void)
{
    return Driver::GetInstance().bus().st25r3916_spi_bus.get();
}
#endif

/* The cs sentinel's meaning, handed to the shared GPIO shim (flipper_core).
 * Installed at startup; see the constructor below. */
static void fnfc_cs_marker(const GpioPin *gpio, bool level)
{
    if (gpio != &s_nfc_cs) {
        return;
    }
    if (!level) { /* CS low: open a fresh window */
#if !defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4_AIR)
        radio_bus_lock();
#endif
        s_window = true;
        s_acclen = 0;
    } else { /* CS high: flush a write-only window */
        if (s_window && s_acclen > 0) {
#if defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4_AIR)
            auto *i2c = fnfc_i2c();
            if (i2c) {
                i2c->Write(s_acc, s_acclen);
            }
#else
            auto *spi = fnfc_spi();
            if (spi) {
                spi->Write(s_acc, s_acclen);
            }
#endif
        }
#if !defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4_AIR)
        if (s_window) {
            radio_bus_unlock();
        }
#endif
        s_window = false;
        s_acclen = 0;
    }
}

/* Installed from a static constructor rather than from furi_hal_nfc_init: the
 * very first thing the driver does is lower CS, so an install that waited for a
 * call site would miss the window it exists to open -- silently, since a missed
 * marker looks like a bus that simply returns nonsense. Nothing else in the
 * image claims a sentinel (the CC1101's reads ready and writes nowhere), so
 * there is no handler to fight over. */
static const struct FnfcMarkerInstaller {
    FnfcMarkerInstaller()
    {
        furi_hal_gpio_set_marker_handler(fnfc_cs_marker);
    }
} s_marker_installer;

extern "C" bool furi_hal_spi_bus_tx(
    const FuriHalSpiBusHandle *handle, const uint8_t *buffer, size_t size, uint32_t timeout_ms)
{
    (void)handle;
    (void)timeout_ms;
    if (!fnfc_bufs()) {
        return false;
    }
    if (s_acclen + size > FNFC_BUFCAP) {
        return false;
    }
    memcpy(s_acc + s_acclen, buffer, size);
    s_acclen += size;
    return true;
}

extern "C" bool furi_hal_spi_bus_rx(
    const FuriHalSpiBusHandle *handle, uint8_t *buffer, size_t size, uint32_t timeout_ms)
{
    (void)handle;
    (void)timeout_ms;
    if (!fnfc_bufs()) {
        return false;
    }
    const size_t total = s_acclen + size;
    if (total > FNFC_BUFCAP) {
        return false;
    }
#if defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4_AIR)
    auto *i2c = fnfc_i2c();
    const bool result = i2c && s_acclen > 0 && i2c->WriteRead(s_acc, s_acclen, buffer, size);
    s_acclen = 0; /* consumed even on failure; CS high must not resend a read */
    return result;
#else
    /* The accumulated command, then `size` dummy bytes to clock the reply out. */
    memset(s_acc + s_acclen, 0, size);
    auto *spi = fnfc_spi();
    if (!spi || !spi->WriteRead(s_acc, s_rx, total)) {
        return false;
    }
    memcpy(buffer, s_rx + s_acclen, size);
    s_acclen = 0; /* consumed; window stays open until cs goes high */
    return true;
#endif
}

#else /* unsupported board: no ST25R3916 */

static const GpioPin s_nfc_cs = {-1};
FuriHalSpiBusHandle furi_hal_spi_bus_handle_nfc = {&s_nfc_cs, &s_nfc_cs};

extern "C" bool furi_hal_spi_bus_tx(const FuriHalSpiBusHandle *h, const uint8_t *b, size_t s, uint32_t t)
{
    (void)h;
    (void)b;
    (void)s;
    (void)t;
    return false;
}
extern "C" bool furi_hal_spi_bus_rx(const FuriHalSpiBusHandle *h, uint8_t *b, size_t s, uint32_t t)
{
    (void)h;
    (void)b;
    (void)s;
    (void)t;
    return false;
}

#endif
