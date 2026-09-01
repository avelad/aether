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

/* IN SERVICE, as opposed to holding the radio right now.
 *
 * There is one 2.4 GHz radio and two ears, and they cannot both hear: a BLE
 * scan takes the whole of it and the coexistence arbiter gives a promiscuous
 * Wi-Fi receiver nothing at all -- measured, 0 frames in 25 s, and 20 frames a
 * second the instant this scan stopped. So the scheduler in main.c hands the
 * radio back and forth, and this is the half of that handover. */
void sniff_listen(bool on);
bool sniff_listening(void);

/* True while this ear is in service. Deliberately NOT "is it listening this
 * instant": a bit that flapped twice every ten seconds would tell nobody
 * whether Bluetooth is working. */
bool sniff_running(void);

/* Forwarded, and refused by the dedupe and the link's backpressure. Both since
 * the scan started. */
void sniff_counters(uint32_t *heard, uint32_t *dropped);
