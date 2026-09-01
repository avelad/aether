/* Wi-Fi capture: the survey's networks and Remote ID's beacons.
 *
 * See wifi.c for what it parses and what it filters. Promiscuous only -- this
 * never associates, never probes and never transmits. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

bool wifi_sniff_start(void);
void wifi_sniff_stop(void);

/* The other half of the handover in scan.h: one radio, two ears, taking turns
 * because they cannot both hear. */
void wifi_sniff_listen(bool on);
bool wifi_sniff_listening(void);

/* In service, not holding the radio this instant. */
bool wifi_sniff_running(void);

/* Forwarded; refused by the dedupe or the link's backpressure; and handed over
 * by the driver in the first place. The third is not decoration: without it a
 * radio hearing nothing and a parser keeping nothing are the same two zeroes. */
void wifi_sniff_counters(uint32_t *heard, uint32_t *dropped, uint32_t *frames);
