/*
 * Waypoints: the codec against hand-computed bytes, and the store's rules.
 *
 * The expected wire bytes below were computed independently of mesh_proto.c
 * (struct.pack and a textbook varint), so a field number we got wrong cannot
 * round-trip through our own writer and look fine. The two that matter most
 * are the ones where Waypoint differs from Position: latitude is field 2, not
 * 1, and both coordinates are `optional` -- (0,0) is written when it is set.
 *
 * The store is tested through the rules Android and iOS agree on, with a
 * negative control for each: the lock that must be checked against what is
 * STORED (or a replayed id unlocks and takes over a pin), the tombstone that
 * stops a rebroadcast resurrecting a delete, and the clock that goes backwards
 * and must prune nothing.
 */
#include <stdio.h>
#include <string.h>

#include "mesh_proto.h"
#include "mesh_waypoints.h"

static int fails;

#define CHECK(cond, ...)                                  \
    do {                                                  \
        if (!(cond)) {                                    \
            printf("  FAIL %s:%d: ", __FILE__, __LINE__); \
            printf(__VA_ARGS__);                          \
            printf("\n");                                 \
            fails++;                                      \
        }                                                 \
    } while (0)

#define NOW   1800000000u   /* a real clock */
#define ME    0x00c0ffeeu
#define OWL   0xa1b2c3d4u
#define OTHER 0x5a111d02u

/* id 0x1234, 40.4168 N, 3.7038 W, expire 1800000000, "Refugio", icon U+1F3D4 */
static const uint8_t WIRE_A[] = {0x08, 0xB4, 0x24, 0x15, 0x40, 0x1D, 0x17, 0x18, 0x1D, 0x50, 0xD8, 0xCA, 0xFD,
    0x20, 0x80, 0xA4, 0xA7, 0xDA, 0x06, 0x32, 0x07, 0x52, 0x65, 0x66, 0x75, 0x67, 0x69, 0x6F, 0x45, 0xD4,
    0xF3, 0x01, 0x00};

/* id 300, (0,0) SET, expire INT32_MAX, locked_to OWL, "Hut", "Water" */
static const uint8_t WIRE_B[] = {0x08, 0xAC, 0x02, 0x15, 0x00, 0x00, 0x00, 0x00, 0x1D, 0x00, 0x00, 0x00, 0x00,
    0x20, 0xFF, 0xFF, 0xFF, 0xFF, 0x07, 0x28, 0xD4, 0x87, 0xCB, 0x8D, 0x0A, 0x32, 0x03, 0x48, 0x75, 0x74,
    0x3A, 0x05, 0x57, 0x61, 0x74, 0x65, 0x72};

static void test_codec_decode(void)
{
    printf("waypoint: decode against hand-computed bytes\n");
    mesh_waypoint_t w;
    CHECK(mesh_waypoint_decode(WIRE_A, sizeof WIRE_A, &w), "A did not decode");
    CHECK(w.id == 0x1234, "id %u", (unsigned)w.id);
    CHECK(w.has_lat && w.has_lon, "coordinates missing");
    CHECK(w.latitude_i == 404168000 && w.longitude_i == -37038000, "position %d,%d", (int)w.latitude_i,
        (int)w.longitude_i);
    CHECK(w.expire == 1800000000u, "expire %u", (unsigned)w.expire);
    CHECK(w.locked_to == 0, "an absent locked_to is open");
    CHECK(strcmp(w.name, "Refugio") == 0, "name \"%s\"", w.name);
    CHECK(w.description[0] == '\0', "description should be empty");
    CHECK(w.icon == 0x1F3D4u, "icon %x", (unsigned)w.icon);

    CHECK(mesh_waypoint_decode(WIRE_B, sizeof WIRE_B, &w), "B did not decode");
    CHECK(w.id == 300, "id %u", (unsigned)w.id);
    /* THE OPTIONAL PAIR: present and zero is a place, not an absence. */
    CHECK(w.has_lat && w.has_lon && w.latitude_i == 0 && w.longitude_i == 0,
        "(0,0) was written and must read back as set");
    CHECK(w.expire == MESH_WP_EXPIRE_NEVER, "Android's never");
    CHECK(w.locked_to == OWL, "locked_to %08x", (unsigned)w.locked_to);
    CHECK(strcmp(w.name, "Hut") == 0 && strcmp(w.description, "Water") == 0, "strings");
}

