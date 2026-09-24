#include <assert.h>
#include <stdio.h>
#include "mesh_router.h"

int main(void)
{
    mesh_router_t r;
    mesh_router_init(&r, 0xAA11);
    mesh_header_t h = {.from = 0x1234, .to = MESH_NODE_BROADCAST,
                       .id = 77, .hop_limit = 3};
    assert(mesh_router_rx(&r, &h) == MESH_RX_ACCEPT);
    assert(mesh_router_rx(&r, &h) == MESH_RX_DUPLICATE);
    assert(r.duplicates == 1);

    h.from = 0x5678;  /* same id, different sender */
    assert(mesh_router_rx(&r, &h) == MESH_RX_ACCEPT);
    h.from = 0xAA11;  /* our own echo */
    assert(mesh_router_rx(&r, &h) == MESH_RX_OURS);

    mesh_router_init(&r, 0xAA11);
    for (uint32_t id = 1; id <= MESH_SEEN_SLOTS; id++) {
        h.from = 0x1234;
        h.id = id;
        assert(mesh_router_rx(&r, &h) == MESH_RX_ACCEPT);
    }
    h.id = 1;
    assert(mesh_router_rx(&r, &h) == MESH_RX_DUPLICATE);
    h.id = MESH_SEEN_SLOTS + 1;
    assert(mesh_router_rx(&r, &h) == MESH_RX_ACCEPT);
    h.id = 1;
    assert(mesh_router_rx(&r, &h) == MESH_RX_ACCEPT);
    puts("mesh_router: receive deduplication passed");
    return 0;
}
