/*
 * The node database.
 *
 * A real Spanish mesh had 107 nodes in its list, so the interesting cases are
 * not "does it store one" but what happens when it is full, when a favourite is
 * silent, and when a node has told us nothing about itself yet.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "mesh_nodedb.h"
#include "mesh_hw_model.h"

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

static void test_hw_models(void)
{
    CHECK(mesh_hw_model_name(43) && strcmp(mesh_hw_model_name(43), "HELTEC_V3") == 0,
          "Heltec V3 hardware ID must resolve");
    CHECK(mesh_hw_model_name(50) && strcmp(mesh_hw_model_name(50), "T_DECK") == 0,
          "T-Deck hardware ID must resolve");
    CHECK(mesh_hw_model_name(254) == NULL && mesh_hw_model_name(UINT32_MAX) == NULL,
          "unknown hardware IDs must remain unknown");
}

static void test_hearing(void)
{
    printf("nodedb: a node exists the moment we hear it\n");
    mesh_nodedb_clear();

    CHECK(mesh_nodedb_count() == 0, "starts empty");
    const uint32_t rev = mesh_nodedb_revision();
    mesh_node_t *n = mesh_nodedb_heard(0x1111u, 1000, -96, 4.8f, 2);
    CHECK(n != NULL && mesh_nodedb_count() == 1, "first sighting creates an entry");
    CHECK(mesh_nodedb_revision() != rev, "a new node must wake the live list");
    CHECK(n->rssi_dbm == -96 && n->hops == 2, "link fields");

    /* Hearing it again updates rather than duplicating. */
    mesh_nodedb_heard(0x1111u, 2000, -80, 6.0f, 1);
    CHECK(mesh_nodedb_count() == 1, "a second packet created a second entry");
    CHECK(mesh_nodedb_find(0x1111u)->rssi_dbm == -80, "the link was not updated");
    const uint32_t link_rev = mesh_nodedb_revision();
    mesh_nodedb_heard(0x1111u, 2001, -79, 6.1f, 1);
    CHECK(mesh_nodedb_revision() == link_rev, "tiny link changes should not redraw the list");
    CHECK(mesh_nodedb_set_position(0x1111u, 394788900, -64487400, false, 0),
          "position update accepted");
    CHECK(mesh_nodedb_revision() != link_rev, "position must wake the open detail");
    const uint32_t user_rev = mesh_nodedb_revision();
    CHECK(mesh_nodedb_set_user(0x1111u, "Nodo", "ND", 0), "User update accepted");
    CHECK(mesh_nodedb_revision() != user_rev, "new name wakes the open detail");
    const uint32_t hw_rev = mesh_nodedb_revision();
    CHECK(mesh_nodedb_set_user(0x1111u, "", "", 42), "hardware update accepted");
    CHECK(mesh_nodedb_revision() != hw_rev, "hardware-only update wakes the open detail");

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