static void test_codec_encode_matches(void)
{
    printf("waypoint: encode is byte-identical to the hand-computed layout\n");
    mesh_waypoint_t w;
    memset(&w, 0, sizeof w);
    w.id = 0x1234;
    w.has_lat = w.has_lon = true;
    w.latitude_i = 404168000;
    w.longitude_i = -37038000;
    w.expire = 1800000000u;
    w.icon = 0x1F3D4u;
    snprintf(w.name, sizeof w.name, "Refugio");
    uint8_t out[128];
    size_t n = mesh_waypoint_encode(&w, out, sizeof out);
    CHECK(n == sizeof WIRE_A && memcmp(out, WIRE_A, n) == 0, "A differs (%zu bytes)", n);

    memset(&w, 0, sizeof w);
    w.id = 300;
    w.has_lat = w.has_lon = true;      /* (0,0), and it is written */
    w.expire = MESH_WP_EXPIRE_NEVER;
    w.locked_to = OWL;
    snprintf(w.name, sizeof w.name, "Hut");
    snprintf(w.description, sizeof w.description, "Water");
    n = mesh_waypoint_encode(&w, out, sizeof out);
    CHECK(n == sizeof WIRE_B && memcmp(out, WIRE_B, n) == 0, "B differs (%zu bytes)", n);

    w.has_lon = false;
    CHECK(mesh_waypoint_encode(&w, out, sizeof out) == 0,
        "half a position is not a place and must not be sent");
    w.has_lon = true;
    CHECK(mesh_waypoint_encode(&w, out, 8) == 0, "a short buffer must fail, not truncate");
}

static void test_codec_hostile(void)
{
    printf("waypoint: strangers' bytes\n");
    mesh_waypoint_t w;

    /* Every truncation of a valid packet is either rejected or a valid subset --
     * never a crash and never a string without its terminator. */
    for (size_t cut = 0; cut < sizeof WIRE_A; cut++) {
        const bool ok = mesh_waypoint_decode(WIRE_A, cut, &w);
        CHECK(w.name[sizeof w.name - 1] == '\0' && w.description[sizeof w.description - 1] == '\0',
            "cut %zu left an unterminated string", cut);
        if (!ok) {
            CHECK(w.id == 0 && !w.has_lat, "cut %zu: a failed decode must not leak", cut);
        }
    }

    /* id that does not fit 32 bits: field 1 as a 5-byte varint of 2^32. */
    static const uint8_t big[] = {0x08, 0x80, 0x80, 0x80, 0x80, 0x10};
    CHECK(!mesh_waypoint_decode(big, sizeof big, &w), "a 33-bit id must be refused");

    /* Name longer than 30 bytes, ending mid-emoji at the cut: never a split sequence.
     * 29 x 'a' then U+1F3D4 (4 bytes) -> 33 bytes, the cut lands inside the emoji. */
    uint8_t nm[64];
    size_t k = 0;
    nm[k++] = 0x32;
    nm[k++] = 33;
    for (int i = 0; i < 29; i++) {
        nm[k++] = 'a';
    }
    nm[k++] = 0xF0;
    nm[k++] = 0x9F;
    nm[k++] = 0x8F;
    nm[k++] = 0x94;
    CHECK(mesh_waypoint_decode(nm, k, &w), "long name");
    CHECK(strlen(w.name) == 29, "the emoji must be dropped whole, got %zu bytes", strlen(w.name));

    /* A newline in a name would split the store's line. */
    static const uint8_t nl[] = {0x32, 0x05, 'a', '\n', 'b', '\t', 'c'};
    CHECK(mesh_waypoint_decode(nl, sizeof nl, &w) && strcmp(w.name, "a b c") == 0,
        "control characters should become spaces, got \"%s\"", w.name);

    /* Unknown fields are skipped: a newer Waypoint adding one must not break us. */
    static const uint8_t extra[] = {0x08, 0x07, 0x70, 0x2A, 0x15, 1, 0, 0, 0, 0x1D, 2, 0, 0, 0};
    CHECK(mesh_waypoint_decode(extra, sizeof extra, &w) && w.id == 7 && w.latitude_i == 1,
        "an unknown field (14) should be skipped");
}

