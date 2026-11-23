/* RMT timing engine for the sub-GHz port: edge capture on GDO0 and pulse-train
 * playback back out of it. Private to the component. See flipper_subghz_rmt.c. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "driver/rmt_types.h"
#include "esp_heap_caps.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Start/stop free-running capture on `gpio` (the CC1101's GDO0). */
bool flipper_subghz_rmt_rx_start(int gpio);
void flipper_subghz_rmt_rx_stop(void);

/* Drain captured symbols. A symbol with duration0 == 0 is the synthesised
 * end-of-transmission silence -- expand it to flipper_subghz_rmt_gap_us(). */
size_t flipper_subghz_rmt_rx_read(rmt_symbol_word_t *out, size_t max, uint32_t timeout_ms);
uint32_t flipper_subghz_rmt_gap_us(void);

/* Symbols lost because the worker did not drain in time. Zero is the only
 * healthy value; it is reported so a silent overflow cannot masquerade as a
 * quiet band. */
uint32_t flipper_subghz_rmt_rx_dropped(void);

/* Play a signed-microsecond pulse list out of `gpio` (positive = high level),
 * blocking until the last edge has left. */
bool flipper_subghz_rmt_tx(int gpio, const int32_t *pulses, size_t count);

#ifdef __cplusplus
}
#endif
