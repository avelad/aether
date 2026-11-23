#include <assert.h>
#include <stdio.h>
#include "mesh_router.h"

/* Routing examples follow the upstream next-hop algorithm: a successful
 * response confirms a relay only if it also carried our original packet. */
static void routes(void)
{
    static mesh_router_t r;
    const uint8_t cipher[] = {0x91, 0x82, 0x73};
    mesh_header_t tx = {
        .from = 0xaa11, .to = 0xbb22, .id = 100, .hop_start = 3, .hop_limit = 3, .channel = 0x20};
    mesh_header_t relay = {.from = 0xcc33, .hop_start = 3, .hop_limit = 3, .relay_node = 0x33};
    mesh_header_t ack = {.from = 0xbb22, .to = 0xaa11, .hop_start = 3, .hop_limit = 2, .relay_node = 0x33};
    mesh_router_init(&r, tx.from);
    mesh_router_neighbor(&r, &relay, 100);
    mesh_router_track(&r, &tx, cipher, sizeof cipher, 100);
    mesh_router_transmitted(&r, tx.id, 101);
    mesh_router_reply(&r, &ack, tx.id, 102);
    assert(!mesh_router_next_hop(&r, tx.to, 102)); /* No corroborating echo. */
    mesh_header_t echo = tx;
    echo.hop_limit = 2;
    echo.relay_node = 0x33;
    const uint8_t wrong_cipher[] = {0x91, 0x82, 0x74};
    mesh_router_echo(&r, &echo, wrong_cipher, sizeof wrong_cipher, 102);
    mesh_router_reply(&r, &ack, tx.id, 103);
    assert(!mesh_router_next_hop(&r, tx.to, 103));
    mesh_router_echo(&r, &echo, cipher, sizeof cipher, 104);
    mesh_header_t impostor = ack;
    impostor.from = 0xdd44;
    mesh_router_reply(&r, &impostor, tx.id, 105);
    assert(!mesh_router_next_hop(&r, tx.to, 105));
    mesh_router_reply(&r, &ack, tx.id + 1, 105);
    assert(!mesh_router_next_hop(&r, tx.to, 105));
    mesh_router_reply(&r, &ack, tx.id, 106);
    assert(mesh_router_next_hop(&r, tx.to, 106) == 0x33);
    mesh_router_forget_route(&r, tx.to);
    assert(!mesh_router_next_hop(&r, tx.to, 106));

    /* A direct response establishes the destination itself as next-hop. */
    tx.id++;
    mesh_router_track(&r, &tx, cipher, sizeof cipher, 110);
    mesh_router_transmitted(&r, tx.id, 111);
    ack.hop_limit = 3;
    ack.relay_node = 0x22;
    mesh_router_neighbor(&r, &ack, 112);
    mesh_router_reply(&r, &ack, tx.id, 112);
    assert(mesh_router_next_hop(&r, tx.to, 112) == 0x22);
    relay.from = 0xdd22;
    relay.relay_node = 0x22;
    mesh_router_neighbor(&r, &relay, 113);
    assert(!mesh_router_next_hop(&r, tx.to, 113)); /* Ambiguous low byte. */
    mesh_router_init(&r, tx.from);
    mesh_router_track(&r, &tx, cipher, sizeof cipher, 200);
    mesh_router_neighbor(&r, &ack, 200);
    mesh_router_reply(&r, &ack, tx.id, 200);
    assert(!mesh_router_next_hop(&r, tx.to, 200)); /* Queued is not transmitted. */
    mesh_router_transmitted(&r, tx.id, 201);
    mesh_router_reply(&r, &ack, tx.id, 202);
    assert(mesh_router_next_hop(&r, tx.to, 202) == 0x22);
    assert(!mesh_router_next_hop(&r, tx.to, 202 + MESH_ROUTE_TTL_S));

    /* Monotonic wrap, unknown hops, MQTT, stale requests and saturated neighbor
     * resolution all fail safely to flooding. */
    mesh_router_init(&r, tx.from);
    mesh_router_track(&r, &tx, cipher, sizeof cipher, UINT32_MAX - 2);
    mesh_router_transmitted(&r, tx.id, UINT32_MAX - 1);
    mesh_router_neighbor(&r, &ack, 1);
    mesh_router_reply(&r, &ack, tx.id, 2);
    assert(mesh_router_next_hop(&r, tx.to, 3) == 0x22);
    mesh_router_init(&r, tx.from);
    ack.via_mqtt = true;
    mesh_router_neighbor(&r, &ack, 1);
    assert(!r.neighbors[0].peer);
    ack.via_mqtt = false;
    for (uint32_t i = 1; i <= MESH_ROUTE_NEIGHBORS + 1; i++) {
        relay.from = 0x10000 + i;
        relay.relay_node = (uint8_t)relay.from;
        mesh_router_neighbor(&r, &relay, 10);
    }
    mesh_router_neighbor(&r, &ack, 11);
    mesh_router_track(&r, &tx, cipher, sizeof cipher, 11);
    mesh_router_transmitted(&r, tx.id, 12);
    mesh_router_reply(&r, &ack, tx.id, 13);
    assert(!mesh_router_next_hop(&r, tx.to, 13));
    mesh_header_t request = {.hop_start = 7, .hop_limit = 2};
    assert(mesh_router_reply_hops(&request, false, 3) == 5);
    request.hop_start = 3;
    request.hop_limit = 3;
    assert(mesh_router_reply_hops(&request, false, 7) == 2);
    request.hop_limit = 2;
    assert(mesh_router_reply_hops(&request, false, 7) == 3);
    request.hop_start = request.hop_limit = 0;
    assert(mesh_router_reply_hops(&request, true, 3) == 0);
    assert(mesh_router_reply_hops(&request, false, 3) == 3);
    request.hop_limit = 1;
    assert(mesh_router_reply_hops(&request, true, 3) == 3);
    puts("mesh_router: confirmed routes, collisions, expiry and fallback passed");
}