/* ------------------------------------------------------------------ store -- */

static mesh_waypoint_t wp(
    uint32_t id, int32_t lat, int32_t lon, uint32_t expire, uint32_t locked, const char *name)
{
    mesh_waypoint_t w;
    memset(&w, 0, sizeof w);
    w.id = id;
    w.has_lat = w.has_lon = true;
    w.latitude_i = lat;
    w.longitude_i = lon;
    w.expire = expire;
    w.locked_to = locked;
    snprintf(w.name, sizeof w.name, "%s", name);
    return w;
}

static void test_receive_basics(void)
{
    printf("waypoints: new, updated, identical, invalid\n");
    mesh_wps_clear();
    mesh_waypoint_t a = wp(1000, 404168000, -37038000, NOW + 3600, 0, "Refugio");

    CHECK(mesh_wps_receive(&a, OWL, ME, 0, NOW) == MESH_WP_RX_NEW, "first is NEW");
    CHECK(mesh_wps_count() == 1, "count");
    const mesh_wp_t *s = mesh_wps_find(1000);
    CHECK(s && s->from == OWL && s->unseen && s->tx == MESH_WP_TX_NONE, "stored as theirs, unseen");

    CHECK(mesh_wps_receive(&a, OWL, ME, 0, NOW + 5) == MESH_WP_RX_IGNORED,
        "the identical packet again is IGNORED, so it cannot re-notify");

    mesh_wps_mark_seen(1000);
    a.latitude_i += 1000;
    CHECK(mesh_wps_receive(&a, OWL, ME, 0, NOW + 9) == MESH_WP_RX_UPDATED, "a moved pin is UPDATED");
    CHECK(mesh_wps_find(1000)->unseen, "and it is unseen again");
    CHECK(mesh_wps_count() == 1, "same id, one entry");

    mesh_waypoint_t bad = a;
    bad.id = 0;
    CHECK(mesh_wps_receive(&bad, OWL, ME, 0, NOW) == MESH_WP_RX_INVALID, "no id");
    bad = a;
    bad.id = 5;
    bad.has_lon = false;
    CHECK(mesh_wps_receive(&bad, OWL, ME, 0, NOW) == MESH_WP_RX_INVALID, "no longitude");
    bad = a;
    bad.id = 5;
    bad.latitude_i = 910000000;
    CHECK(mesh_wps_receive(&bad, OWL, ME, 0, NOW) == MESH_WP_RX_INVALID, "latitude off the planet");
    bad = a;
    bad.id = 5;
    bad.has_lat = bad.has_lon = true;
    bad.latitude_i = 0;
    bad.longitude_i = 0;
    CHECK(mesh_wps_receive(&bad, OWL, ME, 0, NOW) == MESH_WP_RX_NEW,
        "null island is a place when it is explicitly sent");
    CHECK(mesh_wps_receive(&a, ME, ME, 0, NOW) == MESH_WP_RX_IGNORED,
        "our own packet, repeated back, is not stored again");
}

static void test_newest_and_order(void)
{
    printf("waypoints: order is recency, decided on change\n");
    mesh_wps_clear();
    mesh_waypoint_t a = wp(1, 100, 100, 0, 0, "A"), b = wp(2, 200, 200, 0, 0, "B"),
                    c = wp(3, 300, 300, 0, 0, "C");
    mesh_wps_receive(&a, OWL, ME, 0, NOW);
    mesh_wps_receive(&b, OWL, ME, 0, NOW);
    mesh_wps_receive(&c, OWL, ME, 0, NOW);
    CHECK(mesh_wps_at(0)->id == 3 && mesh_wps_at(2)->id == 1, "newest first");
    a.longitude_i = 101;
    mesh_wps_receive(&a, OWL, ME, 0, NOW + 1);
    CHECK(mesh_wps_at(0)->id == 1 && mesh_wps_at(1)->id == 3, "an update moves to the front");
    const uint32_t rev = mesh_wps_revision();
    mesh_wps_receive(&a, OWL, ME, 0, NOW + 2);   /* identical */
    CHECK(mesh_wps_revision() == rev, "an ignored packet must not make a list rebuild");
}

