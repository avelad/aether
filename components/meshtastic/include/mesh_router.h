/*
 * The flood router: what to do with a packet that just arrived.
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
 * WHAT DECIDES A REPEAT
 *
 *   - Have we seen (from, id) before? Then no, whatever else is true.
 *   - Is it ours? A packet we sent that comes back is a neighbour relaying it,
 *     which is confirmation, not work to do.
 *   - Are there hops left? hop_limit 0 means the packet has travelled as far as
 *     the sender allowed.
 *   - Are we CLIENT_MUTE? Then we never relay — see docs/PHASE6-MESHTASTIC.md
 *     5.1. Note this is the LAST test, not the first: a muted node still has to
 *     record what it has seen, or it will hand the same message to the app
 *     twice when a neighbour repeats it.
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

typedef enum {
    MESH_ROLE_CLIENT = 0,   /* relays for others — Meshtastic's default */
    MESH_ROLE_CLIENT_MUTE,  /* a leaf: talks for itself, repeats nothing */
} mesh_role_t;

/* What the caller should do with the packet it just handed over. */
typedef enum {
    MESH_RX_DUPLICATE,   /* seen before; drop silently, do not show it twice */
    MESH_RX_OURS,        /* our own packet, echoed by a relaying neighbour */
    MESH_RX_ACCEPT,      /* new, and not to be repeated */
    MESH_RX_RELAY,       /* new, and it should go back out — see mesh_router_relay() */
} mesh_rx_t;

typedef struct {
    uint32_t from;
    uint32_t id;
} mesh_seen_t;

typedef struct {
    uint32_t     node_num;      /* who we are */
    mesh_role_t  role;
    mesh_seen_t  seen[MESH_SEEN_SLOTS];
    uint16_t     seen_next;     /* ring cursor */
    uint16_t     seen_count;    /* saturates at MESH_SEEN_SLOTS */
    /* Counters, for the radio screen. Airtime spent relaying other people's
     * traffic is the number that makes CLIENT_MUTE a real choice rather than a
     * preference. */
    uint32_t     relayed;
    uint32_t     duplicates;
} mesh_router_t;

void mesh_router_init(mesh_router_t *r, uint32_t node_num, mesh_role_t role);

/* Classify an inbound packet AND record it. Calling this twice with the same
 * packet returns MESH_RX_DUPLICATE the second time — that is the point, so it
 * must be called exactly once per received frame. */
mesh_rx_t mesh_router_rx(mesh_router_t *r, const mesh_header_t *h);

/* Rewrite a header for retransmission: one hop spent, and our own low byte
 * recorded as the relay. Returns false if there were no hops to spend, which
 * should not happen if the caller acted on MESH_RX_RELAY.
 *
 * hop_start is deliberately NOT touched: it records what the ORIGINAL sender
 * allowed, and it is what lets every later receiver work out how far the packet
 * has travelled. Overwriting it is a mistake that makes every hop count read
 * zero for the rest of the mesh. */
bool mesh_router_relay(const mesh_router_t *r, mesh_header_t *h);

/* Remember a packet we are about to send, so our own broadcast coming back off
 * a neighbour is recognised instead of being treated as new. */
void mesh_router_sent(mesh_router_t *r, const mesh_header_t *h);

#ifdef __cplusplus
}
#endif
