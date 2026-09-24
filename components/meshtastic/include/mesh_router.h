/*
 * The receive deduplicator: what to do with a packet that just arrived.
 *
 * Meshtastic's routing is deliberately simple. There is no topology and no
 * route table: a packet is broadcast, every node that hears it and has hops
 * left shouts it again, and the mesh floods until the hop limit runs out. What
 * stops that from being an avalanche is one thing — **every node remembers what
 * it has already seen and never repeats it twice**.
 *
 * That memory is this file. Get it wrong and the failure is not subtle: two
 * nodes in range of each other will bounce a single message back and forth
 * until the hop limit expires, on a channel with a 10% duty cycle.
 *
 * Aether is always CLIENT_MUTE. We still remember (from, id), since neighbours
 * may relay one packet more than once and the app must only see it once.
 *
 * The seen-cache is a fixed ring with no allocation. When it wraps, the oldest
 * entry is forgotten and a very old packet could be repeated once more — which
 * is why it is sized against what a busy mesh sends in the time a packet can
 * still be in flight, not against a round number.
 */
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

typedef struct {
    uint32_t     node_num;      /* who we are */
    mesh_seen_t  seen[MESH_SEEN_SLOTS];
    uint16_t     seen_next;     /* ring cursor */
    uint16_t     seen_count;    /* saturates at MESH_SEEN_SLOTS */
    uint32_t     duplicates;
} mesh_router_t;

void mesh_router_init(mesh_router_t *r, uint32_t node_num);

/* Classify an inbound packet AND record it. Calling this twice with the same
 * packet returns MESH_RX_DUPLICATE the second time — that is the point, so it
 * must be called exactly once per received frame. */
mesh_rx_t mesh_router_rx(mesh_router_t *r, const mesh_header_t *h);

/* Remember a packet we are about to send, so our own broadcast coming back off
 * a neighbour is recognised instead of being treated as new. */
void mesh_router_sent(mesh_router_t *r, const mesh_header_t *h);

#ifdef __cplusplus
}
#endif
