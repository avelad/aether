/*
 * The flood router.
 *
 * The failure this is really guarding against is not a wrong answer, it is a
 * storm: two nodes in range of each other bouncing one message back and forth
 * until the hop limit expires, on a channel with a 10 % duty cycle. So the
 * tests are mostly about what happens on the SECOND sighting of a packet.
 */
#include <stdio.h>
#include <string.h>

#include "mesh_router.h"

static int fails;

#define CHECK(cond, ...)                                                      \
    do {                                                                      \
        if (!(cond)) {                                                        \
            printf("  FAIL %s:%d: ", __FILE__, __LINE__);                     \
            printf(__VA_ARGS__);                                              \
            printf("\n");                                                     \
            fails++;                                                          \
        }                                                                     \
    } while (0)

#define US 0x0000AA11u

static mesh_header_t pkt(uint32_t from, uint32_t id, uint8_t hops)
{
    mesh_header_t h = {0};
    h.to = MESH_NODE_BROADCAST;
    h.from = from;
    h.id = id;
    h.hop_limit = hops;
    h.hop_start = hops;
    return h;
}

static void test_relay_once(void)
{
    printf("router: a packet is relayed once and never again\n");

    mesh_router_t r;
    mesh_router_init(&r, US, MESH_ROLE_CLIENT);

    mesh_header_t h = pkt(0x1234u, 77, 3);
    CHECK(mesh_router_rx(&r, &h) == MESH_RX_RELAY, "first sighting should relay");

    /* The same packet again — from a second neighbour that also relayed it.
     * This is the case that becomes a storm if it is got wrong. */
    CHECK(mesh_router_rx(&r, &h) == MESH_RX_DUPLICATE, "second sighting relayed again");
    CHECK(mesh_router_rx(&r, &h) == MESH_RX_DUPLICATE, "third sighting relayed again");
    CHECK(r.relayed == 1, "relayed counter is %u, expected 1", r.relayed);
    CHECK(r.duplicates == 2, "duplicate counter is %u, expected 2", r.duplicates);
}

static void test_identity_is_from_and_id(void)
{
    printf("router: packets differ by (from, id), not by one or the other\n");

    mesh_router_t r;
    mesh_router_init(&r, US, MESH_ROLE_CLIENT);

    mesh_header_t a = pkt(0x1111u, 5, 3);
    mesh_header_t b = pkt(0x2222u, 5, 3);   /* same id, different sender */
    mesh_header_t c = pkt(0x1111u, 6, 3);   /* same sender, different id  */

    CHECK(mesh_router_rx(&r, &a) == MESH_RX_RELAY, "a");
    CHECK(mesh_router_rx(&r, &b) == MESH_RX_RELAY,
          "two nodes may use the same packet id — that is not a duplicate");
    CHECK(mesh_router_rx(&r, &c) == MESH_RX_RELAY,
          "a second packet from the same node is not a duplicate");
}

static void test_our_own_echo(void)
{
    printf("router: our own broadcast coming back is not new traffic\n");

    mesh_router_t r;
    mesh_router_init(&r, US, MESH_ROLE_CLIENT);

    mesh_header_t mine = pkt(US, 900, 3);
    mesh_router_sent(&r, &mine);

    /* A neighbour repeats it. That is the only evidence the broadcast reached
     * anybody, so it must be distinguishable from a plain duplicate. */
    CHECK(mesh_router_rx(&r, &mine) == MESH_RX_DUPLICATE,
          "an echo of a packet we recorded as sent should be a duplicate");

    /* And one we never recorded, so the OURS path is reachable. */
    mesh_router_t r2;
    mesh_router_init(&r2, US, MESH_ROLE_CLIENT);
    mesh_header_t echo = pkt(US, 901, 2);
    CHECK(mesh_router_rx(&r2, &echo) == MESH_RX_OURS,
          "a packet claiming to be from us must not be relayed");
    CHECK(r2.relayed == 0, "we relayed our own packet");
}

