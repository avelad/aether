/*
 * The node database.
 *
 * A real Spanish mesh had 107 nodes in its list, so the interesting cases are
 * not "does it store one" but what happens when it is full, when a favourite is
 * silent, and when a node has told us nothing about itself yet.
 */
#include <stdio.h>
#include <string.h>

#include "mesh_nodedb.h"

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

static void test_hearing(void)
{
    printf("nodedb: a node exists the moment we hear it\n");
    mesh_nodedb_clear();

    CHECK(mesh_nodedb_count() == 0, "starts empty");
    mesh_node_t *n = mesh_nodedb_heard(0x1111u, 1000, -96, 4.8f, 2);
    CHECK(n != NULL && mesh_nodedb_count() == 1, "first sighting creates an entry");
    CHECK(n->rssi_dbm == -96 && n->hops == 2, "link fields");

    /* Hearing it again updates rather than duplicating. */
    mesh_nodedb_heard(0x1111u, 2000, -80, 6.0f, 1);
    CHECK(mesh_nodedb_count() == 1, "a second packet created a second entry");
    CHECK(mesh_nodedb_find(0x1111u)->rssi_dbm == -80, "the link was not updated");

    /* Neither of these is a node, and either would sit at the top forever. */
    CHECK(mesh_nodedb_heard(0, 1000, -90, 1.0f, 1) == NULL, "node 0 is not a node");
    CHECK(mesh_nodedb_heard(0xFFFFFFFFu, 1000, -90, 1.0f, 1) == NULL,
          "the broadcast address is not a node");
    CHECK(mesh_nodedb_count() == 1, "a rejected number still made an entry");
}

/* "We do not know" must not be shown as "zero hops", which claims a direct
 * neighbour and is wrong for every relayed packet from old firmware. */
static void test_unknown_hops(void)
{
    printf("nodedb: unknown hops stays unknown\n");
    mesh_nodedb_clear();

    mesh_node_t *n = mesh_nodedb_heard(0x2222u, 1000, -90, 1.0f, -1);
    CHECK(n->hops == -1, "hops should be -1, got %d", n->hops);

    n = mesh_nodedb_heard(0x3333u, 1000, -90, 1.0f, 0);
    CHECK(n->hops == 0, "a genuine 0 hops must survive as 0");

    /* The end that matters, and the one a negative control exposed. Hop counts
     * are three bits, so 200 is a caller's arithmetic gone wrong. A bare
     * (int8_t) cast makes it -56, which would then read as "unknown" and hide
     * the bug behind a plausible-looking dash. */
    n = mesh_nodedb_heard(0x4444u, 1000, -90, 1.0f, 200);
    CHECK(n->hops == MESH_HOP_MAX, "200 hops should clamp to %d, got %d",
          MESH_HOP_MAX, n->hops);
    CHECK(n->hops > 0, "an over-range hop count must not read as unknown");
}

static void test_order(void)
{
    printf("nodedb: most recently heard first\n");
    mesh_nodedb_clear();

    mesh_nodedb_heard(0xAAAAu, 1000, -90, 1.0f, 1);
    mesh_nodedb_heard(0xBBBBu, 2000, -90, 1.0f, 1);
    mesh_nodedb_heard(0xCCCCu, 1500, -90, 1.0f, 1);

    CHECK(mesh_nodedb_at(0)->num == 0xBBBBu, "newest should be first");
    CHECK(mesh_nodedb_at(1)->num == 0xCCCCu, "then the middle one");
    CHECK(mesh_nodedb_at(2)->num == 0xAAAAu, "then the oldest");

    /* The oldest speaks again and goes to the top. */
    mesh_nodedb_heard(0xAAAAu, 3000, -90, 1.0f, 1);
    CHECK(mesh_nodedb_at(0)->num == 0xAAAAu, "a node that just spoke should lead");
    CHECK(mesh_nodedb_count() == 3, "re-ordering changed the count");
}

