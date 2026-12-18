/*
 * The simulator's stand-in for board_radio.cpp: the radios the simulated board
 * has (its LoRa chip, which AETHER_SIM_LORA picks, and the CC1101 while the
 * keyboard is attached), each with its real caps (board_radio_calc.c), and a
 * synthetic air.
 *
 * FRAME wM-Bus hears one made-up water meter every two seconds: Kamstrup's
 * manufacturer code, id 12345678, a volume register that counts up, and every
 * fifth frame with a bad CRC in its second block, so an app's filter has
 * something to throw away. PACKET hears `length` pseudo-random bytes every
 * three seconds (AETHER_SIM_RF_MS sets another period) -- what a short sync
 * word catches out of noise, which the boards do too (docs/RADIO.md). Nothing
 * here is a real meter's data.
 */
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include "board.h"
#include "board_radio.h"
#include "board_radio_calc.h"
#include "esp_timer.h"

static board_radio_chip_t s_chip;
static board_radio_rx_cfg_t s_cfg;
static int64_t s_next_us;
static uint32_t s_seq;
static uint8_t s_buf[512];

size_t board_radio_list(board_radio_chip_t *out, size_t max)
{
    size_t n = 0;
    const board_radio_chip_t all[] = {BOARD_RADIO_LR2021, BOARD_RADIO_SX1262, BOARD_RADIO_CC1101};
    for (size_t i = 0; i < sizeof all / sizeof all[0] && n < max; i++) {
        if (board_radio_present(all[i])) {
            out[n++] = all[i];
        }
    }
    return n;
}

bool board_radio_present(board_radio_chip_t chip)
{
    switch (chip) {
    case BOARD_RADIO_LR2021:
        return board_lora_kind() == BOARD_LORA_LR2021;
    case BOARD_RADIO_SX1262:
        return board_lora_kind() == BOARD_LORA_SX1262;
    case BOARD_RADIO_CC1101:
        return board_keyboard_present();
    default:
        return false;
    }
}

bool board_radio_caps(board_radio_chip_t chip, board_radio_caps_t *out)
{
    return board_radio_caps_of(chip, out);
}

board_radio_err_t board_radio_rx_start(board_radio_chip_t chip, const board_radio_rx_cfg_t *cfg,
    volatile bool *cancel)
{
    (void)cancel;
    if (s_chip != BOARD_RADIO_NONE) {
        return BOARD_RADIO_E_BUSY;
    }
    if (!board_radio_present(chip)) {
        return BOARD_RADIO_E_GONE;
    }
    s_chip = chip;
    s_cfg = *cfg;
    s_next_us = esp_timer_get_time() + 500000;
    return BOARD_RADIO_OK;
}

/* The frame from its C field, as the LR2021's modem hands it over. */
static uint16_t wmbus_frame(uint8_t *f)
{
    const uint32_t litres = 123456u + s_seq * 7u;
    const uint8_t v[] = {
        0x44,                   /* C: SND_NR */
        0x2D, 0x2C,             /* M: KAM */
        0x78, 0x56, 0x34, 0x12, /* A: id 12345678 */
        0x1B, 0x16,             /* version, cold water */
        0x78,                   /* CI: no header */
        0x04, 0x13,             /* 32-bit integer, volume in litres */
        (uint8_t)litres, (uint8_t)(litres >> 8), (uint8_t)(litres >> 16), (uint8_t)(litres >> 24),
    };
    memcpy(f, v, sizeof v);
    return (uint16_t)sizeof v;
}

board_radio_err_t board_radio_rx_poll(board_radio_chip_t chip, board_radio_sink sink, void *ctx)
{
    if (chip != s_chip) {
        return BOARD_RADIO_E_GONE;
    }
    if (chip == BOARD_RADIO_CC1101 && !board_keyboard_present()) {
        return BOARD_RADIO_E_GONE;
    }
    const int64_t now = esp_timer_get_time();
    if (now < s_next_us) {
        return BOARD_RADIO_OK;
    }
    board_radio_packet_t p = {0};
    p.data = s_buf;
    p.t_us = now;
    if (s_cfg.kind == BOARD_RADIO_RX_WMBUS) {
        p.len = wmbus_frame(s_buf);
        p.rssi_x2 = (int16_t)(-2 * (78 + (int)(s_seq % 9u)));
        p.lqi = (uint8_t)(30u + s_seq % 12u);
        p.crc_bad = s_seq % 5u == 4u ? 0x2u : 0u;
        s_next_us = now + 2000000;
    } else {
        uint32_t x = 0x9E3779B9u * (s_seq + 1u);
        for (uint16_t i = 0; i < s_cfg.length; i++) {
            x ^= x << 13;
            x ^= x >> 17;
            x ^= x << 5;
            s_buf[i] = (uint8_t)x;
        }
        p.len = s_cfg.length;
        p.rssi_x2 = -190;
        p.crc_bad = 0;
        const char *ms = getenv("AETHER_SIM_RF_MS");
        s_next_us = now + (ms ? atoi(ms) : 3000) * 1000LL;
    }
    s_seq++;
    sink(&p, ctx);
    return BOARD_RADIO_OK;
}

void board_radio_rx_stop(board_radio_chip_t chip)
{
    if (chip == s_chip) {
        s_chip = BOARD_RADIO_NONE;
    }
}
