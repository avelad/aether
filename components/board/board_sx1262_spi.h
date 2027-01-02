/*
 * The two SX1262 commands sent thousands of times a second, straight to the
 * bus -- private to the board component, for V1's borrowers that work the chip
 * sample by sample (board_sx1262_ook.cpp, board_sx1262_fm.cpp,
 * board_sx1262_iq.cpp), and the register that turns its pins into an I/Q output.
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

/* ---- a carrier changed while it is on the air (jeffersonpimenta/sx1262-re) ----
 * Registers, not commands: they act in microseconds and keep no BUSY. */
/* The output power, -9 to +22 dBm with the PA set for +22 (register 0x0883,
 * which holds dB over -9). */
bool sx1262_tx_power_locked(usp_cpp_bus_driver::Sx126xContext *c, int8_t dbm);
/* The carrier moved within the band it was tuned in, for FSK. */
bool sx1262_tx_shift_locked(usp_cpp_bus_driver::Sx126xContext *c, uint32_t word);

/* ---- the signs of I and Q (sx1262_sign.h) ----
 * Register 0x0587 says what the chip puts on BUSY and MISO. With the signs there
 * SPI can write and not read, so whoever holds them holds the bus too. */
#define SX1262_PINS_SIGNS 0xE4
#define SX1262_MISO_PIN   4 /* V1's SPI2, the only board with this chip */
/* The signs on the pins; *was is what to put back. */
bool sx1262_pins_signs(usp_cpp_bus_driver::Sx126xContext *c, uint8_t *was);
/* Writes the register, without waiting for a BUSY that may be the clock. */
bool sx1262_pins_put(usp_cpp_bus_driver::Sx126xContext *c, uint8_t value);
/* The pins back to SPI, proved by reading the register. A chip left without its
 * BUSY would answer nobody, Meshtastic included, so the last resort is to reset
 * it and set it up as at boot; false then, and the receiver is gone. */
bool sx1262_pins_back(usp_cpp_bus_driver::Sx126xContext *c, uint8_t was);
