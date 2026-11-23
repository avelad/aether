/* The LR2021's Patch RAM: board_lora_pram.h has the contract. */
#include "board_lora_pram.h"

#include <string.h>

#include "board_lora_iq.h"
#include "board_lora_lend.h"
#include "esp_log.h"
#include "lilygo_device_driver.h"
#include "common/lr_context.h"

extern "C" {
#include "lr2021_iq.h"
#include "lr20xx_hal.h"
#include "lr20xx_radio_common.h"
#include "lr20xx_system.h"
}

static const char *TAG = "lora_pram";

static constexpr uint32_t kPramHost = 0x801000;   /* write-only window: reading it stalls the chip */
static constexpr uint32_t kPramCpu = 0x101000;    /* the same words, as the chip's CPU sees them */

static const void *ctx(void)
{
    auto *r = board_lora_lend_chip();
    return r ? r->context() : nullptr;
}

static int status_ok(void)
{
    lr20xx_system_stat1_t s1 = {};
    lr20xx_system_stat2_t s2 = {};
    lr20xx_system_irq_mask_t irq;
    if (lr20xx_system_get_status(ctx(), &s1, &s2, &irq) != LR20XX_STATUS_OK) {
        return LR2021_IQ_IO;
    }
    return (s1.command_status == LR20XX_SYSTEM_CMD_STATUS_OK ||
               s1.command_status == LR20XX_SYSTEM_CMD_STATUS_DATA)
               ? 0
               : LR2021_IQ_DATA;
}

int lr_pram_put(uint16_t op, const uint8_t *a, size_t n)
{
    const uint8_t cmd[2] = {(uint8_t)(op >> 8), (uint8_t)op};
    if (lr20xx_hal_write(ctx(), cmd, 2, a, (uint16_t)n) != LR20XX_HAL_STATUS_OK) {
        return LR2021_IQ_IO;
    }
    return status_ok();
}

int lr_pram_get(uint16_t op, const uint8_t *a, size_t n, uint8_t *out, size_t m)
{
    uint8_t cmd[32] = {(uint8_t)(op >> 8), (uint8_t)op};
    if (n > sizeof cmd - 2) {
        return LR2021_IQ_ARGUMENT;
    }
    if (n) {
        memcpy(cmd + 2, a, n);
    }
    return lr20xx_hal_read(ctx(), cmd, (uint16_t)(n + 2), out, (uint16_t)m) == LR20XX_HAL_STATUS_OK
               ? 0
               : LR2021_IQ_IO;
}

int lr_pram_read(uint32_t addr, uint32_t *w, unsigned count)
{
    if (!count || count > 32) {
        return LR2021_IQ_ARGUMENT;
    }
    const uint8_t a[4] = {(uint8_t)(addr >> 16), (uint8_t)(addr >> 8), (uint8_t)addr, (uint8_t)count};
    uint8_t r[128];
    const int e = lr_pram_get(0x0106, a, sizeof a, r, 4u * count);
    for (unsigned i = 0; !e && i < count; i++) {
        w[i] = ((uint32_t)r[4 * i] << 24) | ((uint32_t)r[4 * i + 1] << 16) | ((uint32_t)r[4 * i + 2] << 8) |
               r[4 * i + 3];
    }
    return e;
}

int lr_pram_write(uint32_t addr, const uint32_t *w, unsigned count)
{
    if (!count || count > 32) {
        return LR2021_IQ_ARGUMENT;
    }
    uint8_t a[3 + 128] = {(uint8_t)(addr >> 16), (uint8_t)(addr >> 8), (uint8_t)addr};
    for (unsigned i = 0; i < count; i++) {
        a[3 + 4 * i] = (uint8_t)(w[i] >> 24);
        a[4 + 4 * i] = (uint8_t)(w[i] >> 16);
        a[5 + 4 * i] = (uint8_t)(w[i] >> 8);
        a[6 + 4 * i] = (uint8_t)w[i];
    }
    return lr_pram_put(0x0104, a, 3 + 4 * count);
}

