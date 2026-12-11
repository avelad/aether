/*
 * The management peripheral: the one time this chip advertises.
 *
 * A person opens "Connect over Bluetooth" on the P4, which asks for it
 * (RID_LINK_REQ_PERIPH_START); a phone or computer connects, pairs with the
 * passkey the P4 shows, and from then on its writes reach the P4's file
 * service and the file service's answers come back as notifications. The P4
 * leaving that screen stops it (PERIPH_STOP).
 *
 * The GATT service is registered with the stack whenever the stack is up,
 * because NimBLE only takes services before it starts; it is unreachable
 * until advertising begins, and it moves no byte until the link is encrypted.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Before the host task starts (scan.c's sniff_start), once. */
void periph_register(void);

/* Advertise as `name` for at most `timeout_s`. False when the stack is not up
 * or a GATT walk holds the radio. */
bool periph_start(const char *name, uint16_t timeout_s);
void periph_stop(void);

/* True while advertising or connected: the rotation keeps the radio on BLE. */
bool periph_busy(void);

/* Bytes from the P4 for the peer (RID_LINK_MSG_PERIPH_DATA). */
void periph_tx(const uint8_t *data, size_t len);

/* The remembered peers, encoded as BOND_LIST answers them; and forgetting
 * one (type + address, MSB first) or, with NULL, all of them. */
size_t periph_bonds(uint8_t *out, size_t cap);
bool periph_forget(const uint8_t *type_addr);

/* The main loop's clock: retries notifications the stack had no room for. */
void periph_tick(uint32_t now_ms);
