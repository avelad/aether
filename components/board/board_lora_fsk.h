/*
 * FSK level runs from the LoRa radio, LR2021 or V1's SX1262 -- private to the board component: what the
 * FM presets of the Sub-GHz app and os_rf.h's FSK PULSES hear without the
 * keyboard's CC1101.
 *
 * Neither chip has a pin with the bit on it, so the runs are made on the P4
 * (fsk_slicer.h) from 250 kS/s of baseband, the LR2021's own (board_iq.h) or
 * the signs of the SX1262's (board_sx1262_iq.h), which reaches about
 * 100 kHz either side: FM476 and a tyre sensor's 40 kHz fit, off frequency
 * too. The LR2021's stream takes about 55 % of core 1 and the slicer 16 % of core 0, 6 %
 * for a narrow deviation. Borrows Meshtastic's radio for as long as it runs.
 * docs/apps/SUBGHZ.md §8.6 has the measurements.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "board_iq.h"
#include "board_lora_subghz.h"

/* `sink` gets signed microseconds, positive = the upper tone, on this
 * receiver's own task: never the radio. Without a carrier there is only quiet: low
 * runs of 20 ms. False when the stream or the radio is somebody else's. */
bool board_lora_fsk_rx_start(uint32_t frequency_hz, uint32_t deviation_hz, board_lora_run_sink sink, void *ctx);
void board_lora_fsk_rx_stop(void);
/* False too once the stream gave up; stop() is still owed. */
bool board_lora_fsk_rx_running(void);
/* dBm in 250 kHz, read every 2 ms on the LR2021 and worked out on the SX1262
 * (sx1262_iq_rssi()); -127 when stopped. */
float board_lora_fsk_rx_rssi(void);
/* board_iq.h's one stream is this receiver's, and `sink` is not its own. */
bool board_lora_fsk_rx_holds(board_iq_sink sink);
