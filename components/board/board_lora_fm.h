/*
 * The LR2021's own CPU as the walkie talkie's FM receiver -- private to the
 * board component. Entry 5 of the Patch RAM program (components/board/pram/
 * radio.c, fm_rx.h) filters the channel, demodulates it and halves the rate on
 * the chip, so the P4 reads 15.625 kS/s of int16 audio (31 KB/s) instead of
 * streaming 125 kS/s of I/Q (500 KB/s) with a core spinning on the bus.
 *
 * `sink` gets the discriminator's samples (65536 per turn per 31.25 kS/s
 * sample, so 2.5 kHz of deviation reads 5243) and the in-channel power over
 * them: a sum of |z|^2 in int16 units and how many samples it covers. On this
 * file's task, about 160 samples every 10 ms; it must be short and not touch the
 * radio.
 *
 * It borrows Meshtastic's radio (board_lora_lend.h) and resets the chip when it
 * gives it back, which clears the program. docs/apps/WALKIE.md has the
 * measurements.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

typedef void (*board_lora_fm_sink)(const int16_t *audio, size_t n, uint64_t power_sum,
                                   uint32_t power_n, void *ctx);
/* Called once, from this file's task after it gave the radio back, when the
 * program failed to set up three times in a row: the caller's other way in. */
typedef void (*board_lora_fm_fallback)(uint32_t frequency_hz);

bool     board_lora_fm_rx_start(uint32_t frequency_hz, board_lora_fm_sink sink, void *ctx,
                                board_lora_fm_fallback fallback);
/* Waits for the task, a fallback it starts included. */
void     board_lora_fm_rx_stop(void);
bool     board_lora_fm_rx_running(void);
/* The chip's instantaneous RSSI, read every 50 ms. dBm; -127 when stopped. */
float    board_lora_fm_rx_rssi(void);
/* Sessions that failed and were set up again, plus sessions whose ring or FIFO
 * lost samples: each is a gap. 0 is the only healthy value. */
uint32_t board_lora_fm_rx_restarts(void);
