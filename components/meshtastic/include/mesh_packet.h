/*
 * Meshtastic's over-the-air packet header.
 *
 * Sixteen bytes in front of every LoRa frame, then the (usually encrypted)
 * payload. Transcribed from the firmware rather than from documentation:
 * src/mesh/RadioInterface.h at tag v2.7.26.54e0d8d, where the struct carries
 * the comment "This structure has to exactly match the wire layout".
 *
 *   offset 0   to          uint32  little endian
 *   offset 4   from        uint32  little endian
 *   offset 8   id          uint32  little endian
 *   offset 12  flags       uint8   hop_limit:3 | want_ack | via_mqtt | hop_start:3
 *   offset 13  channel     uint8   the channel hash, a decode hint
 *   offset 14  next_hop    uint8   last byte of the next hop's node number
 *   offset 15  relay_node  uint8   last byte of the relaying node's number
 *
 * The struct is NOT memcpy'd on or off the wire. The firmware can get away with
 * that because its targets are little-endian and it packs the struct; we go
 * through explicit byte reads so the format is stated once, in code, and cannot
 * drift with a compiler flag.
 *
 * `next_hop` and `relay_node` hold only the LOW byte of a node number, which is
 * a hint and not an identity: two nodes ending in the same byte are
 * indistinguishable here. Anything that needs to know who really relayed a
 * packet has to match that byte against the node database and accept ambiguity.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MESH_HEADER_LEN      16
#define MESH_MAX_LORA_LEN    255                 /* Semtech SX12xx limit */
#define MESH_MAX_PAYLOAD_LEN (MESH_MAX_LORA_LEN - MESH_HEADER_LEN)

/* Reserved node numbers. Broadcast is what a channel message is addressed to. */
#define MESH_NODE_BROADCAST  0xFFFFFFFFu

/* Hop limit is three bits, so this is not a policy choice — it is the field. */
#define MESH_HOP_MAX         7

typedef struct {
    uint32_t to;
    uint32_t from;
    uint32_t id;
    uint8_t  hop_limit;   /* 0-7; hops still allowed */
    bool     want_ack;
    bool     via_mqtt;
    uint8_t  hop_start;   /* 0-7; hop_limit at the moment of transmission */
    uint8_t  channel;     /* channel hash — see mesh_channel_hash() */
    uint8_t  next_hop;    /* low byte of a node number, or 0 for "anyone" */
    uint8_t  relay_node;  /* low byte of a node number, or 0 for "unset" */
} mesh_header_t;

/* Writes MESH_HEADER_LEN bytes. Values wider than their field are masked, not
 * rejected: the wire format has no way to express a hop limit of 9. */
void mesh_header_pack(const mesh_header_t *h, uint8_t out[MESH_HEADER_LEN]);

/* False if `len` is short of a header. A frame with a header and no payload is
 * legal here — it is the router's business whether it means anything. */
bool mesh_header_unpack(const uint8_t *buf, size_t len, mesh_header_t *out);

/* How many hops a packet has already made: hop_start - hop_limit.
 *
 * Zero when hop_start is 0, which is what old firmware sends — it did not have
 * the field. That reads as "direct", and a direct packet is exactly what it
 * looks like, so the ambiguity is benign in one direction only: a packet that
 * really did travel will also claim 0. Callers that show this to a person
 * should distinguish "0 hops" from "not known", which is why this returns -1
 * for the unset case rather than folding it into 0. */
int mesh_header_hops_away(const mesh_header_t *h);

#ifdef __cplusplus
}
#endif
