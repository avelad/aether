#include "mesh_router.h"

#include <string.h>

void mesh_router_init(mesh_router_t *r, uint32_t node_num)
{
    if (r == NULL) {
        return;
    }
    memset(r, 0, sizeof *r);
    r->node_num = node_num;
}

static bool seen_before(const mesh_router_t *r, uint32_t from, uint32_t id)
{
    for (uint16_t i = 0; i < r->seen_count; i++) {
        if (r->seen[i].from == from && r->seen[i].id == id) {
            return true;
        }
    }
    return false;
}

static void remember(mesh_router_t *r, uint32_t from, uint32_t id)
{
    r->seen[r->seen_next].from = from;
    r->seen[r->seen_next].id = id;
    r->seen_next = (uint16_t)((r->seen_next + 1) % MESH_SEEN_SLOTS);
    if (r->seen_count < MESH_SEEN_SLOTS) {
        r->seen_count++;
    }
}

mesh_rx_t mesh_router_rx(mesh_router_t *r, const mesh_header_t *h)
{
    if (r == NULL || h == NULL) {
        return MESH_RX_DUPLICATE;
    }

    /* OUR OWN PACKET COMING BACK, checked before the duplicate test.
     *
     * mesh_router_sent() records everything we transmit so that an echo is not
     * mistaken for somebody else's traffic -- which would make the echo a
     * DUPLICATE, and the one verdict that says "a neighbour repeated it"
     * unreachable for anything we have actually sent. Every copy is OURS, however
     * many neighbours repeat it; the caller decides what that is worth, and must
     * not treat the content as new. */
    if (h->from == r->node_num) {
        if (!seen_before(r, h->from, h->id)) {
            remember(r, h->from, h->id);
        }
        return MESH_RX_OURS;
    }

    /* A muted node still records what it saw, so relayed copies do not reach
     * the app twice. */
    if (seen_before(r, h->from, h->id)) {
        r->duplicates++;
        return MESH_RX_DUPLICATE;
    }
    remember(r, h->from, h->id);

    return MESH_RX_ACCEPT;
}

void mesh_router_sent(mesh_router_t *r, const mesh_header_t *h)
{
    if (r == NULL || h == NULL) {
        return;
    }
    if (seen_before(r, h->from, h->id)) {
        return;
    }
    remember(r, h->from, h->id);
}

static bool route_fresh(uint32_t now, uint32_t then, uint32_t ttl)
{
    return now - then < ttl;
}

void mesh_router_neighbor(mesh_router_t *r, const mesh_header_t *h, uint32_t now)
{
    if (!r || !h || !h->from || h->from == r->node_num || h->from == MESH_NODE_BROADCAST || h->via_mqtt ||
        mesh_header_hops_away(h) != 0 || (h->relay_node && h->relay_node != (uint8_t)h->from)) {
        return;
    }
    unsigned slot = MESH_ROUTE_NEIGHBORS;
    for (unsigned i = 0; i < MESH_ROUTE_NEIGHBORS; i++) {
        if (r->neighbors[i].peer == h->from) {
            slot = i;
            break;
        }
        if (slot == MESH_ROUTE_NEIGHBORS &&
            (!r->neighbors[i].peer || !route_fresh(now, r->neighbors[i].heard_s, MESH_ROUTE_NEIGHBOR_S))) {
            slot = i;
        }
    }
    if (slot == MESH_ROUTE_NEIGHBORS) {
        slot = r->neighbor_cursor++ % MESH_ROUTE_NEIGHBORS;
        r->neighbor_overflow = true;
        r->neighbor_overflow_s = now;
    }
    r->neighbors[slot] = (mesh_route_entry_t){.peer = h->from, .heard_s = now};
}

static uint32_t route_resolve(mesh_router_t *r, uint8_t byte, uint32_t now, uint32_t ttl)
{
    if (!byte || byte == (uint8_t)r->node_num ||
        (r->neighbor_overflow && route_fresh(now, r->neighbor_overflow_s, MESH_ROUTE_NEIGHBOR_S))) {
        return 0;
    }
    uint32_t found = 0;
    for (unsigned i = 0; i < MESH_ROUTE_NEIGHBORS; i++) {
        const mesh_route_entry_t *n = &r->neighbors[i];
        if (!n->peer || (uint8_t)n->peer != byte || !route_fresh(now, n->heard_s, ttl)) {
            continue;
        }
        if (found && found != n->peer) {
            return 0;
        }
        found = n->peer;
    }
    return found;
}

