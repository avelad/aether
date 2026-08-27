/* The wire to the P4.
 *
 * ONLY THE TRANSPORT LIVES HERE. Framing, message types, sequence numbers and
 * the CRC are `rid_link`, shared with the P4 and host-tested; this file moves
 * packets and nothing else. An earlier version carried its own COBS and CRC16,
 * which is how two ends of one protocol quietly stop agreeing.
 *
 * SDIO, as ARCHITECTURE §8.1 and PHASE5-ANALYSIS §2 decided. The reasoning
 * held up: the link has to exist before a mode is negotiated, so a transport
 * that only appears after the choice cannot carry the choice. What settled it
 * in practice is that the pins are known and proven rather than guessed --
 * LILYGO's driver routes the co-processor on SDIO2 and esp-hosted was seen
 * enumerating over them on this very board. The UART alternative would have
 * meant re-muxing two of those same lines and verifying the result with a
 * scope, which is ARCHITECTURE §13's first open question.
 *
 * COBS framing over a packet channel is redundant, and rid_link keeps it
 * anyway -- its own header explains why. A few bytes a frame is the whole cost
 * of both ends staying identical.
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

/* Same, but returns as soon as the frame is queued. Use it for anything the
 * host has not asked for: a blocking send of an unsolicited frame stops this
 * chip until somebody happens to read it. */
bool link_send_queued(uint8_t type, const void *body, size_t len);
