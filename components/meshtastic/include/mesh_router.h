/* Receive deduplication and confirmed next-hop hints for our CLIENT_MUTE traffic. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mesh_packet.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Meshtastic's own duplicate window is 32 packets. Ours is larger because this
 * device may sit on a busy Spanish channel and the cost is 8 bytes an entry:
 * 128 entries is one kilobyte, against retransmitting somebody's message an
 * hour later because we forgot it. */
#define MESH_SEEN_SLOTS 128

/* What the caller should do with the packet it just handed over. */
typedef enum {
    MESH_RX_DUPLICATE,   /* seen before; drop silently, do not show it twice */
    MESH_RX_OURS,        /* our own packet, echoed by a relaying neighbour */
    MESH_RX_ACCEPT,      /* new, and not to be repeated */
} mesh_rx_t;

typedef struct {
    uint32_t from;
    uint32_t id;
} mesh_seen_t;

#define MESH_ROUTE_SLOTS                64
#define MESH_ROUTE_TX_SLOTS             32
#define MESH_ROUTE_NEIGHBORS            128
#define MESH_ROUTE_TTL_S                1800u
#define MESH_ROUTE_NEIGHBOR_S           7200u
#define MESH_ROUTE_TX_TTL_S             900u
#define MESH_ROUTE_CANDIDATE_NEIGHBOR_S 120u

typedef struct {
    uint32_t peer, via, heard_s;
    bool candidate, probed;
} mesh_route_entry_t;
typedef struct {
    uint32_t peer, id, sent_s;
    uint8_t channel, relayers[8], relayer_count;
    uint8_t payload[MESH_MAX_PAYLOAD_LEN];
    uint16_t len;
    bool transmitted, complete;
} mesh_route_tx_t;

typedef struct {
    uint32_t node_num;      /* who we are */
    mesh_seen_t seen[MESH_SEEN_SLOTS];
    uint16_t seen_next;     /* ring cursor */
    uint16_t seen_count;    /* saturates at MESH_SEEN_SLOTS */
    uint32_t duplicates;
    mesh_route_entry_t routes[MESH_ROUTE_SLOTS];
    mesh_route_entry_t neighbors[MESH_ROUTE_NEIGHBORS];
    mesh_route_tx_t route_tx[MESH_ROUTE_TX_SLOTS];
    uint16_t route_cursor, tx_cursor, neighbor_cursor;
    uint32_t neighbor_overflow_s;
    bool neighbor_overflow;
    bool candidate_location_ok;
    uint32_t route_revision;
} mesh_router_t;

void mesh_router_init(mesh_router_t *r, uint32_t node_num);

/* Classify an inbound packet AND record it. Calling this twice with the same
 * packet returns MESH_RX_DUPLICATE the second time — that is the point, so it
 * must be called exactly once per received frame. */
mesh_rx_t mesh_router_rx(mesh_router_t *r, const mesh_header_t *h);

/* Remember a packet we are about to send, so our own broadcast coming back off
 * a neighbour is recognised instead of being treated as new. */
void mesh_router_sent(mesh_router_t *r, const mesh_header_t *h);

/* All times are monotonic seconds. Reset with the radio profile. Only decoded,
 * policy-accepted direct neighbors enter the resolver. Echoes are matched to the
 * exact saved ciphertext before their mutable relay byte becomes a candidate. */
void mesh_router_neighbor(mesh_router_t *r, const mesh_header_t *h, uint32_t now);
void mesh_router_track(
    mesh_router_t *r, const mesh_header_t *h, const uint8_t *payload, size_t len, uint32_t now);
void mesh_router_transmitted(mesh_router_t *r, uint32_t id, uint32_t now);
void mesh_router_echo(
    mesh_router_t *r, const mesh_header_t *h, const uint8_t *payload, size_t len, uint32_t now);
void mesh_router_reply(mesh_router_t *r, const mesh_header_t *h, uint32_t request_id, uint32_t now);
uint8_t mesh_router_next_hop(mesh_router_t *r, uint32_t peer, uint32_t now);
void mesh_router_forget_route(mesh_router_t *r, uint32_t peer);
/* Restored hints have no restored neighbours or transaction evidence. They
 * get one provisional try only with a current local position and a freshly
 * heard, unambiguous relay. A fresh ACK/echo exchange confirms them normally. */
bool mesh_router_restore_route(
    mesh_router_t *r, uint32_t peer, uint32_t via, uint32_t remaining_s, bool probed, uint32_t now);
void mesh_router_clear_routes(mesh_router_t *r);
uint8_t mesh_router_reply_hops(const mesh_header_t *request, bool has_bitfield, uint8_t configured);

#ifdef __cplusplus
}
#endif
