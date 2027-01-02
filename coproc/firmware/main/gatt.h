/* The one thing this chip does that TRANSMITS.
 *
 * Everything else here is a receiver: the BLE observer never sends a SCAN_REQ,
 * the Wi-Fi capture never associates, and SCANNERS §8.4 made that a
 * property of the build rather than a promise in a comment -- the central role
 * was switched off in sdkconfig.
 *
 * It is switched on now, for this file and nothing else, because a person
 * asking "what IS that thing?" cannot be answered by listening. A GATT walk
 * connects, reads the Device Information Service, and drops the link.
 *
 * WHAT IT COSTS, so that it is never done casually:
 *   - the sniffer stops. One 2.4 GHz radio, and a connection holds it.
 *     Remote ID hears nothing for the length of the walk.
 *   - the address is transmitted. This device becomes visible to the one it
 *     is asking about, which is the opposite of everything else here.
 *
 * So nothing in this file ever starts on its own, ever sweeps, and is never on
 * a timer. One device, named by the P4, which asked a person first (§11.9).
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

/* Start a walk. `seq` is the P4's request number and every record that comes
 * back carries it -- without that a second walk's answers land in the first
 * walk's device. Replaces any walk in progress: there is one radio. */
bool gatt_connect(uint8_t seq, uint8_t addr_type, const uint8_t addr[6]);

/* Connect again to the device of the last walk and subscribe to one of its
 * characteristics, with the handles the walk read. The link stays up, and the
 * ears down, until gatt_cancel() or until the device leaves. False when no walk
 * has finished or the characteristic sends nothing by itself. */
bool gatt_live(uint8_t seq, const char *uuid);

/* Drop the link and stop. Safe at any point, including when idle. A `seq` of 0
 * means "whatever is running", which is what a P4 that has lost track sends. */
void gatt_cancel(uint8_t seq);

/* True while the radio belongs to a walk. The scheduler in main.c stops
 * handing it between the two ears while this holds. */
bool gatt_busy(void);

/* Timeouts, and nothing else. A device may accept a connection and then answer
 * nothing at all, and a walk with no clock would hold the radio for good. */
void gatt_tick(uint32_t now_ms);
