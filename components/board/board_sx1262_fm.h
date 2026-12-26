/*
 * V1's SX1262 as the walkie's FM radio -- private to the board component.
 *
 * The chip has neither an FM demodulator nor I/Q, so the P4 receives on the
 * slope of its channel filter and transmits by moving its carrier
 * (sx1262_fm_dsp.h has the method, board_sx1262_fm.cpp the measurements).
 * It borrows Meshtastic's radio (board_lora_lend.h). Only V1 can carry an
 * SX1262, so only V1's build compiles it.
 */
#pragma once

#include <stdint.h>

#include "board_lora_fm.h"
#include "board_walkie.h"

/* The sink gets the LR2021 receiver's units, on this file's task: samples at
 * 15,625 a second without a break -- silence between transmissions -- and the
 * power with each block. */
bool board_sx1262_fm_rx_start(uint32_t frequency_hz, board_lora_fm_sink sink, void *ctx);
void board_sx1262_fm_rx_stop(void);
bool board_sx1262_fm_rx_running(void);
/* The level on the channel, dBm; -127 when stopped. */
float board_sx1262_fm_rx_rssi(void);
uint32_t board_sx1262_fm_rx_restarts(void);

/* board_walkie_transmit() on this chip; the receiver must be stopped. */
bool board_sx1262_fm_tx(uint32_t frequency_hz, int dbm, board_walkie_tx_source src, void *ctx, volatile bool *keep,
    board_walkie_tx_stats_t *stats);
