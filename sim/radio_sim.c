/*
 * The simulator's stand-in for board_radio.cpp: the radios the simulated board
 * has (its LoRa chip, which AETHER_SIM_LORA picks, and the CC1101 while the
 * keyboard is attached), each with its real caps (board_radio_calc.c), and a
 * synthetic air.
 *
 * Each chip receives on its own, so two sessions run at once as on a board.
 *
 * FRAME wM-Bus hears one made-up water meter every two seconds: Kamstrup's
 * manufacturer code, id 12345678, a volume register that counts up, and every
 * fifth frame with a bad CRC in its second block, so an app's filter has
 * something to throw away. A PACKET receiver waiting for 0x543D -- what
 * os_rf sets up for wM-Bus on the SX1262 and the CC1101 -- hears the same
 * meter on the wire, C1 format A and T1 in turn, for os_rf's decoder (255
 * bytes at 100 kbps after 0x543D is taken to be that). Any
 * other PACKET hears `length` pseudo-random bytes every three seconds
 * (AETHER_SIM_RF_MS sets another period) -- what a short sync word catches
 * out of noise, which the boards do too (docs/RADIO.md). Nothing here is a
 * real meter's data.
 */
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include "board.h"
#include "board_radio.h"
#include "board_radio_calc.h"
#include "esp_timer.h"
#include "os_rf_wmbus.h"

typedef struct {
    bool on;
    board_radio_rx_cfg_t cfg;
    int64_t next_us;
    uint32_t seq;
    uint8_t buf[512];
} sim_rx_t;

static sim_rx_t s_rx[4]; /* by board_radio_chip_t */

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
    if ((unsigned)chip >= 4 || !board_radio_present(chip)) {
        return BOARD_RADIO_E_GONE;
    }
    sim_rx_t *r = &s_rx[chip];
    if (r->on) {
        return BOARD_RADIO_E_BUSY;
    }
    r->on = true;
    r->cfg = *cfg;
    r->next_us = esp_timer_get_time() + 500000;
    return BOARD_RADIO_OK;
}

/* The frame from its C field, as the LR2021's modem hands it over. */
static uint16_t wmbus_frame(uint8_t *f, uint32_t seq)
{
    const uint32_t litres = 123456u + seq * 7u;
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

/* The frame on the wire in format A: L, then blocks of 10 and 16 bytes,
 * each with its CRC (EN 13757-4). */
static size_t wmbus_wire(const uint8_t *frame, size_t n, uint8_t *w)
{
    uint8_t all[64];
    all[0] = (uint8_t)n;
    memcpy(all + 1, frame, n);
    size_t at = 0;
    size_t o = 0;
    size_t left = n + 1;
    for (int i = 0; left; i++) {
        const size_t take = i == 0 ? 10 : (left < 16 ? left : 16);
        memcpy(w + o, all + at, take);
        const uint16_t crc = os_rf_wmbus_crc(all + at, take);
        w[o + take] = (uint8_t)(crc >> 8);
        w[o + take + 1] = (uint8_t)crc;
        o += take + 2;
        at += take;
        left -= take;
    }
    return o;
}

/* 3-of-6, high nibble first, as T1 sends it. */
static void three_of_six(const uint8_t *in, size_t n, uint8_t *out)
{
    static const uint8_t code[16] = {
        0x16, 0x0D, 0x0E, 0x0B, 0x1C, 0x19, 0x1A, 0x13, 0x2C, 0x25, 0x26, 0x23, 0x34, 0x31, 0x32, 0x29,
    };
    uint32_t acc = 0;
    int bits = 0;
    size_t o = 0;
    for (size_t i = 0; i < n; i++) {
        acc = (acc << 12) | ((uint32_t)code[in[i] >> 4] << 6) | code[in[i] & 0xFu];
        bits += 12;
        while (bits >= 8) {
            out[o++] = (uint8_t)(acc >> (bits - 8));
            bits -= 8;
        }
    }
    if (bits) {
        out[o] = (uint8_t)(acc << (8 - bits));
    }
}

static bool wmbus_sync(const board_radio_rx_cfg_t *c)
{
    return c->kind == BOARD_RADIO_RX_PACKET && c->sync_bits == 16 && c->sync[0] == 0x54 && c->sync[1] == 0x3D &&
           c->length == 255 && c->bitrate == 100000u;
}

board_radio_err_t board_radio_rx_poll(board_radio_chip_t chip, board_radio_sink sink, void *ctx)
{
    if ((unsigned)chip >= 4 || !s_rx[chip].on) {
        return BOARD_RADIO_E_GONE;
    }
    if (chip == BOARD_RADIO_CC1101 && !board_keyboard_present()) {
        return BOARD_RADIO_E_GONE;
    }
    sim_rx_t *r = &s_rx[chip];
    const int64_t now = esp_timer_get_time();
    if (now < r->next_us) {
        return BOARD_RADIO_OK;
    }
    board_radio_packet_t p = {0};
    p.data = r->buf;
    p.t_us = now;
    p.rssi_x2 = (int16_t)(-2 * (78 + (int)(r->seq % 9u)));
    p.lqi = (uint8_t)(30u + r->seq % 12u);
    if (r->cfg.kind == BOARD_RADIO_RX_WMBUS) {
        p.len = wmbus_frame(r->buf, r->seq);
        p.crc_bad = r->seq % 5u == 4u ? 0x2u : 0u;
        r->next_us = now + 2000000;
    } else if (wmbus_sync(&r->cfg)) {
        uint8_t frame[32];
        uint8_t wire[64];
        const size_t wn = wmbus_wire(frame, wmbus_frame(frame, r->seq), wire);
        if (r->seq % 5u == 4u) {
            wire[14] ^= 0x40; /* the second block's CRC fails */
        }
        memset(r->buf, 0x55, r->cfg.length);
        if (r->seq % 2u == 0) {
            r->buf[0] = 0x54;
            r->buf[1] = 0xCD;
            memcpy(r->buf + 2, wire, wn);
        } else {
            three_of_six(wire, wn, r->buf);
        }
        p.len = r->cfg.length;
        r->next_us = now + 2000000;
    } else {
        uint32_t x = 0x9E3779B9u * (r->seq + 1u);
        for (uint16_t i = 0; i < r->cfg.length; i++) {
            x ^= x << 13;
            x ^= x >> 17;
            x ^= x << 5;
            r->buf[i] = (uint8_t)x;
        }
        p.len = r->cfg.length;
        p.rssi_x2 = -190;
        p.lqi = 0;
        const char *ms = getenv("AETHER_SIM_RF_MS");
        r->next_us = now + (ms ? atoi(ms) : 3000) * 1000LL;
    }
    r->seq++;
    sink(&p, ctx);
    return BOARD_RADIO_OK;
}

void board_radio_rx_stop(board_radio_chip_t chip)
{
    if ((unsigned)chip < 4) {
        s_rx[chip].on = false;
    }
}