static void test_expiry(void)
{
    printf("waypoints: expire\n");
    mesh_wps_clear();
    mesh_waypoint_t a = wp(1, 100, 100, NOW + 100, 0, "soon"), n0 = wp(2, 100, 100, 0, 0, "zero"),
                    nmax = wp(3, 100, 100, MESH_WP_EXPIRE_NEVER, 0, "android never"),
                    past = wp(4, 100, 100, NOW - 50, 0, "already gone");
    CHECK(mesh_wps_receive(&a, OWL, ME, 0, NOW) == MESH_WP_RX_NEW, "future expiry");
    CHECK(mesh_wps_receive(&n0, OWL, ME, 0, NOW) == MESH_WP_RX_NEW, "0 never expires");
    CHECK(mesh_wps_receive(&nmax, OWL, ME, 0, NOW) == MESH_WP_RX_NEW, "INT32_MAX never expires");
    CHECK(mesh_wps_find(3)->expire_s == 0, "and is stored as never");
    CHECK(mesh_wps_receive(&past, OWL, ME, 0, NOW) == MESH_WP_RX_IGNORED,
        "a new waypoint that is already expired is not shown");
    CHECK(mesh_wps_active_count(NOW) == 3, "three active");
    CHECK(mesh_wps_active_count(NOW + 101) == 2, "the timed one lapses");
    CHECK(mesh_wps_prune(NOW + 101) == 1 && mesh_wps_count() == 2, "prune removes it");
}

static void test_delete_for_everyone(void)
{
    printf("waypoints: expire = 1 is a delete, and a straggler cannot undo it\n");
    mesh_wps_clear();
    mesh_waypoint_t a = wp(9, 100, 100, NOW + 86400, 0, "Cache");
    mesh_wps_receive(&a, OWL, ME, 0, NOW);
    mesh_waypoint_t del = a;
    del.expire = 1;
    CHECK(mesh_wps_receive(&del, OWL, ME, 0, NOW + 10) == MESH_WP_RX_DELETED, "retracted");
    CHECK(mesh_wps_count() == 0, "gone");
    /* NEGATIVE CONTROL: the copy of the earlier version arrives late. */
    CHECK(mesh_wps_receive(&a, OWL, ME, 0, NOW + 20) == MESH_WP_RX_IGNORED,
        "a late copy of the retracted version must not bring it back");
    CHECK(mesh_wps_count() == 0, "still gone");
    CHECK(mesh_wps_receive(&del, OWL, ME, 0, NOW + 30) == MESH_WP_RX_IGNORED,
        "retracting what we do not hold is not an event");

    /* A retraction needs no clock. */
    mesh_wps_clear();
    mesh_wps_receive(&a, OWL, ME, 0, 0);
    CHECK(mesh_wps_count() == 1, "stored without a clock");
    CHECK(mesh_wps_receive(&del, OWL, ME, 0, 0) == MESH_WP_RX_DELETED, "expire = 1 works with no clock");
}

