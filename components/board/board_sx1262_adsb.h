/*
 * ADS-B on V1's SX1262 -- private to the board component.
 *
 * board_lora_adsb_*() (board.h) hand over to these where the LoRa radio is
 * an SX1262; board_sx1262_adsb.cpp says how the receiver works. Only V1 can
 * carry one, so only V1's build compiles the receiver or calls these.
 */
#pragma once

#include <stdint.h>

#include "board.h"

bool sx1262_adsb_start(board_adsb_sink sink, void *ctx);
void sx1262_adsb_stop(void);
bool sx1262_adsb_running(void);
bool sx1262_adsb_listening(void);
uint32_t sx1262_adsb_detections(void);
