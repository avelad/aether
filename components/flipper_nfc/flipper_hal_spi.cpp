/* ESP-IDF bridge for Flipper's furi_hal_spi + the cs half of furi_hal_gpio, plus
 * furi_crash. See docs/FLIPPER-NFC-PORT.md.
 *
 * Flipper's st25r3916 driver drives chip-select by hand around a burst of SPI
 * ops. Our bus (cpp_bus_driver, the same object the RFAL path uses) drives CS in
 * hardware, one assertion per transfer, so we cannot lower CS and issue several
 * transfers under it. Instead the shim BUFFERS: the cs marker going low opens a
 * window and clears the accumulator; each tx appends to it; an rx (always the
 * last op of a read) flushes the accumulator plus its own length as ONE
 * full-duplex transfer and returns the tail; the cs marker going high flushes a
 * write-only window as one Write. Every window becomes exactly one hardware-CS
 * transaction, which is what the chip expects. */
#include "sdkconfig.h"

/* The ST25R3916 (and its st25r3916_spi_bus) exists only on the non-V2 base
 * board -- a V2 carries an LR2021 instead. Match the RFAL path's own gating. */
#if defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4) && \
    !defined(CONFIG_LILYGO_DEVICE_DRIVER_DEVICE_VERSION_V2)
#define FNFC_BASE 1
#else
#define FNFC_BASE 0
#endif

extern "C" {
#include "furi.h"
}

#include "esp_log.h"

static const char* TAG = "flipper_nfc";

extern "C" void furi_crash_impl(const char* message) {
    ESP_LOGE(TAG, "CRASH: %s", message ? message : "(null)");
    abort();
}

#if FNFC_BASE

#include "esp_heap_caps.h"
#include "lilygo_device_driver.h"

using Driver = lilygo_device_driver::TDisplayP4Driver;

/* The cs marker. Only its address matters; the value is never used as a pin. */
static const GpioPin s_nfc_cs = {-1};
FuriHalSpiBusHandle furi_hal_spi_bus_handle_nfc = {&s_nfc_cs};

#define FNFC_BUFCAP 544 /* ST25R3916 FIFO (512) + command headroom */
static uint8_t* s_acc; /* tx accumulator for the open cs window (PSRAM)   */
static uint8_t* s_rx;  /* scratch for the full-duplex flush (PSRAM)       */
static size_t s_acclen;
static bool s_window;

static bool fnfc_bufs(void) {
    if(!s_acc) s_acc = (uint8_t*)heap_caps_malloc(FNFC_BUFCAP, MALLOC_CAP_SPIRAM);
    if(!s_rx) s_rx = (uint8_t*)heap_caps_malloc(FNFC_BUFCAP, MALLOC_CAP_SPIRAM);
    return s_acc != nullptr && s_rx != nullptr;
}

static cpp_bus_driver::HardwareSpi* fnfc_spi(void) {
    return Driver::GetInstance().bus().st25r3916_spi_bus.get();
}

extern "C" void furi_hal_gpio_write(const GpioPin* gpio, bool level) {
    if(gpio == &s_nfc_cs) {
        if(!level) { /* CS low: open a fresh window */
            s_window = true;
            s_acclen = 0;
        } else { /* CS high: flush a write-only window */
            if(s_window && s_acclen > 0) {
                auto* spi = fnfc_spi();
                if(spi) spi->Write(s_acc, s_acclen);
            }
            s_window = false;
            s_acclen = 0;
        }
        return;
    }
    /* A real pin (used from later layers). */
    gpio_set_level((gpio_num_t)gpio->pin, level ? 1 : 0);
}

extern "C" bool furi_hal_gpio_read(const GpioPin* gpio) {
    if(gpio == &s_nfc_cs) return false;
    return gpio_get_level((gpio_num_t)gpio->pin) != 0;
}

extern "C" bool furi_hal_spi_bus_tx(
    const FuriHalSpiBusHandle* handle,
    const uint8_t* buffer,
    size_t size,
    uint32_t timeout_ms) {
    (void)handle;
    (void)timeout_ms;
    if(!fnfc_bufs()) return false;
    if(s_acclen + size > FNFC_BUFCAP) return false;
    memcpy(s_acc + s_acclen, buffer, size);
    s_acclen += size;
    return true;
}

extern "C" bool furi_hal_spi_bus_rx(
    const FuriHalSpiBusHandle* handle,
    uint8_t* buffer,
    size_t size,
    uint32_t timeout_ms) {
    (void)handle;
    (void)timeout_ms;
    if(!fnfc_bufs()) return false;
    const size_t total = s_acclen + size;
    if(total > FNFC_BUFCAP) return false;
    /* The accumulated command, then `size` dummy bytes to clock the reply out. */
    memset(s_acc + s_acclen, 0, size);
    auto* spi = fnfc_spi();
    if(!spi || !spi->WriteRead(s_acc, s_rx, total)) return false;
    memcpy(buffer, s_rx + s_acclen, size);
    s_acclen = 0; /* consumed; window stays open until cs goes high */
    return true;
}

extern "C" void furi_hal_spi_acquire(const FuriHalSpiBusHandle* handle) {
    (void)handle;
}
extern "C" void furi_hal_spi_release(const FuriHalSpiBusHandle* handle) {
    (void)handle;
}

#else /* not the base board: no ST25R3916 */

static const GpioPin s_nfc_cs = {-1};
FuriHalSpiBusHandle furi_hal_spi_bus_handle_nfc = {&s_nfc_cs};
extern "C" void furi_hal_gpio_write(const GpioPin* g, bool l) { (void)g; (void)l; }
extern "C" bool furi_hal_gpio_read(const GpioPin* g) { (void)g; return false; }
extern "C" bool furi_hal_spi_bus_tx(
    const FuriHalSpiBusHandle* h, const uint8_t* b, size_t s, uint32_t t) {
    (void)h; (void)b; (void)s; (void)t; return false;
}
extern "C" bool furi_hal_spi_bus_rx(
    const FuriHalSpiBusHandle* h, uint8_t* b, size_t s, uint32_t t) {
    (void)h; (void)b; (void)s; (void)t; return false;
}
extern "C" void furi_hal_spi_acquire(const FuriHalSpiBusHandle* h) { (void)h; }
extern "C" void furi_hal_spi_release(const FuriHalSpiBusHandle* h) { (void)h; }

#endif