/* THE ONE THAT MATTERS. */
static void test_lock_is_checked_twice(void)
{
    printf("waypoints: locked_to, against the packet AND against what is stored\n");
    mesh_wps_clear();
    mesh_waypoint_t locked = wp(77, 100, 100, 0, OWL, "Owl's hide");
    CHECK(mesh_wps_receive(&locked, OWL, ME, 0, NOW) == MESH_WP_RX_NEW, "owner creates it locked");

    /* The packet's own lock: it may only claim one that names its sender. */
    mesh_waypoint_t claim = wp(78, 100, 100, 0, OWL, "forged lock");
    CHECK(mesh_wps_receive(&claim, OTHER, ME, 0, NOW) == MESH_WP_RX_LOCKED,
        "a packet locking a new pin to somebody else is refused");
    CHECK(mesh_wps_find(78) == NULL, "and not stored");

    /* NEGATIVE CONTROL 1: replay the id with the lock removed. */
    mesh_waypoint_t unlock = wp(77, 100, 100, 0, 0, "taken over");
    CHECK(mesh_wps_receive(&unlock, OTHER, ME, 0, NOW + 1) == MESH_WP_RX_LOCKED,
        "an unlocking replay from a non-owner must be refused");
    CHECK(strcmp(mesh_wps_find(77)->name, "Owl's hide") == 0 && mesh_wps_find(77)->locked_to == OWL,
        "the stored pin is untouched");

    /* NEGATIVE CONTROL 2: replay it locked to themselves. */
    mesh_waypoint_t steal = wp(77, 100, 100, 0, OTHER, "stolen");
    CHECK(mesh_wps_receive(&steal, OTHER, ME, 0, NOW + 2) == MESH_WP_RX_LOCKED,
        "taking it over by locking it to yourself must be refused");

    /* NEGATIVE CONTROL 3: nor may they retract it. */
    mesh_waypoint_t kill = wp(77, 100, 100, 1, 0, "x");
    CHECK(mesh_wps_receive(&kill, OTHER, ME, 0, NOW + 3) == MESH_WP_RX_LOCKED,
        "a non-owner cannot delete a locked pin for everybody");
    CHECK(mesh_wps_find(77) != NULL, "still there");

    /* The owner can do all of it. */
    mesh_waypoint_t moved = wp(77, 200, 200, 0, OWL, "Owl's hide");
    CHECK(mesh_wps_receive(&moved, OWL, ME, 0, NOW + 4) == MESH_WP_RX_UPDATED, "the owner may edit");
    mesh_waypoint_t open = wp(77, 200, 200, 0, 0, "Owl's hide");
    CHECK(mesh_wps_receive(&open, OWL, ME, 0, NOW + 5) == MESH_WP_RX_UPDATED, "and unlock");
    mesh_waypoint_t now_open = wp(77, 300, 300, 0, 0, "anyone");
    CHECK(mesh_wps_receive(&now_open, OTHER, ME, 0, NOW + 6) == MESH_WP_RX_UPDATED,
        "once unlocked, anybody may");
    CHECK(mesh_wp_can_modify(mesh_wps_find(77), OTHER), "can_modify agrees");
}

static void test_tombstone_for_me(void)
{
    printf("waypoints: \"delete for me\" survives the next rebroadcast\n");
    mesh_wps_clear();
    mesh_waypoint_t a = wp(5, 100, 100, NOW + 7200, 0, "Nope");
    mesh_wps_receive(&a, OWL, ME, 0, NOW);
    CHECK(mesh_wps_delete(5, NOW + 1), "deleted");
    CHECK(!mesh_wps_delete(5, NOW + 1), "twice is a no-op");
    CHECK(mesh_wps_tombstoned(5, NOW + 2), "remembered");
    CHECK(mesh_wps_receive(&a, OWL, ME, 0, NOW + 10) == MESH_WP_RX_IGNORED,
        "the rebroadcast must not bring it back");
    CHECK(mesh_wps_count() == 0, "gone");
    CHECK(!mesh_wps_tombstoned(5, NOW + 7300), "forgotten once it would have expired anyway");
    mesh_wps_prune(NOW + 7300);

    /* Creating our own under the same id is deliberate and clears the memory. */
    mesh_wp_t mine;
    memset(&mine, 0, sizeof mine);
    mine.id = 5;
    mine.lat = 1;
    mine.lon = 1;
    snprintf(mine.name, sizeof mine.name, "mine");
    mesh_wps_delete(5, NOW);   /* nothing to delete; no tombstone */
    mesh_wps_receive(&a, OWL, ME, 0, NOW);
    mesh_wps_delete(5, NOW);
    CHECK(mesh_wps_put_local(&mine, NOW), "put_local");
    CHECK(!mesh_wps_tombstoned(5, NOW), "our own re-creation clears the tombstone");
}

