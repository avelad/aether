/*
 * Lending Meshtastic's LR2021 to another job -- private to the board component.
 *
 * board.cpp owns the LoRa radio's state (its lock, Meshtastic's configuration,
 * whether a transmit is in flight); these are the only ways another file of
 * this component may borrow the chip. While it is lent every board_lora_*
 * entry point Meshtastic uses reports nothing, refuses, or only remembers what
 * it was asked (board.h, "the LoRa radio as a swept receiver"), and giving it
 * back recalibrates at Meshtastic's carrier and applies its configuration.
 *
 * Every board can carry an LR2021 (V1's TFT SKU, V2, AIR); where none came up
 * the take fails -- except the background take, which V1's SX1262 also lends
 * to its one borrower, the ADS-B receiver (board_sx1262_adsb.cpp).
 */
#pragma once

#include <stdint.h>

namespace usp_cpp_bus_driver
{
class Lr20xx;
class Sx126x;
}

/* Waits for a transmit in flight to finish, then takes the radio and wakes it.
 * A background borrower holding it is asked to yield and waited for (up to two
 * seconds). False when there is no LR2021, another foreground job holds it, or
 * *cancel turned true while waiting. Never from the LVGL task: it can wait a
 * frame's airtime. */
bool board_lora_lend_take(volatile bool *cancel);
/* The background borrower's take (ADS-B, on an LR2021 or V1's SX1262): never
 * waits, and refuses while the radio is lent, reserved for the app on screen,
 * wanted by a foreground take, or was given back by a foreground job less than
 * a moment ago. */
bool board_lora_lend_take_background(void);
/* True when a background holder must give the radio back now. */
bool board_lora_lend_yield_wanted(void);
/* Back to Meshtastic, or to sleep if Meshtastic had not configured it. */
void board_lora_lend_give(void);

/* The radio's lock (its mutex and the SPI bus), for a borrower's commands. */
void board_lora_lend_lock(void);
void board_lora_lend_unlock(void);
usp_cpp_bus_driver::Lr20xx *board_lora_lend_chip(void);

/* RSSI per frequency, as Espectro's sweep reads it, on either chip: FSK receive with filter
 * `rbw_hz`, one front-end calibration at `first_hz`, then a tune and a read
 * that waits out the filter. dBm, or -128 for no reading. Lock held. */
bool board_lora_lend_fsk_locked(uint32_t first_hz, uint32_t rbw_hz);
float board_lora_lend_rssi_locked(uint32_t hz, uint16_t dwell_us);

/* V1's SX1262, for its borrower; nullptr where the radio is not one. */
usp_cpp_bus_driver::Sx126x *board_lora_lend_sx1262(void);
