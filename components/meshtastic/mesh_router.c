#include "mesh_router.h"

#include <string.h>

void mesh_router_init(mesh_router_t *r, uint32_t node_num, mesh_role_t role)
{
    if (r == NULL) return;
    memset(r, 0, sizeof *r);
    r->node_num = node_num;
    r->role = role;
}

static bool seen_before(const mesh_router_t *r, uint32_t from, uint32_t id)
{
    for (uint16_t i = 0; i < r->seen_count; i++) {
        if (r->seen[i].from == from && r->seen[i].id == id) return true;
    }
    return false;
}

static void remember(mesh_router_t *r, uint32_t from, uint32_t id)
{
    r->seen[r->seen_next].from = from;
    r->seen[r->seen_next].id = id;
    r->seen_next = (uint16_t)((r->seen_next + 1) % MESH_SEEN_SLOTS);
    if (r->seen_count < MESH_SEEN_SLOTS) r->seen_count++;
}

mesh_rx_t mesh_router_rx(mesh_router_t *r, const mesh_header_t *h)
{
    if (r == NULL || h == NULL) return MESH_RX_DUPLICATE;

    /* Duplicate first, and before every other test. A muted node still has to
     * record what it saw, and a packet of our own that comes back twice must
     * not be reported twice either. */
    if (seen_before(r, h->from, h->id)) {
        r->duplicates++;
        return MESH_RX_DUPLICATE;
    }
    remember(r, h->from, h->id);

    /* Our own broadcast, relayed back by a neighbour. Not new, not to be
     * repeated -- and worth telling apart from a duplicate, because it is the
     * only evidence a broadcast reached anybody at all. */
    if (h->from == r->node_num) return MESH_RX_OURS;

    if (h->hop_limit == 0) return MESH_RX_ACCEPT;   /* travelled far enough */
    if (r->role == MESH_ROLE_CLIENT_MUTE) return MESH_RX_ACCEPT;

    r->relayed++;
    return MESH_RX_RELAY;
}

bool mesh_router_relay(const mesh_router_t *r, mesh_header_t *h)
{
    if (r == NULL || h == NULL) return false;
    if (h->hop_limit == 0) return false;

    h->hop_limit--;
    /* hop_start is left alone on purpose -- see the header. */
    h->relay_node = (uint8_t)(r->node_num & 0xFF);
    return true;
}

void mesh_router_sent(mesh_router_t *r, const mesh_header_t *h)
{
    if (r == NULL || h == NULL) return;
    if (seen_before(r, h->from, h->id)) return;
    remember(r, h->from, h->id);
}