static void test_clock_rules(void)
{
    printf("waypoints: no clock, and a clock that goes backwards\n");
    mesh_wps_clear();
    mesh_waypoint_t a = wp(1, 100, 100, NOW + 5, 0, "timed");
    mesh_wps_receive(&a, OWL, ME, 0, 0);          /* no clock at all */
    CHECK(mesh_wps_active_count(0) == 1, "with no clock, nothing is called expired");
    CHECK(mesh_wps_prune(0) == 0, "and nothing is pruned");
    /* Backwards: an SNTP step puts `now` far below every stored time. */
    mesh_wps_clear();
    mesh_wps_receive(&a, OWL, ME, 0, NOW);
    CHECK(mesh_wps_prune(NOW - 3 * 86400u) == 0 && mesh_wps_count() == 1,
        "a clock that stepped backwards prunes nobody");
    CHECK(mesh_wps_prune(1000) == 0, "a pre-sync clock prunes nobody");
}

static void test_capacity(void)
{
    printf("waypoints: a full table refuses ours-only, evicts others'\n");
    mesh_wps_clear();
    for (uint32_t i = 1; i <= MESH_WPS_MAX; i++) {
        mesh_waypoint_t w = wp(1000 + i, 100, 100, 0, 0, "x");
        CHECK(mesh_wps_receive(&w, OWL, ME, 0, NOW) == MESH_WP_RX_NEW, "fill %u", (unsigned)i);
    }
    CHECK(mesh_wps_count() == MESH_WPS_MAX, "full");
    mesh_waypoint_t extra = wp(5000, 100, 100, 0, 0, "newest");
    CHECK(mesh_wps_receive(&extra, OWL, ME, 0, NOW + 1) == MESH_WP_RX_NEW, "one more evicts the oldest");
    CHECK(mesh_wps_count() == MESH_WPS_MAX && mesh_wps_find(1001) == NULL && mesh_wps_find(5000) != NULL,
        "the least recent went");

    /* Now make every slot ours. */
    mesh_wps_clear();
    for (uint32_t i = 1; i <= MESH_WPS_MAX; i++) {
        mesh_wp_t m;
        memset(&m, 0, sizeof m);
        m.id = i;
        m.lat = 1;
        m.lon = 1;
        snprintf(m.name, sizeof m.name, "mine");
        CHECK(mesh_wps_put_local(&m, NOW), "own %u", (unsigned)i);
    }
    CHECK(mesh_wps_receive(&extra, OWL, ME, 0, NOW) == MESH_WP_RX_IGNORED,
        "a table full of our own pins refuses a stranger's rather than losing one of ours");
    mesh_wp_t m;
    memset(&m, 0, sizeof m);
    m.id = 999;
    m.lat = 1;
    m.lon = 1;
    CHECK(!mesh_wps_put_local(&m, NOW), "and refuses one more of ours");
}

static void test_tx_states(void)
{
    printf("waypoints: our own, sent, and repeated\n");
    mesh_wps_clear();
    mesh_wp_t m;
    memset(&m, 0, sizeof m);
    m.id = 42;
    m.lat = 1;
    m.lon = 1;
    m.pkt_id = 0xABCD;
    m.tx = MESH_WP_TX_QUEUED;
    snprintf(m.name, sizeof m.name, "mine");
    mesh_wps_put_local(&m, NOW);
    CHECK(!mesh_wps_set_tx(0x9999, MESH_WP_TX_SENT), "another packet id is not ours");
    CHECK(mesh_wps_set_tx(0xABCD, MESH_WP_TX_SENT) && mesh_wps_find(42)->tx == MESH_WP_TX_SENT, "SENT");
    CHECK(mesh_wps_set_tx(0xABCD, MESH_WP_TX_REPEATED) && mesh_wps_find(42)->tx == MESH_WP_TX_REPEATED,
        "REPEATED");
    CHECK(!mesh_wps_set_tx(0xABCD, MESH_WP_TX_SENT) && mesh_wps_find(42)->tx == MESH_WP_TX_REPEATED,
        "a late TX-done cannot walk REPEATED back to SENT");
    CHECK(!mesh_wps_set_tx(0xABCD, MESH_WP_TX_FAILED) && mesh_wps_find(42)->tx == MESH_WP_TX_REPEATED,
        "and a repeated packet did not fail");

    m.id = 43;
    m.pkt_id = 0xBEEF;
    m.tx = MESH_WP_TX_QUEUED;
    mesh_wps_put_local(&m, NOW);
    CHECK(mesh_wps_fail_queued() == 1 && mesh_wps_find(43)->tx == MESH_WP_TX_FAILED,
        "radio down: what was waiting failed");
    CHECK(mesh_wps_find(42)->tx == MESH_WP_TX_REPEATED, "the rest is unchanged");
}

