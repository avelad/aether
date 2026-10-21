/*
 * The LR2021 as a sampled receiver -- private to the board component.
 *
 * Raw baseband from the chip's RX FIFO (lr2021-sdr's ROM 1.24 path, vendored in
 * libraries/lr2021-iq), 125,000 complex samples a second, handed to `sink` in
 * blocks as interleaved little-endian int16 I, Q. What the Sub-GHz backend
 * slices OOK from when there is no CC1101. docs/apps/SUBGHZ.md §8 has the
 * measurements behind every choice in board_lora_iq.cpp.
 *
 * Borrows Meshtastic's radio for as long as it runs (board_lora_lend.h). The
 * sink runs on the streaming task, on core 1, between FIFO reads: it must be
 * short and must not block or touch the radio.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

typedef void (*board_lora_iq_sink)(const uint8_t *iq16le, size_t bytes, void *ctx);

bool     board_lora_iq_start(uint32_t frequency_hz, board_lora_iq_sink sink, void *ctx);
void     board_lora_iq_stop(void);
bool     board_lora_iq_running(void);
/* The chip's instantaneous RSSI, read between FIFO reads about every 10 ms.
 * dBm; -127 when not streaming. */
float    board_lora_iq_rssi(void);
/* Streams that ended early (FIFO overflow or a radio error) and were restarted:
 * each is a gap in what was heard. 0 is the only healthy value. */
uint32_t board_lora_iq_restarts(void);
