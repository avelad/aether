/*
 * sta — the co-processor as a Wi-Fi station, and nothing above layer 2.
 *
 * THIS CHIP DOES NOT HAVE AN IP ADDRESS AND MUST NOT WANT ONE. It associates
 * with an access point and moves 802.3 frames across the link; DHCP, DNS, TCP
 * and every socket in the OS live on the P4. That is esp-hosted's split and it
 * is the only one that works here: an IP stack on this side would mean every
 * app that wants a socket asking another chip for one over a request/response
 * link, which is a second and worse socket API.
 *
 * IT IS EXCLUSIVE WITH THE WI-FI SNIFFER, and only with that one: a station
 * holds a channel and the survey hops, so one MAC cannot do both. The BLE
 * observer is a separate stack and runs alongside, arbitrated by the
 * controller's coexistence scheduler.
 *
 * The exclusion is not enforced here. The P4 owns the mode
 * (RID_LINK_MODE_WIFI_STA) because it is the side that knows a person asked
 * for it -- see set_mode() in main.c.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Bring the station up, or take it down. Idempotent both ways. Starting does
 * NOT associate: it prepares the radio and waits to be told a network. */
bool sta_start(void);
void sta_stop(void);
bool sta_running(void);

/* Begin associating. Returns false only if the attempt could not be started;
 * everything after that is reported as RID_LINK_MSG_STA. The SSID is 32 octets
 * and not a string, so it comes with a length.
 *
 * A non-empty `user` makes it an Enterprise join (PEAP/TTLS): `pass` is then
 * the EAP password and `ident` the outer identity, the username when empty. */
bool sta_connect(const uint8_t *ssid, size_t ssid_len,
                 const uint8_t *pass, size_t pass_len,
                 const uint8_t *ident, size_t ident_len,
                 const uint8_t *user, size_t user_len);
void sta_disconnect(void);

/* Survey the air without giving up the association. Returns false if a scan is
 * already running or the station is not up; results arrive asynchronously as
 * RID_LINK_MSG_WIFI_OBS records, exactly as the sniffer's do. */
bool sta_scan(void);

/* Hand one frame from the P4 to the air. Returns false when the radio refused
 * it -- not associated, or its own queue is full. */
bool sta_tx(const uint8_t *frame, size_t len);

/* Re-send the current state to the P4. Used when the link comes back and the
 * other side has no idea what this one is doing. */
void sta_report(void);