static void test_persistence(void)
{
    printf("waypoints: format and parse round trip, and a hand-edited file\n");
    mesh_wps_clear();
    mesh_waypoint_t a = wp(0xdeadbeef, -404168000, 37038000, NOW + 500, OWL, "Refugio Norte");
    snprintf(a.description, sizeof a.description, "Agua en la fuente, a 10 min");
    a.icon = 0x1F3D4u;
    mesh_wps_receive(&a, OWL, ME, 2, NOW);
    mesh_wp_t m;
    memset(&m, 0, sizeof m);
    m.id = 300;
    m.lat = 5;
    m.lon = -5;
    m.pkt_id = 0x1111;
    m.tx = MESH_WP_TX_SENT;
    snprintf(m.name, sizeof m.name, "Aparcamiento");
    mesh_wps_put_local(&m, NOW + 1);
    mesh_waypoint_t d = wp(400, 1, 1, NOW + 900, 0, "gone");
    mesh_wps_receive(&d, OWL, ME, 0, NOW);
    mesh_wps_delete(400, NOW + 2);

    static char text[MESH_WPS_TEXT_MAX];
    const size_t n = mesh_wps_format(text, sizeof text);
    CHECK(n > 0, "format");
    CHECK(
        mesh_wps_format(text, 40) == 0, "a buffer that cannot hold the file yields nothing, not half of it");
    mesh_wps_format(text, sizeof text);

    int bad = -1;
    CHECK(mesh_wps_parse(text, &bad) == 2 && bad == 0, "two waypoints back, %d bad", bad);
    const mesh_wp_t *r = mesh_wps_find(0xdeadbeef);
    CHECK(r && r->lat == -404168000 && r->lon == 37038000 && r->locked_to == OWL && r->from == OWL &&
              r->channel == 2 && r->icon == 0x1F3D4u && r->expire_s == NOW + 500 && r->unseen,
        "fields survived");
    CHECK(r && strcmp(r->name, "Refugio Norte") == 0 && strcmp(r->desc, "Agua en la fuente, a 10 min") == 0,
        "strings survived");
    CHECK(mesh_wps_at(0)->id == 300, "order (newest first) survived");
    CHECK(mesh_wps_find(300)->tx == MESH_WP_TX_SENT && mesh_wps_find(300)->from == 0, "our state survived");
    CHECK(mesh_wps_tombstoned(400, NOW + 3), "the tombstone survived");

    /* SENDING when the power went is not still sending. */
    mesh_wps_clear();
    m.id = 301;
    m.tx = MESH_WP_TX_QUEUED;
    m.pkt_id = 7;
    mesh_wps_put_local(&m, NOW);
    mesh_wps_format(text, sizeof text);
    mesh_wps_parse(text, NULL);
    CHECK(mesh_wps_find(301)->tx == MESH_WP_TX_FAILED, "a queued pin reloads as failed");

    /* A file is not more trustworthy than a packet. */
    const char *evil =
        "# waypoints v1\n"
        "W 00000001 1 1 0 00000000 0000000a 0 0 00000000 0 0 0\tok\tfine\n"
        "W 00000002 2000000000 1 0 00000000 0000000a 0 0 00000000 0 0 0\tlat off planet\t\n"
        "W 00000000 1 1 0 00000000 0000000a 0 0 00000000 0 0 0\tno id\t\n"
        "W 00000003 1 1 0 00000000 0000000a 0 0 00000000 9 0 0\tbad state\t\n"
        "W 00000001 1 1 0 00000000 0000000a 0 0 00000000 0 0 0\tduplicate id\t\n"
        "W 00000004 1 1 0 00000000 0000000a 0 0 00000000 0 0 4294967295\ticon\t\n"
        "garbage line\n"
        "W 00000005 1 1 0\n";
    CHECK(mesh_wps_parse(evil, &bad) == 2, "only the two sane lines load, got %d", mesh_wps_count());
    CHECK(bad == 6, "six lines rejected, got %d", bad);
    CHECK(mesh_wps_find(4) && mesh_wps_find(4)->icon == 0, "an impossible codepoint loads as the default");
}

