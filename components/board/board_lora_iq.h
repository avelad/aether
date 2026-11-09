/*
 * The LR2021 as a sampled receiver -- private to the board component.
 *
 * Raw baseband from the chip's RX FIFO (lr2021-sdr's ROM 1.24 path, vendored in
 * libraries/lr2021-iq), 125,000 complex samples a second from 104 MHz to
 * 2.74 GHz (measured on V1), handed to `sink` in blocks as interleaved little-endian int16 I, Q. What the walkie
 * demodulates, and what the Sub-GHz backend slices OOK from when the chip's own
 * slicer (board_lora_subghz.h) does not start. docs/apps/SUBGHZ.md §8 has the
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

/* For the other borrowers of this file's receive setup (board_lora_fft.cpp),
 * with the radio borrowed and its lock held: lr2021-sdr's receive
 * configuration at `bw_hz` (31,250 to 250,000; the routed source runs at four
 * times it) and gain step (0 = the AGC), and the hard reset that clears it and
 * puts back LILYGO's initial setup. 0, or an LR2021_IQ_* error. */
int board_lora_iq_configure_locked(uint32_t hz, uint32_t bw_hz, uint8_t gain_step);
int board_lora_iq_reset_locked(void);

/* Replay an OOK pulse list on the LR2021: the chip's OOK modem keys the carrier
 * from the bits the runs quantise to (board_lora_ook.cpp). `pulses` is signed
 * microseconds, positive = carrier on, the same list the CC1101 transmits, so
 * board_subghz_transmit sends the same bytes whichever radio is fitted. Borrows
 * Meshtastic's radio for the burst and gives it back. Never from the LVGL task.
 * The caller owns the band's legality; the app asks before every shot. */
bool board_lora_ook_tx(uint32_t frequency_hz, int8_t power_dbm,
                       const int32_t *pulses, size_t count);

/* Replay an FSK preset's pulse list on the LR2021: positive runs at the
 * carrier plus `dev_hz`, negative at the carrier minus it. Played by the
 * chip's own CPU on the synthesizer (board_lora_subghz.h) when the list fits
 * its table; otherwise as I/Q through the chip's ROM transmit path
 * (board_lora_iq.cpp: LF PA, 150-960 MHz, power capped at +10 dBm). Borrows
 * Meshtastic's radio for the burst, blocks the caller until it is sent and
 * gives the radio back. The caller owns the band's legality; the app asks
 * before every shot. */
bool board_lora_fsk_tx(uint32_t frequency_hz, int8_t power_dbm, uint32_t dev_hz,
                       const int32_t *pulses, size_t count);
