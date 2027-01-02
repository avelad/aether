/*
 * V1's SX1262 as the Sub-GHz app's OOK receiver, and its transmitter in OOK and
 * FSK -- private to the board component.
 *
 * The SX1262 has no OOK demodulator and no pin with the demodulated bit, so
 * the P4 reads its instantaneous RSSI in a loop and slices the envelope into
 * the (level, length) runs Flipper's decoders take: `sink` gets signed
 * microseconds (positive = carrier on), on this file's task, while it holds
 * the radio; it must be short and not touch the radio. board_sx1262_ook.cpp
 * has the measurements. It borrows Meshtastic's radio (board_lora_lend.h).
 * Only V1 can carry an SX1262, so only V1's build compiles it.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "board_lora_subghz.h"

bool board_sx1262_ook_rx_start(uint32_t frequency_hz, board_lora_run_sink sink, void *ctx);
void board_sx1262_ook_rx_stop(void);
bool board_sx1262_ook_rx_running(void);
/* The latest reading, dBm; -127 when stopped. */
float board_sx1262_ook_rx_rssi(void);

/* Send a pulse list (signed microseconds) once, the carrier worked over SPI at
 * `dbm` or what its band takes. `dev_hz` 0: positive = carrier on. Otherwise FSK:
 * positive at the carrier plus it, negative at the carrier minus it. Blocks
 * until it is sent; the receiver must be stopped. */
bool board_sx1262_pulse_tx(uint32_t frequency_hz, int8_t dbm, uint32_t dev_hz, const int32_t *pulses, size_t count);
