/* The link to the P4.
 *
 * THE TRANSPORT IS A SEAM ON PURPOSE. Everything above this header speaks
 * frames; what carries them is one file. ARCHITECTURE §8.1 and
 * PHASE5-ANALYSIS §2 chose SDIO, on the reasoning that the link must exist
 * before a mode is negotiated and that esp-hosted needs SDIO for Wi-Fi. The
 * first of those still holds; the second no longer applies, since the
 * esp-hosted route was abandoned once it turned out no shipped board runs it.
 *
 * So this starts on UART, which is the transport already proven between these
 * two chips, and the seam is here for the day SDIO earns its way back in.
 *
 * The framing is rid_link's -- COBS with a CRC16 -- because it is written and
 * host-tested (components/rid_link) and a byte stream needs exactly that. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Message classes. Values are protocol; do not renumber. */
typedef enum {
    LINK_MSG_HELLO      = 0x01,  /* co-processor -> P4, on boot */
    LINK_MSG_PING       = 0x02,
    LINK_MSG_PONG       = 0x03,
    LINK_MSG_OTA_BEGIN  = 0x10,  /* P4 -> co-processor */
    LINK_MSG_OTA_DATA   = 0x11,
    LINK_MSG_OTA_END    = 0x12,
    LINK_MSG_OTA_STATUS = 0x13,  /* co-processor -> P4 */
} link_msg_t;

bool link_init(void);

/* Blocks until a whole frame arrives or `timeout_ms` passes. Returns the body
 * length, or -1. `type` is set on success. */
int  link_recv(link_msg_t *type, uint8_t *body, size_t cap, uint32_t timeout_ms);

bool link_send(link_msg_t type, const void *body, size_t len);