int main(void)
{
    mesh_router_t r;
    mesh_router_init(&r, 0xAA11);
    mesh_header_t h = {.from = 0x1234, .to = MESH_NODE_BROADCAST, .id = 77, .hop_limit = 3};
    assert(mesh_router_rx(&r, &h) == MESH_RX_ACCEPT);
    assert(mesh_router_rx(&r, &h) == MESH_RX_DUPLICATE);
    assert(r.duplicates == 1);

    h.from = 0x5678;  /* same id, different sender */
    assert(mesh_router_rx(&r, &h) == MESH_RX_ACCEPT);
    h.from = 0xAA11;  /* our own echo */
    assert(mesh_router_rx(&r, &h) == MESH_RX_OURS);

    /* A packet we TRANSMITTED, then heard again from neighbours. mesh_router_sent()
     * records it so it is not mistaken for somebody's traffic; that must not
     * make every echo a DUPLICATE, or the verdict that proves a broadcast
     * reached anybody is unreachable. Each repeat is OURS, however many there are. */
    mesh_router_init(&r, 0xAA11);
    mesh_header_t mine = {.from = 0xAA11, .to = MESH_NODE_BROADCAST, .id = 900, .hop_limit = 3};
    mesh_router_sent(&r, &mine);
    assert(mesh_router_rx(&r, &mine) == MESH_RX_OURS);
    assert(mesh_router_rx(&r, &mine) == MESH_RX_OURS);
    mesh_header_t theirs = mine;
    theirs.from = 0x1234;                  /* same id from somebody else is not ours */
    assert(mesh_router_rx(&r, &theirs) == MESH_RX_ACCEPT);
    assert(r.duplicates == 0);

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
    routes();
    puts("mesh_router: receive deduplication passed");
    return 0;
}