/* The card. A reboot is format-then-parse, exactly as it is for the config. */
static void test_round_trip(void)
{
    printf("nodedb: the list survives a reboot\n");
    mesh_nodedb_clear();

    const uint32_t now = 100u * 24u * 3600u;
    mesh_node_t *a = mesh_nodedb_heard(0x5A111D02u, now - 60, -71, 8.5f, 2);
    snprintf(a->long_name, sizeof a->long_name, "%s", "AGILA \xF0\x9F\x9A\x90");
    a->has_pos = true; a->lat = 404168000; a->lon = -37038000;
    a->has_battery = true; a->battery_pct = 62;
    mesh_nodedb_set_favourite(0x5A111D02u, true);

    mesh_nodedb_heard(0x7C3D19AFu, now - 120, -96, 4.8f, -1);

    char text[4096];
    const size_t n = mesh_nodedb_format(text, sizeof text);
    CHECK(n > 0, "format produced nothing");

    int bad = -1;
    CHECK(mesh_nodedb_parse(text, &bad) == 2, "expected 2 nodes back");
    CHECK(bad == 0, "%d lines of our own output did not parse", bad);

    mesh_node_t *b = mesh_nodedb_find(0x5A111D02u);
    CHECK(b != NULL, "the node was lost");
    /* The emoji in the name is the case that would break a naive tokeniser --
     * real Spanish node names carry them, and the name is last on the line for
     * exactly that reason. */
    CHECK(strcmp(b->long_name, "AGILA \xF0\x9F\x9A\x90") == 0,
          "the name with emoji did not survive: \"%s\"", b->long_name);
    CHECK(b->favourite, "the favourite flag was lost");
    CHECK(b->hops == 2 && b->rssi_dbm == -71, "link fields lost");
    CHECK(b->has_pos && b->lat == 404168000 && b->lon == -37038000, "position lost");
    CHECK(b->has_battery && b->battery_pct == 62, "battery lost");
    CHECK(mesh_nodedb_at(0)->num == 0x5A111D02u,
          "the favourite did not lead after loading");

    /* Unknown hops has to survive the file too, or every old node reloads as a
     * direct neighbour. */
    mesh_node_t *c = mesh_nodedb_find(0x7C3D19AFu);
    CHECK(c->hops == -1, "unknown hops came back as %d", c->hops);
    CHECK(c->long_name[0] == '\0' || c->long_name[0] == '!',
          "a node with no name should not invent one");
}

/* A file is a packet somebody could have edited. */
/* Both names come back as they went in, and a node that never introduced
 * itself comes back nameless -- not named after its own number, which made it
 * look introduced and stopped every later NodeInfo request for it. */
static void test_names_persist(void)
{
    printf("nodedb: long, short and missing names survive a reboot\n");
    mesh_nodedb_clear();
    const uint32_t now = 100u * 24u * 3600u;
    mesh_nodedb_heard(0x11111111u, now, -70, 5.0f, 1);
    mesh_nodedb_set_user(0x11111111u, "Ladvan T-Deck", "LDVN", 50);
    mesh_nodedb_heard(0x22222222u, now, -70, 5.0f, 1);
    mesh_nodedb_set_user(0x22222222u, "", "\xF0\x9F\xA6\x89", 0);
    mesh_nodedb_heard(0x33333333u, now, -70, 5.0f, 1);

    char text[4096];
    CHECK(mesh_nodedb_format(text, sizeof text) > 0, "formatted");
    int bad = -1;
    CHECK(mesh_nodedb_parse(text, &bad) == 3 && bad == 0, "parsed back");

    const mesh_node_t *a = mesh_nodedb_find(0x11111111u);
    CHECK(a && !strcmp(a->long_name, "Ladvan T-Deck") && !strcmp(a->short_name, "LDVN"),
          "long+short came back as \"%s\"/\"%s\"", a ? a->long_name : "?", a ? a->short_name : "?");
    const mesh_node_t *b = mesh_nodedb_find(0x22222222u);
    CHECK(b && b->long_name[0] == '\0' && !strcmp(b->short_name, "\xF0\x9F\xA6\x89"),
          "short-only came back as \"%s\"/\"%s\"", b ? b->long_name : "?", b ? b->short_name : "?");
    const mesh_node_t *c = mesh_nodedb_find(0x33333333u);
    CHECK(c && c->long_name[0] == '\0' && c->short_name[0] == '\0',
          "nameless came back named \"%s\"", c ? c->long_name : "?");
}

