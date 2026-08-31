/* Wi-Fi capture: the survey's networks and Remote ID's beacons.
 *
 * See wifi.c for what it parses and what it filters. Promiscuous only -- this
 * never associates, never probes and never transmits. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

bool wifi_sniff_start(void);
void wifi_sniff_stop(void);
bool wifi_sniff_running(void);

/* Forwarded, and refused by the dedupe or the link's backpressure. */
void wifi_sniff_counters(uint32_t *heard, uint32_t *dropped);
