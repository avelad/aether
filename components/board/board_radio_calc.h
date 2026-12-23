/*
 * The arithmetic behind board_radio.h -- private to the board component, and
 * plain C with no ESP-IDF in it, so test/host/test_board_radio_calc.c checks
 * it against register values worked out independently (TI's SmartRF figures
 * for the CC1101, the settings measured on the LR2021 and the SX1262).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "board_radio.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The smallest LR2021 receive filter of at least `hz` (the widest when none is
 * that wide), as the chip's code and its width. */
uint8_t board_radio_lr2021_bw(uint32_t hz, uint32_t *actual_hz);

/* The sync word right-aligned in eight bytes, which is how the LR2021's
 * SetFskSyncword takes it. */
void board_radio_lr2021_sync(const board_radio_rx_cfg_t *cfg, uint8_t out[8]);

/* The CC1101's packet-mode registers for `cfg` (a PACKET cfg its caps accept),
 * as (address, value) pairs in the order they are written after Flipper's FM
 * preset; the frequency is set apart. Returns the pair count. */
#define BOARD_RADIO_CC1101_REGS_MAX 28
size_t board_radio_cc1101_regs(const board_radio_rx_cfg_t *cfg, uint8_t regs[][2], size_t max);

/* The CC1101's three modem settings on their own: the closest data rate, the
 * closest deviation and the narrowest filter at least `bw_hz` wide. */
void board_radio_cc1101_drate(uint32_t bitrate, uint8_t *e, uint8_t *m);
uint8_t board_radio_cc1101_deviatn(uint32_t deviation_hz);
uint8_t board_radio_cc1101_chanbw(uint32_t bw_hz);
/* What those registers come to, in Hz (bits a second for the data rate). */
uint32_t board_radio_cc1101_drate_hz(uint8_t e, uint8_t m);
uint32_t board_radio_cc1101_deviatn_hz(uint8_t deviatn);
uint32_t board_radio_cc1101_chanbw_hz(uint8_t chanbw);

/* LORA. Low data-rate optimisation: on when a symbol lasts longer than 16 ms,
 * which both ends of a link decide alike. */
bool board_radio_lora_ldro(uint8_t sf, uint32_t bw_hz);
/* The spreading factors of a mask, lowest first; returns how many. */
size_t board_radio_lora_sf_list(uint16_t mask, uint8_t out[8]);
/* The LR2021 says which of its detectors took a packet, a bit each, the main
 * one first: the spreading factor that is in `sfs`, or 0 for none. */
uint8_t board_radio_lora_detector_sf(const uint8_t *sfs, size_t count, uint8_t detector);

/* The coding rate of a packet the LR2021 received, 5..8, or 0 when its status
 * does not say. Measured: the status ORs the rate and the CRC-present bit of
 * every packet since the chip was reset (4/5 then 4/6 reads 4/7), and neither
 * clearing the statistics nor setting the packet or modulation parameters
 * again empties it. A single bit can only be the rate itself; a CRC bit of 0
 * is certain, one of 1 is not. */
uint8_t board_radio_lora_lr_cr(uint8_t cr);

/* The caps of each chip, whether or not this board has it. */
bool board_radio_caps_of(board_radio_chip_t chip, board_radio_caps_t *out);

#ifdef __cplusplus
}
#endif