static void test_parse_hostile(void)
{
    printf("nodedb: a hand-edited file loads what it can\n");

    const char *text =
        "# a comment\n"
        "\n"
        "0000abcd 5000 2 -80 0 0 0 0 Bien\n"
        "this line is nonsense\n"
        "00000000 5000 1 -80 0 0 0 0 NodeZero\n"     /* 0 is not a node */
        "ffffffff 5000 1 -80 0 0 0 0 Broadcast\n"    /* nor is broadcast */
        "0000dcba 5000 99 -80 0 0 0 0 TooManyHops\n";

    int bad = -1;
    const int loaded = mesh_nodedb_parse(text, &bad);
    CHECK(loaded == 2, "loaded %d, expected 2 usable nodes", loaded);
    CHECK(bad == 3, "expected 3 rejected lines, got %d", bad);
    CHECK(mesh_nodedb_find(0xABCDu) != NULL, "the good line was lost");
    CHECK(mesh_nodedb_find(0) == NULL, "node 0 got in from the file");
    CHECK(mesh_nodedb_find(0xFFFFFFFFu) == NULL, "broadcast got in from the file");
    /* The same clamp as the air path: a file must not be trusted more than a
     * packet. */
    CHECK(mesh_nodedb_find(0xDCBAu)->hops == MESH_HOP_MAX,
          "99 hops from a file was not clamped");

    CHECK(mesh_nodedb_parse("", &bad) == 0, "an empty file should load nothing");
    CHECK(mesh_nodedb_parse(NULL, &bad) == 0, "NULL");
}

static void test_format_never_truncates(void)
{
    printf("nodedb: a small buffer yields nothing, not half a list\n");
    mesh_nodedb_clear();
    for (uint32_t i = 0; i < 20; i++) {
        mesh_node_t *n = mesh_nodedb_heard(0x1000u + i, 5000 + i, -90, 1.0f, 1);
        snprintf(n->long_name, sizeof n->long_name, "Nodo numero %u largo", i);
    }
    char small[200];
    CHECK(mesh_nodedb_format(small, sizeof small) == 0,
          "a truncated list must return 0 — a half-written last line loads as a "
          "node with somebody else's name");
}

/* Public keys. The interesting case is the second, different key for a number
 * we already know: the innocent explanation and the alarming one are the same
 * bytes, so it is refused rather than taken. */
static void test_pkc_keys(void)
{
    printf("public keys:\n");
    mesh_nodedb_clear();
    uint8_t k1[32], k2[32], zero[32] = {0};
    for (int i = 0; i < 32; i++) { k1[i] = (uint8_t)(i + 1); k2[i] = (uint8_t)(0xF0 + i); }

    CHECK(!mesh_nodedb_set_pkc(0xAABBCCDD, k1), "a node we have never heard has no key to set");
    CHECK(!mesh_nodedb_has_pkc(0xAABBCCDD), "and reports none");

    mesh_nodedb_heard(0xAABBCCDD, 1000, -70, 0.0f, 2);
    CHECK(!mesh_nodedb_has_pkc(0xAABBCCDD), "a node heard but not introduced has no key");
    CHECK(!mesh_nodedb_set_pkc(0xAABBCCDD, zero), "an all-zero key is refused");
    CHECK(!mesh_nodedb_has_pkc(0xAABBCCDD), "and did not take");

    const uint32_t key_rev = mesh_nodedb_revision();
    CHECK(mesh_nodedb_set_pkc(0xAABBCCDD, k1), "a real key is stored");
    CHECK(mesh_nodedb_has_pkc(0xAABBCCDD), "and reported");
    CHECK(mesh_nodedb_revision() != key_rev, "new key wakes the node detail");
    const uint32_t same_key_rev = mesh_nodedb_revision();
    CHECK(mesh_nodedb_set_pkc(0xAABBCCDD, k1), "the same key again is fine — NodeInfo repeats");
    CHECK(mesh_nodedb_revision() == same_key_rev, "repeated key does not redraw the detail");

    /* The one that matters. */
    CHECK(!mesh_nodedb_set_pkc(0xAABBCCDD, k2), "a DIFFERENT key for the same node is refused");
    const mesh_node_t *e = mesh_nodedb_find(0xAABBCCDD);
    CHECK(e && memcmp(e->pkc_public, k1, 32) == 0, "and the original key is untouched");
}

