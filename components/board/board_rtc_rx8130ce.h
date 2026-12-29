#pragma once

#include "board.h"
#include "chip/i2c/rx8130ce.h"

/* The AIR's clock chip behind board_rtc_read() and board_rtc_write(), apart
 * from board.cpp so the host tests can run it against a register model. The
 * chip holds UTC, as V1's PCF8563 does. */
bool board_rx8130ce_read(cpp_bus_driver::Rx8130ce &rtc, board_rtc_time_t *out);
bool board_rx8130ce_write(cpp_bus_driver::Rx8130ce &rtc, const board_rtc_time_t *t);
