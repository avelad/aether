/* The CC1101, driven through Flipper's own register driver.
 *
 * This is the file that replaces upstream's targets/f7/furi_hal/furi_hal_subghz.c
 * -- the one STM32-specific piece of their sub-GHz stack. Everything it does to
 * the chip is theirs (their driver, their preset tables); what changed is the
 * timing engine underneath (RMT, see flipper_subghz_rmt.c) and the bus
 * (flipper_subghz_spi.cpp). See docs/apps/SUBGHZ.md.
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
#include <furi_hal_cortex.h>
#include <lib/subghz/devices/cc1101_configs.h>

static const char *TAG = "subghz_chip";

#define HANDLE (&furi_hal_spi_bus_handle_subghz)

/* Lives in flipper_subghz_spi.cpp, which owns CS and MISO. Declared here
 * rather than in a header because nothing outside this file may reset a radio
 * out from under the driver. */
bool flipper_subghz_bus_reset(void);

static uint8_t s_version;
static bool s_connected;

static const uint8_t *preset_regs(flipper_subghz_preset_t preset)
{
    switch (preset) {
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

/* --- our own accessors ----------------------------------------------------
 *
 * WHY THESE EXIST, given that Flipper's cc1101.c has all of them already.
 *
 * Every accessor in that file ends in assert() on the status byte the chip
 * returns. On a Flipper that is a debug aid; here it is a firmware abort, and
 * three flashes of this app proved it: the board rebooted into the restored
 * app, aborted again, and sat in a reset loop. A radio that does not answer
 * must produce a message on screen, never a panic.
 *
 * So the transfers are ours and the KNOWLEDGE stays theirs -- the register
 * addresses, the preset tables, and the frequency word's arithmetic below are
 * all upstream's, unchanged. Each of these returns false instead of aborting,
 * and says what came back.
 *
 * Bit 7 of every byte the CC1101 clocks out is CHIP_RDYn: set means the chip's
 * regulator or crystal is not up and nothing else in the reply is meaningful. */

static bool chip_read_reg(uint8_t reg, uint8_t *value, uint8_t *status)
{
    uint8_t tx[2] = {(uint8_t)(reg | CC1101_READ), 0x00};
    uint8_t rx[2] = {0xFF, 0xFF};
    if (!furi_hal_spi_bus_trx(HANDLE, tx, rx, sizeof(tx), CC1101_TIMEOUT)) {
        if (status) {
            *status = 0xFF;
        }
        return false;
    }
    if (status) {
        *status = rx[0];
    }
    if (value) {
        *value = rx[1];
    }
    return (rx[0] & 0x80) == 0;
}

static bool chip_write_reg(uint8_t reg, uint8_t value)
{
    uint8_t tx[2] = {reg, value};
    uint8_t rx[2] = {0xFF, 0xFF};
    if (!furi_hal_spi_bus_trx(HANDLE, tx, rx, sizeof(tx), CC1101_TIMEOUT)) {
        return false;
    }
    return ((rx[0] | rx[1]) & 0x80) == 0;
}

/* A command strobe is one byte out, one status byte back. */
static bool chip_strobe(uint8_t strobe, uint8_t *status)
{
    uint8_t tx[1] = {strobe};
    uint8_t rx[1] = {0xFF};
    if (!furi_hal_spi_bus_trx(HANDLE, tx, rx, sizeof(tx), CC1101_TIMEOUT)) {
        if (status) {
            *status = 0xFF;
        }
        return false;
    }
    if (status) {
        *status = rx[0];
    }
    return (rx[0] & 0x80) == 0;
}

/* The state machine's current state lives in bits 4-6 of any status byte. */
static bool chip_wait_state(uint8_t state, uint32_t timeout_us)
{
    const uint32_t steps = timeout_us / 100u + 1u;
    for (uint32_t i = 0; i < steps; i++) {
        uint8_t status = 0xFF;
        if (chip_strobe(CC1101_STROBE_SNOP, &status) && ((status >> 4) & 0x07) == state) {
            return true;
        }
        furi_hal_cortex_delay_us(100);
    }
    return false;
}

/* --- the chip -------------------------------------------------------------- */

/* PROVE THE BUS BEFORE ANYTHING ELSE. This is also the diagnostic that told us
 * chip select was the original fault: it reports the raw status and version
 * bytes, which distinguishes "the accessory is not answering" from "the
 * accessory answered something unexpected". */
static bool chip_probe(uint8_t *status_out, uint8_t *version_out)
{
    if (!chip_read_reg(CC1101_STATUS_VERSION | CC1101_BURST, version_out, status_out)) {
        return false;
    }
    return true;
}

bool flipper_subghz_chip_begin(void)
{
    s_connected = false;

    furi_hal_spi_acquire(HANDLE);
    uint8_t status = 0xFF;
    uint8_t version = 0xFF;
    const bool answered = chip_probe(&status, &version);
    furi_hal_spi_release(HANDLE);

    if (!answered) {
        ESP_LOGE(TAG, "CC1101 did not answer: status=0x%02X version=0x%02X", status, version);
        return false;
    }

    furi_hal_spi_acquire(HANDLE);
    const bool reset_ok = flipper_subghz_bus_reset();
    const bool iocfg_ok = chip_write_reg(CC1101_IOCFG0, CC1101IocfgHighImpedance);
    uint8_t partnumber = 0xFF;
    uint8_t st_part = 0xFF;
    uint8_t st_ver = 0xFF;
    const bool part_ok = chip_read_reg(CC1101_STATUS_PARTNUM | CC1101_BURST, &partnumber, &st_part);
    const bool ver_ok = chip_read_reg(CC1101_STATUS_VERSION | CC1101_BURST, &s_version, &st_ver);
    furi_hal_spi_release(HANDLE);

    if (!reset_ok || !iocfg_ok || !part_ok || !ver_ok) {
        ESP_LOGE(TAG, "CC1101 refused bring-up (reset=%d iocfg=%d part=%d/0x%02X ver=%d/0x%02X)", reset_ok,
            iocfg_ok, part_ok, st_part, ver_ok, st_ver);
        return false;
    }

    /* TI's part number for a CC1101 is 0; 0x00 and 0xFF are what a bus with
     * nothing on it returns, so those two are the version test, not an equality
     * against a value we would then have to chase. */
    s_connected = (partnumber == 0) && (s_version != 0x00) && (s_version != 0xFF);
    if (!s_connected) {
        ESP_LOGE(TAG, "no CC1101: partnum=0x%02X version=0x%02X", partnumber, s_version);
        return false;
    }
    ESP_LOGI(TAG, "CC1101 version 0x%02X", s_version);
    return true;
}

void flipper_subghz_chip_end(void)
{
    furi_hal_spi_acquire(HANDLE);
    chip_strobe(CC1101_STROBE_SIDLE, NULL);
    chip_write_reg(CC1101_IOCFG0, CC1101IocfgHighImpedance);
    chip_strobe(CC1101_STROBE_SPWD, NULL);
    furi_hal_spi_release(HANDLE);
    s_connected = false;
}

bool flipper_subghz_chip_is_connected(void)
{
    return s_connected;
}

uint8_t flipper_subghz_chip_version(void)
{
    return s_version;
}

void flipper_subghz_chip_load_preset(flipper_subghz_preset_t preset)
{
    const uint8_t *data = preset_regs(preset);

    furi_hal_spi_acquire(HANDLE);
    flipper_subghz_bus_reset();

    size_t i = 0;
    while (data[i]) { /* the table is address/value pairs, 0-terminated */
        if (!chip_write_reg(data[i], data[i + 1])) {
            ESP_LOGW(TAG, "preset register 0x%02X refused", data[i]);
        }
        i += 2;
    }

    /* The eight PA values sit straight after the terminator -- upstream's
     * layout, so the power a preset implies travels with it. One burst write:
     * address, then the eight bytes. */
    uint8_t tx[9] = {CC1101_PATABLE | CC1101_BURST};
    uint8_t rx[9] = {0};
    memcpy(&tx[1], &data[i + 2], 8);
    if (!furi_hal_spi_bus_trx(HANDLE, tx, rx, sizeof(tx), CC1101_TIMEOUT) || (rx[0] & 0x80)) {
        ESP_LOGW(TAG, "PA table refused (status 0x%02X)", rx[0]);
    }
    furi_hal_spi_release(HANDLE);
}

uint32_t flipper_subghz_chip_set_frequency(uint32_t hz)
{
    /* Upstream's arithmetic, unchanged: the synthesiser's word is the frequency
     * scaled by 2^16 over the 26 MHz crystal, and the chip quantises to it. */
    const uint64_t word = (uint64_t)hz * CC1101_FDIV / CC1101_QUARTZ;
    if ((word & CC1101_FMASK) != word) {
        ESP_LOGE(TAG, "frequency %lu Hz out of range", (unsigned long)hz);
        return 0;
    }

    furi_hal_spi_acquire(HANDLE);
    chip_strobe(CC1101_STROBE_SIDLE, NULL);
    bool ok = chip_write_reg(CC1101_FREQ2, (word >> 16) & 0xFF);
    ok = chip_write_reg(CC1101_FREQ1, (word >> 8) & 0xFF) && ok;
    ok = chip_write_reg(CC1101_FREQ0, (word >> 0) & 0xFF) && ok;
    if (ok) {
        chip_strobe(CC1101_STROBE_SCAL, NULL);
    }
    /* Calibration parks the state machine back in IDLE; if it did not, every
     * later strobe would be answered from the wrong state. */
    const bool idle = chip_wait_state(CC1101StateIDLE, 10000);
    furi_hal_spi_release(HANDLE);

    if (!ok || !idle) {
        ESP_LOGW(TAG, "frequency set incomplete (write=%d idle=%d)", ok, idle);
    }
    return (uint32_t)(word * CC1101_QUARTZ / CC1101_FDIV);
}

void flipper_subghz_chip_rx(void)
{
    furi_hal_spi_acquire(HANDLE);
    chip_strobe(CC1101_STROBE_SRX, NULL);
    furi_hal_spi_release(HANDLE);
}

void flipper_subghz_chip_tx(void)
{
    furi_hal_spi_acquire(HANDLE);
    chip_strobe(CC1101_STROBE_STX, NULL);
    furi_hal_spi_release(HANDLE);
}

void flipper_subghz_chip_idle(void)
{
    furi_hal_spi_acquire(HANDLE);
    chip_strobe(CC1101_STROBE_SIDLE, NULL);
    furi_hal_spi_release(HANDLE);
}

/* --- spectrum: hopping on stored calibrations ------------------------------
 *
 * The analyser's path tunes the way a receiver does: SIDLE, frequency, SCAL,
 * wait for IDLE -- and then SRX calibrates AGAIN, because every Flipper preset
 * sets MCSM0.FS_AUTOCAL. Two ~720 us calibrations per channel is fine for 35
 * channels and is the whole budget of a 70-step sweep.
 *
 * The datasheet's frequency-hopping recipe (CC1101 §28.2) is the way out:
 * calibrate every step once, keep FSCAL3/2/1, and on each hop write the
 * frequency and its calibration together, with autocalibration off. What is
 * left per step is the IDLE->RX settling and the RSSI's own response time. */

bool flipper_subghz_chip_spectrum_begin(uint8_t chanbw)
{
    flipper_subghz_chip_load_preset(FLIPPER_SUBGHZ_PRESET_OOK650);
    furi_hal_spi_acquire(HANDLE);
    /* CHANBW_E/M in the top nibble; DRATE_E = 0xA (30 kBaud) below it.
     *
     * THE DATA RATE IS WHAT SETS THE RSSI'S PACE, not the filter alone. With
     * the preset's 3.79 kBaud a fresh reading took over 800 us after SRX:
     * measured on V1 by hopping between 919 MHz (clean, -91 dBm)
     * and a steady carrier at 920 MHz (-61 dBm), where every shorter wait read
     * the PREVIOUS step's level. Nothing is demodulated here, so the rate is
     * free: from DRATE_E 0xA up, settling is down to the filter's own
     * (812 kHz ~200 us, 203 kHz ~400, 101 kHz ~600, 58 kHz ~800), and 0xA is
     * the one that reads closest to the receive preset (-63 against -61 dBm on
     * that carrier; 0xC read -67). */
    bool ok = chip_write_reg(CC1101_MDMCFG4, (uint8_t)((chanbw & 0xF0) | 0x0A));
    /* FS_AUTOCAL = 0 (bits 5:4), PO_TIMEOUT as the preset had it. */
    ok = chip_write_reg(CC1101_MCSM0, 0x08) && ok;
    /* GDO0 is the async data line in the preset; nothing listens to it here. */
    ok = chip_write_reg(CC1101_IOCFG0, CC1101IocfgHighImpedance) && ok;
    furi_hal_spi_release(HANDLE);
    return ok;
}

static bool chip_burst_write(uint8_t reg, const uint8_t *data, size_t n)
{
    uint8_t tx[8] = {(uint8_t)(reg | CC1101_BURST)};
    uint8_t rx[8] = {0};
    if (n > sizeof(tx) - 1) {
        return false;
    }
    memcpy(&tx[1], data, n);
    if (!furi_hal_spi_bus_trx(HANDLE, tx, rx, n + 1, CC1101_TIMEOUT)) {
        return false;
    }
    return (rx[0] & 0x80) == 0;
}

static uint32_t freq_word(uint32_t hz)
{
    return (uint32_t)((uint64_t)hz * CC1101_FDIV / CC1101_QUARTZ);
}

bool flipper_subghz_chip_calibrate(uint32_t hz, uint8_t fscal[3])
{
    const uint32_t word = freq_word(hz);
    if ((word & CC1101_FMASK) != word) {
        return false;
    }
    const uint8_t f[3] = {(uint8_t)(word >> 16), (uint8_t)(word >> 8), (uint8_t)word};

    furi_hal_spi_acquire(HANDLE);
    chip_strobe(CC1101_STROBE_SIDLE, NULL);
    bool ok = chip_burst_write(CC1101_FREQ2, f, 3);
    if (ok) {
        chip_strobe(CC1101_STROBE_SCAL, NULL);
    }
    ok = chip_wait_state(CC1101StateIDLE, 10000) && ok;
    ok = chip_read_reg(CC1101_FSCAL3 | CC1101_BURST, &fscal[0], NULL) && ok;
    ok = chip_read_reg(CC1101_FSCAL2 | CC1101_BURST, &fscal[1], NULL) && ok;
    ok = chip_read_reg(CC1101_FSCAL1 | CC1101_BURST, &fscal[2], NULL) && ok;
    furi_hal_spi_release(HANDLE);
    return ok;
}

bool flipper_subghz_chip_hop(uint32_t hz, const uint8_t fscal[3])
{
    const uint32_t word = freq_word(hz);
    const uint8_t f[3] = {(uint8_t)(word >> 16), (uint8_t)(word >> 8), (uint8_t)word};

    furi_hal_spi_acquire(HANDLE);
    chip_strobe(CC1101_STROBE_SIDLE, NULL);
    bool ok = chip_burst_write(CC1101_FREQ2, f, 3);
    ok = chip_burst_write(CC1101_FSCAL3, fscal, 3) && ok;
    ok = chip_strobe(CC1101_STROBE_SRX, NULL) && ok;
    furi_hal_spi_release(HANDLE);
    return ok;
}

float flipper_subghz_chip_rssi(void)
{
    uint8_t raw = 0;
    furi_hal_spi_acquire(HANDLE);
    const bool ok = chip_read_reg(CC1101_STATUS_RSSI | CC1101_BURST, &raw, NULL);
    furi_hal_spi_release(HANDLE);
    if (!ok) {
        return -127.0f;
    }

    /* The datasheet's conversion: two's complement, half-dB steps, minus the
     * 74 dB offset for the 868 MHz front end. */
    return ((float)(int8_t)raw / 2.0f) - 74.0f;
}

/* --- packet mode, for board_radio.h ----------------------------------------
 *
 * The chip's own packet handler instead of the RMT: a fixed number of bytes
 * after a 16-bit sync word, read out of the 64-byte RX FIFO by the caller's
 * task about every millisecond (at 100 kbps the FIFO holds ~5 ms). The
 * register set comes from board_radio_calc.c and is written over Flipper's FM
 * preset, which leaves everything else as the RMT path has it. */

bool flipper_subghz_packet_begin(const uint8_t (*regs)[2], size_t count)
{
    furi_hal_spi_acquire(HANDLE);
    bool ok = chip_strobe(CC1101_STROBE_SIDLE, NULL);
    for (size_t i = 0; ok && i < count; i++) {
        ok = chip_write_reg(regs[i][0], regs[i][1]);
    }
    ok = ok && chip_strobe(CC1101_STROBE_SFRX, NULL) && chip_strobe(CC1101_STROBE_SFTX, NULL) &&
         chip_strobe(CC1101_STROBE_SRX, NULL);
    furi_hal_spi_release(HANDLE);
    return ok;
}

int flipper_subghz_packet_level(void)
{
    /* Errata SWRZ020: RXBYTES can be read while it changes, so read it until
     * two reads agree. */
    uint8_t a = 0;
    uint8_t b = 0;
    furi_hal_spi_acquire(HANDLE);
    bool ok = chip_read_reg(CC1101_STATUS_RXBYTES | CC1101_BURST, &a, NULL);
    for (int i = 0; ok && i < 4; i++) {
        ok = chip_read_reg(CC1101_STATUS_RXBYTES | CC1101_BURST, &b, NULL);
        if (a == b) {
            break;
        }
        a = b;
    }
    furi_hal_spi_release(HANDLE);
    if (!ok) {
        return -1;
    }
    return (a & 0x80) ? -2 : (a & 0x7F);
}

bool flipper_subghz_packet_read(uint8_t *dst, size_t n)
{
    uint8_t tx[65];
    uint8_t rx[65];
    if (n == 0 || n > 64) {
        return false;
    }
    tx[0] = CC1101_FIFO | CC1101_READ | CC1101_BURST;
    memset(tx + 1, 0, n);
    furi_hal_spi_acquire(HANDLE);
    const bool ok = furi_hal_spi_bus_trx(HANDLE, tx, rx, n + 1, CC1101_TIMEOUT);
    furi_hal_spi_release(HANDLE);
    if (ok) {
        memcpy(dst, rx + 1, n);
    }
    return ok;
}

bool flipper_subghz_packet_restart(void)
{
    furi_hal_spi_acquire(HANDLE);
    const bool ok = chip_strobe(CC1101_STROBE_SIDLE, NULL) && chip_strobe(CC1101_STROBE_SFRX, NULL) &&
                    chip_strobe(CC1101_STROBE_SRX, NULL);
    furi_hal_spi_release(HANDLE);
    return ok;
}