/* The key has to survive the card, or every reboot silently downgrades every
 * direct message to channel encryption with nothing on screen changing. */
static void test_pkc_persists(void)
{
    printf("keys on the card:\n");
    mesh_nodedb_clear();
    uint8_t k[32];
    for (int i = 0; i < 32; i++) k[i] = (uint8_t)(0x10 + i);

    mesh_nodedb_heard(0x5a111d02, 1000, -71, 0.0f, 2);
    mesh_nodedb_set_pkc(0x5a111d02, k);
    mesh_nodedb_heard(0x7c3d19af, 2000, -96, 0.0f, 1);   /* no key */

    static char text[8192];
    CHECK(mesh_nodedb_format(text, sizeof text) > 0, "formatted");

    int bad = 0;
    CHECK(mesh_nodedb_parse(text, &bad) == 2, "both nodes came back");
    CHECK(bad == 0, "nothing rejected");

    const mesh_node_t *a = mesh_nodedb_find(0x5a111d02);
    CHECK(a && a->has_pkc, "the key survived");
    CHECK(a && memcmp(a->pkc_public, k, 32) == 0, "byte for byte");
    const mesh_node_t *b = mesh_nodedb_find(0x7c3d19af);
    CHECK(b && !b->has_pkc, "a node without one does not gain one");

    /* A file written before the key column existed. The name sat where the key
     * now sits, so it must not be mistaken for one. */
    const char *old_format =
        "5a111d02 1000 2 -71 0 0 0 0 AGILA\n"
        "7c3d19af 2000 1 -96 0 0 0 0 LoRD\n";
    CHECK(mesh_nodedb_parse(old_format, &bad) == 2, "an older file still loads");
    CHECK(bad == 0, "without complaint");
    a = mesh_nodedb_find(0x5a111d02);
    CHECK(a && !a->has_pkc, "and yields no key");
    char nm[64];
    CHECK(a && strcmp(mesh_nodedb_name(a, nm, sizeof nm), "AGILA") == 0,
          "with the name still the name, not a mangled key");
}

static void test_chat_retention(void)
{
    const uint32_t now = 1790000000u;
    mesh_nodedb_clear();
    mesh_nodedb_heard(0xA1, now - 40u * 86400u, -90, 1, 1);
    mesh_nodedb_heard(0xA2, now - 40u * 86400u, -90, 1, 1);
    CHECK(mesh_nodedb_set_chat(0xA1, true), "save direct chat independently of messages");
    const uint32_t rev = mesh_nodedb_revision();
    CHECK(mesh_nodedb_prune(now, MESH_NODE_STALE_S) == 1, "only stranger expires");
    CHECK(mesh_nodedb_find(0xA1) && !mesh_nodedb_find(0xA2), "chat survives silence");
    CHECK(mesh_nodedb_revision() != rev, "maintenance wakes the live list");
    CHECK(mesh_nodedb_set_chat(0xA1, false), "explicit deletion releases protection");
    CHECK(mesh_nodedb_prune(now, MESH_NODE_STALE_S) == 1, "deleted chat may expire");
    CHECK(!mesh_nodedb_set_chat(0, true) && !mesh_nodedb_set_chat(UINT32_MAX, true),
          "invalid peer numbers cannot become chats");

    /* Known file bytes, independent of the writer, including a pre-marker row. */
    CHECK(mesh_nodedb_parse("000000a1 1000 1 -90 0 0 0 0 - @R0 @H43 @S414e41 @C1 Ana\n"
                           "000000a2 1000 1 -90 0 0 0 0 - @R0 Bea\n", NULL) == 2,
          "new chat marker and legacy node file both load");
    CHECK(mesh_nodedb_find(0xA1)->has_chat && !mesh_nodedb_find(0xA2)->has_chat,
          "legacy nodes do not invent chats");
    char file[1024];
    CHECK(mesh_nodedb_format(file, sizeof file) > 0 &&
          strstr(file, "@S414e41 @C1 @U-1 Ana\n") && strstr(file, "@C0 @U-1 Bea\n"),
          "writer saves the independent chat marker");

    mesh_nodedb_clear();
    for (uint32_t i = 1; i <= MESH_NODES_MAX; i++) {
        mesh_nodedb_heard(i, i, -90, 1, 1);
        if (i & 1) mesh_nodedb_set_chat(i, true);
        else mesh_nodedb_set_favourite(i, true);
    }
    CHECK(!mesh_nodedb_heard(0xFFFFFFFE, now, -70, 1, 1), "mixed protected full table refuses new peer");
    CHECK(!mesh_nodedb_set_user(0xFFFFFFFE, "New", "NEW", 43), "setters also respect protected capacity");
    CHECK(mesh_nodedb_prune(now, 1) == 0, "neither protection expires");
    mesh_nodedb_set_chat(3, false);
    CHECK(mesh_nodedb_heard(0xFFFFFFFE, now, -70, 1, 1) && !mesh_nodedb_find(3) &&
          mesh_nodedb_find(1) && mesh_nodedb_find(2), "evict only the released chat");
}