/* The whole point of a favourite. */
static void test_favourites(void)
{
    printf("nodedb: a favourite leads even when it has gone quiet\n");
    mesh_nodedb_clear();

    mesh_nodedb_heard(0xF00Du, 1000, -90, 1.0f, 1);   /* long ago */
    for (uint32_t i = 0; i < 5; i++) {
        mesh_nodedb_heard(0x100u + i, 9000 + i, -90, 1.0f, 1);
    }
    CHECK(mesh_nodedb_at(0)->num != 0xF00Du, "setup: it should be buried");

    CHECK(mesh_nodedb_set_favourite(0xF00Du, true), "favourite failed");
    CHECK(mesh_nodedb_at(0)->num == 0xF00Du,
          "a favourite must lead even though it was heard first — that is "
          "precisely when it is worth seeing");

    /* And the ordinary ones keep their own order below it. */
    CHECK(mesh_nodedb_at(1)->num == 0x104u, "the newest ordinary node follows");

    /* Unpinning drops it back to where its timestamp puts it. */
    mesh_nodedb_set_favourite(0xF00Du, false);
    CHECK(mesh_nodedb_at(0)->num == 0x104u, "unpinning did not restore the order");
    CHECK(mesh_nodedb_at(5)->num == 0xF00Du, "it should fall to the bottom");

    CHECK(!mesh_nodedb_set_favourite(0xDEADu, true), "a node we do not have");
}

/* Full is the normal state on a busy mesh, not an edge case. */
static void test_full(void)
{
    printf("nodedb: a full table evicts the stalest, never a favourite\n");
    mesh_nodedb_clear();

    for (uint32_t i = 0; i < MESH_NODES_MAX; i++) {
        mesh_nodedb_heard(0x1000u + i, 1000 + i, -90, 1.0f, 1);
    }
    CHECK(mesh_nodedb_count() == MESH_NODES_MAX, "should be full");

    /* 0x1000 was heard first, so it is the one to go. */
    mesh_nodedb_set_favourite(0x1000u, true);
    mesh_nodedb_heard(0x9999u, 99999, -90, 1.0f, 1);

    CHECK(mesh_nodedb_find(0x1000u) != NULL,
          "the favourite was evicted — pinning must survive a busy mesh");
    CHECK(mesh_nodedb_find(0x1001u) == NULL,
          "the stalest ordinary node should have gone instead");
    CHECK(mesh_nodedb_find(0x9999u) != NULL, "the new node was not recorded");
    CHECK(mesh_nodedb_count() == MESH_NODES_MAX, "the table grew past its bound");

    /* Every slot a favourite: refuse rather than throw one away. */
    mesh_nodedb_clear();
    for (uint32_t i = 0; i < MESH_NODES_MAX; i++) {
        mesh_nodedb_heard(0x2000u + i, 1000 + i, -90, 1.0f, 1);
        mesh_nodedb_set_favourite(0x2000u + i, true);
    }
    CHECK(mesh_nodedb_heard(0x8888u, 99999, -90, 1.0f, 1) == NULL,
          "with every slot pinned, a new node must be refused, not swapped in");
    CHECK(mesh_nodedb_count() == MESH_NODES_MAX, "count changed");
}

static void test_name(void)
{
    printf("nodedb: a node with no name still has one to show\n");
    mesh_nodedb_clear();

    mesh_node_t *n = mesh_nodedb_heard(0x7C3D19AFu, 1000, -90, 1.0f, 1);
    char buf[24];
    CHECK(strcmp(mesh_nodedb_name(n, buf, sizeof buf), "!7c3d19af") == 0,
          "an unintroduced node should read as !7c3d19af, got \"%s\"",
          mesh_nodedb_name(n, buf, sizeof buf));

    snprintf(n->short_name, sizeof n->short_name, "%s", "AGLA");
    CHECK(strcmp(mesh_nodedb_name(n, buf, sizeof buf), "AGLA") == 0,
          "the short name should win over the number");

    snprintf(n->long_name, sizeof n->long_name, "%s", "AGILA");
    CHECK(strcmp(mesh_nodedb_name(n, buf, sizeof buf), "AGILA") == 0,
          "the long name should win over the short one");

    CHECK(mesh_nodedb_name(NULL, buf, sizeof buf)[0] == '\0', "NULL node");
}

