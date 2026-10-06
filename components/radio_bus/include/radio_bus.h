/*
 * radio_bus -- one lock for the radio SPI bus.
 *
 * ON THIS BOARD FOUR RADIOS SHARE ONE SPI BUS (SPI2): the SX1262 for LoRa, and
 * on the keyboard accessory the CC1101, the nRF24L01 and the ST25R3916. The
 * ESP-IDF driver keeps each TRANSACTION whole, but the CC1101 and the nRF24
 * have no hardware chip select -- the drivers lower it by hand, and the CC1101
 * then waits for CHIP_RDYn on MISO before clocking anything. Between that and
 * the end of its transfer the bus is free as far as ESP-IDF knows, so a LoRa
 * transaction from another task can run with the CC1101 selected, and the
 * CC1101 reads it as commands of its own.
 *
 * MEASURED on V1, 2026-10-06: with the Sub-GHz analyser sweeping and
 * Meshtastic acknowledging a direct message, every channel of the sweep read
 * -12 dBm from then on -- the CC1101's registers rewritten by SX1262 traffic.
 *
 * So: hold this from before a hand-driven CS goes low until after it goes back
 * high, and around every access to the SX1262. Recursive, so a caller that
 * already holds it (a sequence of transfers) can call one that takes it again.
 */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

void radio_bus_lock(void);
void radio_bus_unlock(void);

#ifdef __cplusplus
}
#endif
