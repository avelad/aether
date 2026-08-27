/* The wire to the P4.
 *
 * ONLY THE TRANSPORT LIVES HERE. Framing, message types, sequence numbers and
 * the CRC are `rid_link`, shared with the P4 and host-tested; this file moves
 * bytes and nothing else. An earlier version of it carried its own COBS and
 * CRC16, which is how two ends of one protocol quietly stop agreeing.
 *
 * UART for now. ARCHITECTURE §8.1 and PHASE5-ANALYSIS §2 chose SDIO, because
 * the link must exist before a mode is negotiated and because esp-hosted needs
 * SDIO for Wi-Fi. The first reason still holds and the second no longer
 * applies -- no shipped board runs esp-hosted -- so this starts on the
 * transport already proven between these two chips, behind a seam.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "rid_link.h"

bool link_init(void);

/* Blocks until a whole frame arrives or `timeout_ms` passes. Returns the body
 * length and sets `type`, or -1. */
int  link_recv(uint8_t *type, uint8_t *body, size_t cap, uint32_t timeout_ms);

bool link_send(uint8_t type, const void *body, size_t len);
