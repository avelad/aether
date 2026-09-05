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

/* A SIDE CHANNEL FOR "WHERE DID IT GET TO".
 *
 * The co-processor's console is unreachable: its SDIO slave takes GPIO16 and
 * 17, which are UART0's pins, so once the link is up the chip has nowhere to
 * speak. That left the first end-to-end failure -- link up, nothing ever
 * answers -- as something to guess at.
 *
 * These registers are readable by the host over the same bus and do not touch
 * the packet path that is being debugged, which is the whole point: a
 * diagnostic that shares a mechanism with the fault reports the fault.
 *
 * Registers 0-11 are free for this use; 28-31 are the interrupt vector. */
/* Send this chip's ESP_LOG output to the P4 as RID_LINK_MSG_LOG frames. It has
 * no console attached in normal use, so this is the only way it can explain
 * itself -- see the note in link.c. */
void link_log_to_host(bool on);

/* The most recent log line, kept whether or not it could be sent. Copies at
 * most `cap` bytes and returns how many; not NUL-terminated. */
size_t link_log_tail(char *out, size_t cap);

#define LINK_REG_STAGE     0   /* how far app_main got */
#define LINK_REG_RX_COUNT  1   /* packets taken from the bus */
#define LINK_REG_FRAMES    2   /* frames that decoded and passed CRC */
#define LINK_REG_TX_COUNT  3   /* frames handed to the driver */
#define LINK_REG_LOG_IN    4   /* log lines the hook was handed */
#define LINK_REG_LOG_OUT   5   /* log lines that became frames */

typedef enum {
    LINK_STAGE_BOOT      = 1,
    LINK_STAGE_LINK_UP   = 2,
    LINK_STAGE_GREETED   = 3,
    LINK_STAGE_LOOPING   = 4,
    LINK_STAGE_GOT_FRAME = 5,
    LINK_STAGE_REPLIED   = 6,
    /* The radio, which is where the firmware goes blind: NimBLE brings up a
     * controller and its own task, and this chip's console is not attached in
     * normal use. Each of these is one line further into scan_start(). */
    LINK_STAGE_MODE_SET  = 7,
    LINK_STAGE_BLE_PORT  = 8,   /* nimble_port_init() returned OK */
    LINK_STAGE_BLE_TASK  = 9,   /* the host task was created */
    LINK_STAGE_BLE_SYNC  = 10,  /* the controller synchronised */
    LINK_STAGE_BLE_DISC  = 11,  /* discovery accepted */
} link_stage_t;

void link_mark(uint8_t reg, uint8_t value);

bool link_init(void);

/* Blocks until a whole frame arrives or `timeout_ms` passes. Returns the body
 * length and sets `type`, or -1. */
/* WHERE ETHERNET FRAMES GO, and why they do not come out of link_recv().
 *
 * link_recv() returns at most ONE frame per buffer -- it drains the rest so
 * they are not lost with the buffer, but only the last survives the call. That
 * has been true and harmless since the beginning, because every other message
 * on this link arrives one per SDIO packet and is answered before the next.
 *
 * Ethernet is not like that. It is bulk, it is bursty, and a dropped frame is a
 * TCP retransmission somebody watches. So they are handed over from inside the
 * drain loop, every one of them, rather than being returned. */
void link_set_eth_sink(bool (*fn)(const uint8_t *frame, size_t len));

int  link_recv(uint8_t *type, uint8_t *body, size_t cap, uint32_t timeout_ms);

bool link_send(uint8_t type, const void *body, size_t len);

/* Same, but returns as soon as the frame is queued. Use it for anything the
 * host has not asked for: a blocking send of an unsolicited frame stops this
 * chip until somebody happens to read it. */
bool link_send_queued(uint8_t type, const void *body, size_t len);

/* link_send_queued() with patience: when the pool is full, wait up to `wait_ms`
 * ON THE DRIVER for a slot instead of refusing. For senders that would rather
 * be slowed down than drop -- which is every bulk sender, and none of the
 * observation ones. */
bool link_send_waiting(uint8_t type, const void *body, size_t len, uint32_t wait_ms);

/* Send filler as fast as the queue will take it for `ms` milliseconds, and
 * answer how many frames got out. Nothing else this chip has to say gets out
 * meanwhile -- see RID_LINK_REQ_LINK_TEST for why that is deliberate. */
uint32_t link_flood(uint32_t ms);
