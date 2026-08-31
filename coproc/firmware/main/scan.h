/* BLE observation. See scan.c for what it forwards and what it filters. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

/* Starts the BLE stack and the observer. True means the stack was asked to
 * start; scan_running() answers whether the radio actually came up, which
 * cannot be known until the controller synchronises. */
bool scan_start(void);
void scan_stop(void);
bool scan_running(void);

/* Forwarded, and refused by the dedupe and the link's backpressure. Both since
 * the scan started. */
void scan_counters(uint32_t *heard, uint32_t *dropped);
