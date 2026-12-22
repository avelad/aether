/*
 * The CC1101's side of board_radio.h -- private to the board component. It
 * lives in board_subghz.cpp, which owns the accessory's RF rail and antenna
 * switch and knows whether the Sub-GHz app holds the chip.
 */
#pragma once

#include "board_radio.h"

#ifdef __cplusplus
extern "C" {
#endif

bool board_radio_cc1101_present(void);
/* `buf` takes cfg->length bytes and stays the caller's until stop. */
board_radio_err_t board_radio_cc1101_start(const board_radio_rx_cfg_t *cfg, uint8_t *buf);
board_radio_err_t board_radio_cc1101_poll(board_radio_sink sink, void *ctx);
/* Also stops PULSES. */
void board_radio_cc1101_stop(void);

/* PULSES: the chip in OOK or FSK, its GDO0 timed and every run to `sink` on
 * the receive task; the RSSI that task reads every 20 ms. */
board_radio_err_t board_radio_cc1101_pulses_start(const board_radio_rx_cfg_t *cfg,
    void (*sink)(int32_t run_us, void *ctx), void *ctx);
float board_radio_cc1101_pulses_rssi(void);

#ifdef __cplusplus
}
#endif