static void test_messageability(void)
{
    mesh_nodedb_clear();
    CHECK(mesh_nodedb_messageable(0x1234), "unknown capability permits messages");
    mesh_nodedb_set_user(0x1234, "@U1 Literal name", "N", 0);
    mesh_nodedb_set_messageable(0x1234, true, true);
    CHECK(!mesh_nodedb_messageable(0x1234), "explicit refusal blocks messages");
    static char stored[MESH_NODEDB_TEXT_MAX];
    CHECK(mesh_nodedb_format(stored, sizeof stored), "capability serializes");
    int bad = 0;
    CHECK(mesh_nodedb_parse(stored, &bad) == 1 && !bad && !mesh_nodedb_messageable(0x1234) &&
          !strcmp(mesh_nodedb_find(0x1234)->long_name, "@U1 Literal name"), "refusal and literal name survive restart");
    mesh_nodedb_set_messageable(0x1234, true, false);
    CHECK(mesh_nodedb_messageable(0x1234), "explicit acceptance re-enables messages");
    mesh_nodedb_format(stored, sizeof stored); mesh_nodedb_parse(stored, &bad);
    CHECK(mesh_nodedb_find(0x1234)->has_is_unmessagable && mesh_nodedb_messageable(0x1234), "explicit false persists");
    const char *old = "00001234 1 0 -80 0 0 0 0 - @R0 @C0 @U1 Literal name\n";
    mesh_nodedb_parse(old, &bad);
    CHECK(!bad && mesh_nodedb_messageable(0x1234) && !strcmp(mesh_nodedb_find(0x1234)->long_name, "@U1 Literal name"),
          "files without capability header retain token-like human names");
}

