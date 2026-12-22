/*
 * The LR2021's own CPU working for the Sub-GHz app -- private to the board
 * component. A Patch RAM program (components/board/pram/radio.c) that
 *
 * - SLICES OOK ON THE CHIP: the radio's raw baseband stays inside it, and the
 *   P4 reads only the (level, length) runs, the ones board_subghz.cpp's slicer
 *   makes from board_lora_iq's stream: same filter, floor, thresholds and 8 us
 *   sample. `sink` gets signed microseconds (positive = carrier on), on this
 *   file's task, a few hundred at a time every 10 ms; it must be short and not
 *   touch the radio.
 * - TRANSMITS FSK FROM THE SYNTHESIZER: the carrier of SetTxTestMode, moved by
 *   +-dev per run of the pulse list by the chip's CPU, so nothing is streamed
 *   while it plays and the PA runs at the caller's power.
 *
 * Both borrow Meshtastic's radio (board_lora_lend.h) and reset the chip when
 * they give it back, which clears the program. docs/apps/SUBGHZ.md §8 has the
 * measurements.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

typedef void (*board_lora_run_sink)(int32_t run_us, void *ctx);
/* Called once, from this file's task after it gave the radio back, when the
 * program failed to set up three times in a row: the caller's other way in. */
typedef void (*board_lora_rx_fallback)(uint32_t frequency_hz);

/* False while it is already receiving: stop that one first. The radio is
 * borrowed on this file's task; when it cannot be, running() turns false. */
bool board_lora_ook_rx_start(
    uint32_t frequency_hz, board_lora_run_sink sink, void *ctx, board_lora_rx_fallback fallback);
void board_lora_ook_rx_stop(void);
bool board_lora_ook_rx_running(void);
/* The chip's instantaneous RSSI, read every 50 ms. dBm; -127 when stopped. */
float board_lora_ook_rx_rssi(void);
/* Sessions that failed (a command refused, the program gone) and were set up
 * again, plus runs the ring dropped: each is a gap. 0 is the only healthy value. */
uint32_t board_lora_ook_rx_restarts(void);

/* What board_lora_pll_fsk_tx did: SENT, FAILED after the carrier came up, or
 * UNTRIED (the list does not fit the chip's table, or the setup failed before
 * anything was transmitted) -- the caller may then send it another way. */
typedef enum {
    BOARD_LORA_PLL_SENT,
    BOARD_LORA_PLL_FAILED,
    BOARD_LORA_PLL_UNTRIED
} board_lora_pll_result;

/* An FSK preset's pulse list (signed microseconds: positive at carrier + dev,
 * negative at carrier - dev) played by the synthesizer. Blocks the caller,
 * never the LVGL task. The caller owns the band's legality. */
board_lora_pll_result board_lora_pll_fsk_tx(
    uint32_t frequency_hz, int8_t power_dbm, uint32_t dev_hz, const int32_t *pulses, size_t count);