static void test_hop_exhaustion(void)
{
    printf("router: a packet with no hops left is kept, not repeated\n");

    mesh_router_t r;
    mesh_router_init(&r, US, MESH_ROLE_CLIENT);

    mesh_header_t spent = pkt(0x1234u, 1, 0);
    CHECK(mesh_router_rx(&r, &spent) == MESH_RX_ACCEPT,
          "a packet at hop 0 should still be delivered to the app");
    CHECK(r.relayed == 0, "relayed a packet with no hops left");
}

static void test_client_mute(void)
{
    printf("router: CLIENT_MUTE receives everything and repeats nothing\n");

    mesh_router_t r;
    mesh_router_init(&r, US, MESH_ROLE_CLIENT_MUTE);

    mesh_header_t h = pkt(0x1234u, 55, 3);
    CHECK(mesh_router_rx(&r, &h) == MESH_RX_ACCEPT,
          "a muted node must still receive");
    CHECK(r.relayed == 0, "a muted node relayed");

    /* Crucially it must still REMEMBER, or the app sees the same message once
     * per neighbour that repeats it. */
    CHECK(mesh_router_rx(&r, &h) == MESH_RX_DUPLICATE,
          "a muted node did not record what it had seen");
}

static void test_relay_rewrite(void)
{
    printf("router: relaying spends a hop and keeps hop_start\n");

    mesh_router_t r;
    mesh_router_init(&r, US, MESH_ROLE_CLIENT);

    mesh_header_t h = pkt(0x1234u, 3, 3);
    h.relay_node = 0x99;
    CHECK(mesh_router_relay(&r, &h), "relay refused a packet with hops left");
    CHECK(h.hop_limit == 2, "hop_limit is %u, expected 2", h.hop_limit);
    /* The mistake worth a test of its own: overwriting hop_start makes every
     * later receiver compute zero hops travelled, for the whole mesh. */
    CHECK(h.hop_start == 3, "hop_start was rewritten to %u", h.hop_start);
    CHECK(mesh_header_hops_away(&h) == 1, "hops away should be 1, got %d",
          mesh_header_hops_away(&h));
    CHECK(h.relay_node == (US & 0xFF), "relay_node is %02x, expected %02x",
          h.relay_node, US & 0xFF);

    mesh_header_t spent = pkt(0x1234u, 4, 0);
    CHECK(!mesh_router_relay(&r, &spent), "relay accepted a packet at hop 0");
}

/* The ring is finite, and what happens when it wraps is a real behaviour, not
 * an implementation detail: the oldest packet becomes repeatable again. */
static void test_ring_wraps(void)
{
    printf("router: the seen-cache holds %d and forgets the oldest\n", MESH_SEEN_SLOTS);

    mesh_router_t r;
    mesh_router_init(&r, US, MESH_ROLE_CLIENT);

    mesh_header_t first = pkt(0x1234u, 1, 3);
    CHECK(mesh_router_rx(&r, &first) == MESH_RX_RELAY, "first");

    /* Fill the ring exactly, so `first` is still the oldest and still present. */
    for (uint32_t i = 2; i <= MESH_SEEN_SLOTS; i++) {
        mesh_header_t h = pkt(0x1234u, i, 3);
        mesh_router_rx(&r, &h);
    }
    CHECK(mesh_router_rx(&r, &first) == MESH_RX_DUPLICATE,
          "the oldest entry was forgotten one packet too early");

    /* One more evicts it. */
    mesh_header_t extra = pkt(0x1234u, MESH_SEEN_SLOTS + 1, 3);
    mesh_router_rx(&r, &extra);
    CHECK(mesh_router_rx(&r, &first) == MESH_RX_RELAY,
          "the ring did not wrap — the oldest entry should be forgotten");
}

int main(void)
{
    printf("mesh_router: flood routing\n");
    test_relay_once();
    test_identity_is_from_and_id();
    test_our_own_echo();
    test_hop_exhaustion();
    test_client_mute();
    test_relay_rewrite();
    test_ring_wraps();

    if (fails) {
        printf("mesh_router: %d FAILED\n", fails);
        return 1;
    }
    printf("mesh_router: all checks passed\n");
    return 0;
}