int main(void)
{
    mesh_nodedb_clear();
    mesh_device_metrics_t metrics = {
        .has_battery = true, .battery_level = 101,
        .has_voltage = true, .voltage = 4.2f,
        .has_channel_utilization = true, .channel_utilization = 12.5f,
        .has_air_util_tx = true, .air_util_tx = 0.75f,
        .has_uptime = true, .uptime_seconds = 86400,
    };
    CHECK(mesh_nodedb_set_metrics(0xAA, &metrics), "device metrics stored");
    mesh_node_t *metric_node = mesh_nodedb_find(0xAA);
    CHECK(metric_node && metric_node->battery_pct == 101 &&
          metric_node->has_voltage && metric_node->has_channel_utilization &&
          metric_node->has_air_util_tx && metric_node->air_util_tx == 0.75f,
          "telemetry fields missing");
    CHECK(metric_node->has_uptime && metric_node->uptime_seconds == 86400, "received uptime stored");
    mesh_power_metrics_t power = {.has_current = true, .current_ma = 300};
    CHECK(mesh_nodedb_set_power(0xAA, &power) && metric_node->has_current && metric_node->current_ma == 300,
          "power current stored independently");
    power.current_ma = NAN;
    mesh_nodedb_set_power(0xAA, &power);
    CHECK(metric_node->current_ma == 300 && metric_node->voltage == 4.2f, "invalid current and absent voltage preserve readings");
    mesh_environment_metrics_t env = {
        .has_temperature = true, .temperature = 21.5f,
        .has_relative_humidity = true, .relative_humidity = 140.0f,   /* broken */
        .has_barometric_pressure = true, .barometric_pressure = 1013.25f,
    };
    CHECK(mesh_nodedb_set_environment(0xAA, &env, 1790000000u), "environment stored");
    CHECK(metric_node->has_temperature && metric_node->temperature_c == 21.5f &&
          !metric_node->has_relative_humidity &&
          metric_node->has_barometric_pressure &&
          metric_node->barometric_pressure_hpa == 1013.25f &&
          metric_node->env_heard_s == 1790000000u,
          "an impossible humidity is dropped, the rest of the reading kept");
    const mesh_environment_metrics_t junk = {.has_temperature = true, .temperature = NAN};
    CHECK(!mesh_nodedb_set_environment(0xAA, &junk, 1790000600u) &&
          metric_node->temperature_c == 21.5f && metric_node->env_heard_s == 1790000000u,
          "a reading with nothing usable changes nothing");
    CHECK(!mesh_nodedb_set_environment(0xBB, &junk, 1790000600u) &&
          !mesh_nodedb_find(0xBB), "and does not invent a node");
    CHECK(mesh_nodedb_set_role(0xAA, 1), "peer role stored");
    CHECK(mesh_nodedb_set_user(0xAA, "", "", 43), "peer hardware stored");
    char role_file[512];
    CHECK(mesh_nodedb_format(role_file, sizeof role_file) > 0, "role serialized");
    int role_bad = 0;
    CHECK(mesh_nodedb_parse(role_file, &role_bad) == 1 && !role_bad,
          "role file reloads");
    metric_node = mesh_nodedb_find(0xAA);
    CHECK(metric_node && metric_node->has_role && metric_node->role == 1,
          "CLIENT_MUTE role survives reboot");
    CHECK(metric_node && strcmp(metric_node->hw_model, "43") == 0,
          "hardware ID survives reboot");

    /* Statuses: set, cleared by an empty one, persisted in their own file and
     * reattached only to nodes that are still in the table. */
    CHECK(mesh_nodedb_set_status(0xAA, "En refugio Góriz", 1790001000u), "status stored");
    CHECK(!mesh_nodedb_set_status(0xCC, "x", 1790001000u) && !mesh_nodedb_find(0xCC),
          "a status does not invent a node");
    char st_file[512];
    CHECK(mesh_nodedb_status_format(st_file, sizeof st_file) > 0, "statuses serialize");
    CHECK(strstr(st_file, "000000aa 1790001000 En refugio Góriz\n") != NULL,
          "status line: %s", st_file);
    CHECK(mesh_nodedb_format(role_file, sizeof role_file) > 0 &&
          mesh_nodedb_parse(role_file, NULL) == 1, "node file reloads");
    CHECK(mesh_nodedb_find(0xAA)->status[0] == '\0', "node file alone carries no status");
    CHECK(mesh_nodedb_status_parse(st_file) == 1, "status file reloads");
    metric_node = mesh_nodedb_find(0xAA);
    CHECK(strcmp(metric_node->status, "En refugio Góriz") == 0 &&
          metric_node->status_s == 1790001000u, "status survives reboot");
    CHECK(mesh_nodedb_status_parse("000000bb 1 orphan\n# c\n\ngarbage\n") == 0,
          "an orphan or garbage line is dropped");
    CHECK(mesh_nodedb_set_status(0xAA, "", 1790002000u) &&
          metric_node->status[0] == '\0' && metric_node->status_s == 0,
          "an empty status clears it");
    CHECK(mesh_nodedb_status_format(st_file, sizeof st_file) > 0 &&
          strchr(st_file, '\n') == st_file + strlen(st_file) - 1,
          "a cleared status is not written");
    /* Full-capacity persistence, with the largest names and public keys, not
     * just 2048 tiny entries. Uses the same budget as the production SD store. */
    CHECK(MESH_NODES_MAX == 2048, "requested node capacity");
    mesh_nodedb_clear();
    for (uint32_t i = 1; i <= MESH_NODES_MAX; i++) {
        mesh_node_t *n = mesh_nodedb_heard(i, UINT32_MAX - i, -32768, 0, 7);
        CHECK(n != NULL, "all 2048 nodes fit");
        if (!n) continue;
        memset(n->long_name, 'N', sizeof n->long_name - 1);
        n->long_name[sizeof n->long_name - 1] = 0;
        memcpy(n->short_name, "ABCD", 5);
        n->has_role = true; n->role = 255;
        n->has_chat = true;
        n->has_pos = true; n->lat = -900000000; n->lon = -1800000000;
        n->has_battery = true; n->battery_pct = 100;
        snprintf(n->hw_model, sizeof n->hw_model, "%u", UINT32_MAX);
        n->has_pkc = true; memset(n->pkc_public, 0xff, sizeof n->pkc_public);
        mesh_nodedb_set_favourite(i, true);
    }
    static char full[MESH_NODEDB_TEXT_MAX];
    CHECK(mesh_nodedb_format(full, sizeof full) > 0, "full database serializes");
    for (uint32_t i = 1; i <= MESH_NODES_MAX; i++) {
        char longest[MESH_STATUS_MAX];
        memset(longest, 'S', sizeof longest - 1);
        longest[sizeof longest - 1] = 0;
        mesh_nodedb_set_status(i, longest, UINT32_MAX);
    }
    static char full_status[MESH_NODEDB_TEXT_MAX];
    CHECK(mesh_nodedb_status_format(full_status, sizeof full_status) > 0,
          "2048 longest statuses fit the store's buffer");
    int bad_full = 0;
    CHECK(mesh_nodedb_parse(full, &bad_full) == MESH_NODES_MAX && !bad_full, "all 2048 reload");
    CHECK(mesh_nodedb_find(MESH_NODES_MAX) && mesh_nodedb_find(MESH_NODES_MAX)->has_chat &&
          !strcmp(mesh_nodedb_find(MESH_NODES_MAX)->short_name, "ABCD"), "last chat and short name survive");
    CHECK(mesh_nodedb_find(MESH_NODES_MAX) && mesh_nodedb_find(MESH_NODES_MAX)->has_pkc, "last key survives");
    CHECK(mesh_nodedb_find(MESH_NODES_MAX) &&
          strcmp(mesh_nodedb_find(MESH_NODES_MAX)->hw_model, "4294967295") == 0,
          "last hardware ID survives full-capacity reload");
    printf("mesh_nodedb: who is out there\n");
    test_messageability();
    test_hw_models();
    test_hearing();
    test_pkc_keys();
    test_pkc_persists();
    test_unknown_hops();
    test_order();
    test_favourites();
    test_full();
    test_chat_retention();
    test_prune();
    test_prune_keeps_favourites();
    test_prune_backwards_clock();
    test_round_trip();
    test_names_persist();
    test_parse_hostile();
    test_format_never_truncates();
    test_name();

    if (fails) { printf("mesh_nodedb: %d FAILED\n", fails); return 1; }
    printf("mesh_nodedb: all checks passed\n");
    return 0;
}
