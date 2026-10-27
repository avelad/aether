#include "mesh_router.h"

#include <string.h>

void mesh_router_init(mesh_router_t *r, uint32_t node_num)
{
    if (r == NULL) return;
    memset(r, 0, sizeof *r);
    r->node_num = node_num;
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

    /* OUR OWN PACKET COMING BACK, checked before the duplicate test.
     *
     * mesh_router_sent() records everything we transmit so that an echo is not
     * mistaken for somebody else's traffic -- which would make the echo a
     * DUPLICATE, and the one verdict that says "a neighbour repeated it"
     * unreachable for anything we have actually sent. Every copy is OURS, however
     * many neighbours repeat it; the caller decides what that is worth, and must
     * not treat the content as new. */
    if (h->from == r->node_num) {
        if (!seen_before(r, h->from, h->id)) remember(r, h->from, h->id);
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
    if (r == NULL || h == NULL) return;
    if (seen_before(r, h->from, h->id)) return;
    remember(r, h->from, h->id);
}