static void test_private_destination(void)
{
    printf("waypoints: where it went is remembered, so an edit goes to the same place\n");
    mesh_wps_clear();
    mesh_wp_t m;
    memset(&m, 0, sizeof m);
    m.id = 700;
    m.lat = 1;
    m.lon = 1;
    m.dm_node = OTHER;
    snprintf(m.name, sizeof m.name, "private");
    CHECK(mesh_wps_put_local(&m, NOW), "put");
    CHECK(mesh_wps_find(700)->dm_node == OTHER, "our private pin keeps its recipient");

    /* One somebody sent us privately: the way back is to them. */
    mesh_waypoint_t w = wp(701, 100, 100, 0, 0, "from a friend");
    mesh_wps_receive(&w, OWL, ME, 0, NOW);
    CHECK(mesh_wps_find(701)->dm_node == 0, "a received pin has no private peer until told");
    CHECK(mesh_wps_set_dm(701, OWL) && mesh_wps_find(701)->dm_node == OWL,
        "marked as exchanged with the sender");
    CHECK(!mesh_wps_set_dm(701, OWL), "again is not a change");

    static char text[MESH_WPS_TEXT_MAX];
    mesh_wps_format(text, sizeof text);
    CHECK(strstr(text, " d0000") != NULL || strstr(text, " d5a111d02") != NULL, "written as a token");
    CHECK(mesh_wps_parse(text, NULL) == 2 && mesh_wps_find(700)->dm_node == OTHER &&
              mesh_wps_find(701)->dm_node == OWL,
        "both survive a reload");
    CHECK(!strcmp(mesh_wps_find(700)->name, "private"), "and the name is intact");

    /* A file with no token reads as always. */
    const char *old =
        "# waypoints v1\n"
        "W 00000009 1 1 0 00000000 0000000a 0 0 00000000 0 0 0\told\t\n";
    CHECK(
        mesh_wps_parse(old, NULL) == 1 && mesh_wps_find(9)->dm_node == 0, "an old line has no private peer");

    /* The same pin later arriving on a channel is a channel pin again. */
    mesh_wps_clear();
    mesh_waypoint_t a = wp(702, 100, 100, 0, 0, "shared");
    mesh_wps_receive(&a, OWL, ME, 0, NOW);
    mesh_wps_set_dm(702, OWL);
    a.latitude_i = 200;
    CHECK(mesh_wps_receive(&a, OWL, ME, 0, NOW + 1) == MESH_WP_RX_UPDATED, "an update by broadcast");
    CHECK(mesh_wps_find(702)->dm_node == 0, "resets the private peer: it is out on a channel now");
}

int main(void)
{
    test_codec_decode();
    test_codec_encode_matches();
    test_codec_hostile();
    test_receive_basics();
    test_newest_and_order();
    test_expiry();
    test_delete_for_everyone();
    test_lock_is_checked_twice();
    test_tombstone_for_me();
    test_clock_rules();
    test_capacity();
    test_tx_states();
    test_persistence();
    test_private_destination();
    if (fails) {
        printf("%d failure(s)\n", fails);
        return 1;
    }
    printf("mesh_waypoints: all passed\n");
    return 0;
}