int lr_pram_write1(uint32_t addr, uint32_t v)
{
    const uint8_t a[11] = {(uint8_t)(addr >> 16), (uint8_t)(addr >> 8), (uint8_t)addr, 255, 255, 255, 255,
        (uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v};
    return lr_pram_put(0x0105, a, sizeof a);
}

int lr_pram_call(uint8_t entry, const uint8_t *params, size_t n, uint8_t *out, size_t m)
{
    uint8_t a[30];
    if (n + 1 > sizeof a) {
        return LR2021_IQ_ARGUMENT;
    }
    a[0] = entry;
    if (n) {
        memcpy(a + 1, params, n);
    }
    return lr_pram_get(0x012D, a, n + 1, out, m);
}

bool lr_pram_hello(const char *magic)
{
    const uint8_t p[1] = {0xAB};
    uint8_t r[6] = {0};
    return !lr_pram_call(2, p, sizeof p, r, sizeof r) && !memcmp(r, magic, 4);
}

static uint32_t word_at(const uint8_t *blob, size_t len, unsigned i)
{
    uint32_t w = 0;
    for (unsigned b = 0; b < 4 && 4 * i + b < len; b++) {
        w |= (uint32_t)blob[4 * i + b] << (8 * b);
    }
    return w;
}

/* In standby: write it, activate it, and read it back through the CPU's view
 * (activation switches the bank mapping first), as lr2021-sdr does. */
int lr_pram_load(const uint8_t *blob, size_t len, const char *magic)
{
    const unsigned words = (unsigned)((len + 3) / 4);
    const uint8_t stby = 0;
    const uint8_t activate = 0;
    int e = lr_pram_put(0x0128, &stby, 1);
    for (unsigned i = 0; !e && i < words; i++) {
        e = lr_pram_write1(kPramHost + 4 * i, word_at(blob, len, i));
    }
    if (!e) {
        e = lr_pram_put(0x012D, &activate, 1);
    }
    unsigned bad = 0;
    for (unsigned i = 0; !e && i < words; i += 32) {
        uint32_t w[32];
        const unsigned n = words - i > 32 ? 32 : words - i;
        e = lr_pram_read(kPramCpu + 4 * i, w, n);
        for (unsigned j = 0; !e && j < n; j++) {
            bad += w[j] != word_at(blob, len, i + j);
        }
    }
    if (!e && (bad || !lr_pram_hello(magic))) {
        e = LR2021_IQ_DATA;
    }
    if (e) {
        ESP_LOGW(TAG, "Patch RAM program %.4s did not load (%d, %u words differ)", magic, e, bad);
    }
    return e;
}

int lr_pram_ring16_read(uint32_t base, unsigned size, uint32_t tail, uint32_t head, uint16_t *out)
{
    uint32_t i = tail;
    unsigned k = 0;
    while (i != head) {
        const uint32_t idx = i & (size - 1);
        uint32_t m = head - i;
        if (m > size - idx) {
            m = size - idx;
        }
        if (m > 64 - (idx & 1)) {
            m = 64 - (idx & 1);
        }
        const uint32_t w0 = idx >> 1;
        const uint32_t nw = ((idx + m - 1) >> 1) - w0 + 1;
        uint32_t w[32];
        const int e = lr_pram_read(base + 4 * w0, w, nw);
        if (e) {
            return e;
        }
        for (uint32_t j = 0; j < m; j++) {
            const uint32_t x = idx + j;
            out[k++] = (uint16_t)(w[(x >> 1) - w0] >> (16 * (x & 1)));
        }
        i += m;
    }
    return 0;
}

/* --- our program -------------------------------------------------------------- */

extern const uint8_t radio_bin_start[] asm("_binary_radio_bin_start");
extern const uint8_t radio_bin_end[] asm("_binary_radio_bin_end");
static constexpr const char *kRadioMagic = "AER1";

int lr_radio_clear(void)
{
    return lr_pram_hello(kRadioMagic) || lr_pram_hello("LRC1") ? board_lora_iq_reset_locked() : 0;
}

int lr_radio_load(void)
{
    return lr_pram_load(radio_bin_start, (size_t)(radio_bin_end - radio_bin_start), kRadioMagic);
}

bool lr_radio_active(void)
{
    return lr_pram_hello(kRadioMagic);
}

int lr_radio_rx_setup(uint32_t hz)
{
    int e = lr_radio_clear();
    if (!e) {
        e = board_lora_iq_configure_locked(hz, 31250, LR20XX_RADIO_COMMON_GAIN_STEP_G10);
    }
    if (!e) {
        e = lr_radio_load();
    }
    const uint8_t stby = 0;
    const uint8_t clear[2] = {0x3F, 0x3F};
    const uint8_t rx[3] = {255, 255, 255};
    /* 0x0290: source 2 at its own rate into the FIFO (lr2021_iq.c's routing). */
    const uint8_t route[11] = {0xFF, 0, 0, 0, 0, 0x0A, 0, 0, 0, 0, 1};
    if (!e) {
        e = lr_pram_put(0x0128, &stby, 1);
    }
    if (!e) {
        e = lr_pram_put(0x0290, route, sizeof route);
    }
    if (!e) {
        e = lr_pram_put(0x0114, clear, sizeof clear);
    }
    if (!e) {
        e = lr_pram_put(0x020C, rx, sizeof rx);
    }
    return e;
}
