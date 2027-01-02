/*
 * V1's SX1262 as a stream of baseband, 250,000 pairs a second from the signs of
 * its I and Q (sx1262_band.h) -- private to the board component. What
 * board_iq.h is on the LR2021, for the FSK slicer (board_lora_fsk.cpp) and the
 * zoom (board_lora_fft.cpp); one bit is no good for AM, so an app does not get
 * it. Borrows Meshtastic's radio for as long as it runs, and holds the SPI bus:
 * the keyboard's radios get a turn when the pins go back to SPI.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "board_iq.h"

/* The sink is board_iq.h's: blocks of up to BOARD_IQ_BLOCK_MAX bytes, `first`
 * after a gap or a new frequency; it runs on the receiving task, which has
 * 65 ms of photographs in hand. */
bool sx1262_iq_start(uint32_t hz, board_iq_sink sink, void *ctx);
/* Another frequency, within about 30 ms. */
void sx1262_iq_tune(uint32_t hz);
/* Waits for the task to give the radio back. */
void sx1262_iq_stop(void);
board_iq_state_t sx1262_iq_state(void);
/* Nothing is being received: now is the time to read the level, which costs
 * 0.2 ms of signal. It is read four times a second then, and every two seconds
 * whatever this says. */
void sx1262_iq_quiet(bool quiet);
/* dBm in the window: the noise's as the chip reads it, and a signal's from its
 * share of the power, which stops growing 20 dB over the noise. */
float sx1262_iq_rssi(void);
/* Times the ring overran or the chip had to be set up again. */
uint32_t sx1262_iq_restarts(void);
