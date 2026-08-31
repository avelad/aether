/* The sniffer. See scan.c for what it forwards and what it filters.
 *
 * NOT scan_start(). That name belongs to libnet80211 -- the Wi-Fi driver's own
 * scan -- and the collision is a link error the moment esp_wifi is pulled in,
 * which is exactly when this file grows a second radio. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

/* Starts the BLE stack and the observer. True means the stack was asked to
 * start; sniff_running() answers whether the radio actually came up, which
 * cannot be known until the controller synchronises. */
bool sniff_start(void);
void sniff_stop(void);
bool sniff_running(void);

/* Forwarded, and refused by the dedupe and the link's backpressure. Both since
 * the scan started. */
void sniff_counters(uint32_t *heard, uint32_t *dropped);