void mesh_router_track(
    mesh_router_t *r, const mesh_header_t *h, const uint8_t *payload, size_t len, uint32_t now)
{
    if (!r || !h || h->from != r->node_num || !h->to || h->to == MESH_NODE_BROADCAST || !h->id ||
        len > MESH_MAX_PAYLOAD_LEN || (!payload && len)) {
        return;
    }
    for (unsigned i = 0; i < MESH_ROUTE_TX_SLOTS; i++) {
        if (r->route_tx[i].id == h->id) {
            return; /* Preserve relay evidence on retry. */
        }
    }
    mesh_route_tx_t *t = &r->route_tx[r->tx_cursor++ % MESH_ROUTE_TX_SLOTS];
    memset(t, 0, sizeof *t);
    t->peer = h->to;
    t->id = h->id;
    t->channel = h->channel;
    t->sent_s = now;
    t->len = (uint16_t)len;
    if (len) {
        memcpy(t->payload, payload, len);
    }
}

void mesh_router_transmitted(mesh_router_t *r, uint32_t id, uint32_t now)
{
    if (!r) {
        return;
    }
    for (unsigned i = 0; i < MESH_ROUTE_TX_SLOTS; i++) {
        if (r->route_tx[i].id == id) {
            r->route_tx[i].transmitted = true;
            r->route_tx[i].sent_s = now;
        }
    }
}

void mesh_router_echo(
    mesh_router_t *r, const mesh_header_t *h, const uint8_t *payload, size_t len, uint32_t now)
{
    if (!r || !h || h->from != r->node_num || h->via_mqtt || !h->relay_node ||
        h->relay_node == (uint8_t)r->node_num || !h->hop_start || h->hop_limit >= h->hop_start) {
        return;
    }
    for (unsigned i = 0; i < MESH_ROUTE_TX_SLOTS; i++) {
        mesh_route_tx_t *t = &r->route_tx[i];
        if (t->id != h->id || t->peer != h->to || t->channel != h->channel || !t->transmitted ||
            t->complete || !route_fresh(now, t->sent_s, MESH_ROUTE_TX_TTL_S) || t->len != len ||
            (len && (!payload || memcmp(payload, t->payload, len) != 0))) {
            continue;
        }
        for (unsigned k = 0; k < t->relayer_count; k++) {
            if (t->relayers[k] == h->relay_node) {
                return;
            }
        }
        if (t->relayer_count < sizeof t->relayers) {
            t->relayers[t->relayer_count++] = h->relay_node;
        }
        return;
    }
}

void mesh_router_reply(mesh_router_t *r, const mesh_header_t *h, uint32_t request_id, uint32_t now)
{
    if (!r || !h || h->to != r->node_num || h->via_mqtt || !request_id) {
        return;
    }
    for (unsigned i = 0; i < MESH_ROUTE_TX_SLOTS; i++) {
        mesh_route_tx_t *t = &r->route_tx[i];
        if (!t->transmitted || t->complete || t->id != request_id || t->peer != h->from ||
            !route_fresh(now, t->sent_s, MESH_ROUTE_TX_TTL_S)) {
            continue;
        }
        const bool direct = mesh_header_hops_away(h) == 0;
        if (direct && h->relay_node && h->relay_node != (uint8_t)h->from) {
            return;
        }
        const uint8_t byte = direct ? (uint8_t)h->from : h->relay_node;
        bool candidate = direct;
        for (unsigned k = 0; k < t->relayer_count; k++) {
            if (t->relayers[k] == byte) {
                candidate = true;
            }
        }
        const uint32_t via = candidate ? route_resolve(r, byte, now, MESH_ROUTE_NEIGHBOR_S) : 0;
        if (!via || (direct && via != h->from)) {
            return;
        }
        unsigned slot = MESH_ROUTE_SLOTS;
        for (unsigned k = 0; k < MESH_ROUTE_SLOTS; k++) {
            if (r->routes[k].peer == h->from) {
                slot = k;
                break;
            }
        }
        if (slot == MESH_ROUTE_SLOTS) {
            slot = r->route_cursor++ % MESH_ROUTE_SLOTS;
        }
        r->routes[slot] = (mesh_route_entry_t){.peer = h->from, .via = via, .heard_s = now};
        r->route_revision++;
        t->complete = true;
        return;
    }
}

