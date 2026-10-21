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
 * Built only where an LR2021 can be fitted (V1's TFT SKU, V2): callers guard on
 * CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4, as board.cpp's BOARD_HAS_LR2021
 * is file-local.
 */
#pragma once

#include <stdint.h>

namespace usp_cpp_bus_driver {
class Lr20xx;
}

/* Waits for a transmit in flight to finish, then takes the radio and wakes it.
 * False when there is no LR2021, somebody else holds it, or *cancel turned
 * true while waiting. Never from the LVGL task: it can wait a frame's airtime. */
bool board_lora_lend_take(volatile bool *cancel);
/* Back to Meshtastic, or to sleep if Meshtastic had not configured it. */
void board_lora_lend_give(void);

/* The radio's lock (its mutex and the SPI bus), for a borrower's commands. */
void board_lora_lend_lock(void);
void board_lora_lend_unlock(void);
usp_cpp_bus_driver::Lr20xx *board_lora_lend_chip(void);

/* RSSI per frequency, as Espectro's sweep reads it: FSK receive with filter
 * `rbw_hz`, one front-end calibration at `first_hz`, then a tune and a read
 * that waits out the filter. dBm, or -128 for no reading. Lock held. */
bool  board_lora_lend_fsk_locked(uint32_t first_hz, uint32_t rbw_hz);
float board_lora_lend_rssi_locked(uint32_t hz, uint16_t dwell_us);