/* A list that only ever grows is a list nobody can read. */
static void test_prune(void)
{
    printf("nodedb: nodes unheard for a month are forgotten\n");
    mesh_nodedb_clear();

    const uint32_t now = 100u * 24u * 3600u;    /* day 100 */
    const uint32_t day = 24u * 3600u;

    mesh_nodedb_heard(0xA1u, now - 2 * day,  -90, 1.0f, 1);   /* recent  */
    mesh_nodedb_heard(0xA2u, now - 40 * day, -90, 1.0f, 1);   /* ancient */
    mesh_nodedb_heard(0xA3u, now - 29 * day, -90, 1.0f, 1);   /* just inside */
    mesh_nodedb_heard(0xA4u, now - 31 * day, -90, 1.0f, 1);   /* just outside */
    CHECK(mesh_nodedb_count() == 4, "setup");

    const int gone = mesh_nodedb_prune(now, MESH_NODE_STALE_S);
    CHECK(gone == 2, "removed %d, expected 2", gone);
    CHECK(mesh_nodedb_find(0xA1u) && mesh_nodedb_find(0xA3u),
          "a node inside the window was forgotten");
    CHECK(!mesh_nodedb_find(0xA2u) && !mesh_nodedb_find(0xA4u),
          "a node outside the window survived");
    CHECK(mesh_nodedb_count() == 2, "the count was not updated");

    /* Order survives: the list was already sorted and pruning keeps it so. */
    CHECK(mesh_nodedb_at(0)->num == 0xA1u, "the newest should still lead");
    CHECK(mesh_nodedb_at(1)->num == 0xA3u, "order broke during the prune");
}

/* A favourite that has gone quiet is the case somebody most wants to see. */
static void test_prune_keeps_favourites(void)
{
    printf("nodedb: a prune never forgets a favourite\n");
    mesh_nodedb_clear();

    const uint32_t now = 100u * 24u * 3600u;
    mesh_nodedb_heard(0xF1u, now - 90u * 24u * 3600u, -90, 1.0f, 1);
    mesh_nodedb_set_favourite(0xF1u, true);
    mesh_nodedb_heard(0xF2u, now - 90u * 24u * 3600u, -90, 1.0f, 1);

    const int gone = mesh_nodedb_prune(now, MESH_NODE_STALE_S);
    CHECK(gone == 1, "removed %d, expected only the ordinary one", gone);
    CHECK(mesh_nodedb_find(0xF1u) != NULL,
          "a favourite silent for three months was deleted — that is exactly "
          "when somebody wants to see it has gone quiet");
    CHECK(mesh_nodedb_find(0xF2u) == NULL, "the ordinary one should have gone");
}

/* An SNTP step or a GNSS fix correcting the RTC puts every timestamp in the
 * future. Unsigned arithmetic would make every node look ancient. */
static void test_prune_backwards_clock(void)
{
    printf("nodedb: a clock that jumped backwards forgets nobody\n");
    mesh_nodedb_clear();

    mesh_nodedb_heard(0xB1u, 5000000, -90, 1.0f, 1);
    mesh_nodedb_heard(0xB2u, 5000001, -90, 1.0f, 1);

    /* "now" is before everything we recorded. */
    const int gone = mesh_nodedb_prune(1000, MESH_NODE_STALE_S);
    CHECK(gone == 0, "a backwards clock emptied the list: removed %d", gone);
    CHECK(mesh_nodedb_count() == 2, "count is %d", mesh_nodedb_count());

    /* And zero means never forget, which is a legal choice. */
    mesh_nodedb_clear();
    mesh_nodedb_heard(0xC1u, 0, -90, 1.0f, 1);
    CHECK(mesh_nodedb_prune(999999999u, 0) == 0, "a cutoff of 0 must forget nobody");
}

int main(void)
{
    printf("mesh_nodedb: who is out there\n");
    test_hearing();
    test_unknown_hops();
    test_order();
    test_favourites();
    test_full();
    test_prune();
    test_prune_keeps_favourites();
    test_prune_backwards_clock();
    test_name();

    if (fails) { printf("mesh_nodedb: %d FAILED\n", fails); return 1; }
    printf("mesh_nodedb: all checks passed\n");
    return 0;
}