uint8_t mesh_router_next_hop(mesh_router_t *r, uint32_t peer, uint32_t now)
{
    if (!r || !peer || peer == MESH_NODE_BROADCAST) {
        return 0;
    }
    for (unsigned i = 0; i < MESH_ROUTE_SLOTS; i++) {
        mesh_route_entry_t *e = &r->routes[i];
        if (e->peer != peer) {
            continue;
        }
        if (!route_fresh(now, e->heard_s, MESH_ROUTE_TTL_S)) {
            e->peer = 0;
            r->route_revision++;
            return 0;
        }
        if (e->candidate) {
            if (!r->candidate_location_ok || e->probed ||
                route_resolve(r, (uint8_t)e->via, now, MESH_ROUTE_CANDIDATE_NEIGHBOR_S) != e->via ||
                route_resolve(r, (uint8_t)e->via, now, MESH_ROUTE_NEIGHBOR_S) != e->via) {
                return 0;
            }
            e->probed = true;
            r->route_revision++;
            return (uint8_t)e->via;
        }
        if (route_resolve(r, (uint8_t)e->via, now, MESH_ROUTE_NEIGHBOR_S) == e->via) {
            return (uint8_t)e->via;
        }
        e->peer = 0;
        r->route_revision++;
    }
    return 0;
}

void mesh_router_forget_route(mesh_router_t *r, uint32_t peer)
{
    if (!r) {
        return;
    }
    for (unsigned i = 0; i < MESH_ROUTE_SLOTS; i++) {
        if (r->routes[i].peer == peer) {
            r->routes[i].peer = 0;
            r->route_revision++;
        }
    }
}

bool mesh_router_restore_route(
    mesh_router_t *r, uint32_t peer, uint32_t via, uint32_t remaining, bool probed, uint32_t now)
{
    if (!r || !peer || !via || peer == r->node_num || via == r->node_num || peer == MESH_NODE_BROADCAST ||
        via == MESH_NODE_BROADCAST || !(uint8_t)via || (uint8_t)via == (uint8_t)r->node_num || !remaining ||
        remaining > MESH_ROUTE_TTL_S) {
        return false;
    }
    unsigned slot = MESH_ROUTE_SLOTS;
    for (unsigned i = 0; i < MESH_ROUTE_SLOTS; i++) {
        if (r->routes[i].peer == peer) {
            return false;
        }
        if (slot == MESH_ROUTE_SLOTS && !r->routes[i].peer) {
            slot = i;
        }
    }
    if (slot == MESH_ROUTE_SLOTS) {
        return false;
    }
    r->routes[slot] = (mesh_route_entry_t){.peer = peer,
        .via = via,
        .heard_s = now - (MESH_ROUTE_TTL_S - remaining),
        .candidate = true,
        .probed = probed};
    r->route_revision++;
    return true;
}

void mesh_router_clear_routes(mesh_router_t *r)
{
    if (!r) {
        return;
    }
    memset(r->routes, 0, sizeof r->routes);
    memset(r->neighbors, 0, sizeof r->neighbors);
    memset(r->route_tx, 0, sizeof r->route_tx);
    r->route_cursor = r->tx_cursor = r->neighbor_cursor = 0;
    r->neighbor_overflow = r->candidate_location_ok = false;
    r->route_revision++;
}

/* RoutingModule::getHopLimitForResponse, firmware v2.8.2.d5f1619. */
uint8_t mesh_router_reply_hops(const mesh_header_t *request, bool has_bitfield, uint8_t configured)
{
    if (!request) {
        return configured;
    }
    int used = mesh_header_hops_away(request);
    if (!request->hop_start && !request->hop_limit && has_bitfield) {
        used = 0;
    }
    if (used < 0) {
        return configured;
    }
    if (used > configured) {
        return (uint8_t)used;
    }
    if (!request->hop_start) {
        return 0;
    }
    if (used + 2 < configured) {
        return (uint8_t)(used + 2);
    }
    return configured;
}
