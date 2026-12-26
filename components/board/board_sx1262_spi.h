/*
 * The two SX1262 commands sent thousands of times a second, straight to the
 * bus -- private to the board component, for V1's borrowers that work the chip
 * sample by sample (board_sx1262_ook.cpp, board_sx1262_fm.cpp).
 *
 * The radio must be lent (board_lora_lend.h) and its lock held for the
 * `_locked` ones; one borrower at a time, so they share one pair of buffers.
 */
#pragma once

#include <stdint.h>

namespace usp_cpp_bus_driver
{
struct Sx126xContext;
}

/* The transfer buffers, allocated on the first call; false without memory. */
bool sx1262_spi_ready(void);
/* The lent chip, also the `context` of Semtech's sx126x_*; nullptr when the
 * board's radio is another. */
usp_cpp_bus_driver::Sx126xContext *sx1262_chip(void);
/* GetRssiInst, ~80 us: no wake-up (the chip is in receive) and a bounded wait
 * on BUSY instead of the HAL's. dBm, or NAN on a failed read. */
float sx1262_read_rssi_locked(usp_cpp_bus_driver::Sx126xContext *c);
/* A frequency in steps of 32 MHz / 2^25 = 0.954 Hz. */
uint32_t sx1262_freq_word(uint32_t hz);
/* SetRfFrequency, ~23 us; it takes effect while transmitting too. */
bool sx1262_set_freq_locked(usp_cpp_bus_driver::Sx126xContext *c, uint32_t word);
