/*
 * Meshtastic packet header, channel keys and the AES-CTR nonce.
 *
 * The expected values here are NOT round-trips of our own code. Every one is
 * either read out of the Meshtastic firmware at tag v2.7.26.54e0d8d or worked
 * out by hand from the byte layout it documents, because a round-trip test on a
 * wire format proves only that we disagree with the world consistently.
 *
 * Nothing in this file needs a radio, a board, or ESP-IDF.
 */
#include <stdio.h>
#include <string.h>

#include "mesh_crypto.h"
#include "mesh_packet.h"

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

static void hexdump(const char *label, const uint8_t *b, size_t n)
{
    printf("    %s", label);
    for (size_t i = 0; i < n; i++) printf(" %02x", b[i]);
    printf("\n");
}

/* ---------------------------------------------------------------- header -- */

static void test_header_layout(void)
{
    printf("header: the sixteen bytes are where the firmware says\n");

    mesh_header_t h = {
        .to = 0xFFFFFFFFu, .from = 0x336A1B2Cu, .id = 0x11223344u,
        .hop_limit = 3, .want_ack = true, .via_mqtt = false, .hop_start = 5,
        .channel = 0x08, .next_hop = 0x2C, .relay_node = 0x9A,
    };
    uint8_t w[MESH_HEADER_LEN];
    mesh_header_pack(&h, w);

    /* Little-endian, so the LOW byte comes first — the commonest way to get
     * this wrong is to write it big-endian and never notice, because our own
     * unpack would read it back happily. */
    const uint8_t want[MESH_HEADER_LEN] = {
        0xFF, 0xFF, 0xFF, 0xFF,             /* to   */
        0x2C, 0x1B, 0x6A, 0x33,             /* from */
        0x44, 0x33, 0x22, 0x11,             /* id   */
        /* flags: hop_limit 3 | want_ack 0x08 | hop_start 5 << 5 = 0xA0
         *        0x03 | 0x08 | 0xA0 = 0xAB */
        0xAB,
        0x08, 0x2C, 0x9A,
    };
    if (memcmp(w, want, sizeof want) != 0) {
        CHECK(0, "packed header differs from the hand-computed wire bytes");
        hexdump("got: ", w, sizeof w);
        hexdump("want:", want, sizeof want);
    }

    mesh_header_t back;
    CHECK(mesh_header_unpack(w, sizeof w, &back), "unpack rejected a full header");
    CHECK(back.to == h.to && back.from == h.from && back.id == h.id,
          "addresses did not survive the round trip");
    CHECK(back.hop_limit == 3 && back.hop_start == 5,
          "hop fields: got limit %u start %u", back.hop_limit, back.hop_start);
    CHECK(back.want_ack && !back.via_mqtt, "flag bits crossed");
    CHECK(back.channel == 0x08 && back.next_hop == 0x2C && back.relay_node == 0x9A,
          "trailing bytes crossed");
}

static void test_header_edges(void)
{
    printf("header: short frames and out-of-range fields\n");

    uint8_t buf[MESH_HEADER_LEN] = {0};
    mesh_header_t h;
    CHECK(!mesh_header_unpack(buf, MESH_HEADER_LEN - 1, &h),
          "accepted a frame one byte short of a header");
    CHECK(mesh_header_unpack(buf, MESH_HEADER_LEN, &h),
          "rejected a header with no payload, which is legal here");

    /* Three bits each. A caller asking for 9 hops must not smear into the
     * neighbouring flags — that would silently set want_ack. */
    mesh_header_t big = {.hop_limit = 9, .hop_start = 9};
    uint8_t w[MESH_HEADER_LEN];
    mesh_header_pack(&big, w);
    mesh_header_t back;
    mesh_header_unpack(w, sizeof w, &back);
    CHECK(back.hop_limit == 1 && back.hop_start == 1,
          "hop 9 masked to %u/%u, expected 1/1", back.hop_limit, back.hop_start);
    CHECK(!back.want_ack && !back.via_mqtt,
          "an over-range hop count leaked into the flag bits");
}

static void test_hops_away(void)
{
    printf("header: hops away, including the cases that are not zero\n");

    mesh_header_t h = {.hop_start = 5, .hop_limit = 3};
    CHECK(mesh_header_hops_away(&h) == 2, "5 - 3 should be 2, got %d",
          mesh_header_hops_away(&h));

    h.hop_limit = 5;
    CHECK(mesh_header_hops_away(&h) == 0, "untravelled packet should be 0 hops");

    /* Old firmware did not send hop_start. "Not known" must not read as "0". */
    mesh_header_t old = {.hop_start = 0, .hop_limit = 3};
    CHECK(mesh_header_hops_away(&old) == -1,
          "a packet with no hop_start must report unknown, got %d",
          mesh_header_hops_away(&old));

    /* limit > start is malformed; unsigned subtraction would give 255. */
    mesh_header_t bad = {.hop_start = 2, .hop_limit = 6};
    CHECK(mesh_header_hops_away(&bad) == -1,
          "malformed hops wrapped instead of reporting unknown: %d",
          mesh_header_hops_away(&bad));
}

/* ------------------------------------------------------------------ keys -- */

static void test_key_expand(void)
{
    printf("keys: the stored PSK is not the key\n");

    uint8_t k[MESH_KEY_MAX];

    /* "AQ==" — the single byte 0x01, and by far the commonest PSK in the wild.
     * Index 1 means the default key UNCHANGED. */
    const uint8_t aq[] = {0x01};
    CHECK(mesh_key_expand(aq, 1, k) == 16, "AQ== should expand to AES-128");
    CHECK(memcmp(k, MESH_DEFAULT_PSK, 16) == 0,
          "AQ== must be the default key with no change");

    /* Index 2 bumps only the LAST byte. Getting this wrong gives a key that is
     * wrong by one byte, which decodes nothing and looks like a radio fault. */
    const uint8_t two[] = {0x02};
    mesh_key_expand(two, 1, k);
    CHECK(memcmp(k, MESH_DEFAULT_PSK, 15) == 0, "index 2 changed more than the last byte");
    CHECK(k[15] == (uint8_t)(MESH_DEFAULT_PSK[15] + 1),
          "index 2 last byte: got %02x want %02x", k[15],
          (uint8_t)(MESH_DEFAULT_PSK[15] + 1));

    /* Index 0 is not a key at all — it is "off". */
    const uint8_t zero[] = {0x00};
    CHECK(mesh_key_expand(zero, 1, k) == 0, "PSK index 0 means no encryption");

    /* No PSK at all is also off. */
    CHECK(mesh_key_expand(NULL, 0, k) == 0, "an empty PSK means no encryption");

    /* A short key is padded, not rejected, and lands in AES-128. */
    const uint8_t shortk[] = {0xAA, 0xBB, 0xCC};
    CHECK(mesh_key_expand(shortk, 3, k) == 16, "a 3-byte key should pad to AES-128");
    CHECK(k[0] == 0xAA && k[2] == 0xCC && k[3] == 0 && k[15] == 0,
          "a short key must be zero-padded, not repeated");

    /* 16 is used as-is; 17 goes up to AES-256, not back down to 16. */
    uint8_t full16[16]; memset(full16, 0x5A, sizeof full16);
    CHECK(mesh_key_expand(full16, 16, k) == 16, "16 bytes is AES-128");
    uint8_t k17[17]; memset(k17, 0x5A, sizeof k17);
    CHECK(mesh_key_expand(k17, 17, k) == 32, "17 bytes must pad up to AES-256");
    CHECK(k[16] == 0x5A && k[17] == 0, "the 17th byte survived, the rest padded");

    uint8_t k33[33] = {0};
    CHECK(mesh_key_expand(k33, 33, k) == -1, "a key longer than 32 must be rejected");
}

static void test_channel_hash(void)
{
    printf("channel hash: XOR of the name and the EXPANDED key\n");

    uint8_t k[MESH_KEY_MAX];
    int n = mesh_key_expand((const uint8_t[]){0x01}, 1, k);

    /* The default channel. Its name is STORED as "" but the firmware hashes what
     * Channels::getName() returns, which substitutes the preset display name --
     * so the string that matters is "LongFast". Computed by hand. */
    uint8_t want = 0;
    for (const char *c = "LongFast"; *c; c++) want ^= (uint8_t)*c;
    for (int i = 0; i < 16; i++) want ^= MESH_DEFAULT_PSK[i];
    CHECK(mesh_channel_hash("LongFast", k, (size_t)n) == want,
          "default channel hash: got %02x want %02x",
          mesh_channel_hash("LongFast", k, (size_t)n), want);

    /* And the mistake this replaced: hashing the stored empty string gives a
     * byte no real node ever puts in a header, so every default-channel message
     * would be skipped as a hash miss and the radio would look broken. */
    CHECK(mesh_channel_hash("", k, (size_t)n) !=
          mesh_channel_hash("LongFast", k, (size_t)n),
          "hashing the stored empty name must not accidentally match");

    /* SFNarrow, the preset this whole phase started from. */
    uint8_t sf = mesh_channel_hash("SFNarrow", k, (size_t)n);
    uint8_t by_hand = 0;
    const char *nm = "SFNarrow";
    for (const char *p = nm; *p; p++) by_hand ^= (uint8_t)*p;
    for (int i = 0; i < 16; i++) by_hand ^= MESH_DEFAULT_PSK[i];
    CHECK(sf == by_hand, "SFNarrow hash: got %02x want %02x", sf, by_hand);

    /* Hashing the STORED psk instead of the expanded key is the mistake this
     * catches: it would be xor(name) ^ 0x01 and agree with nobody. */
    const uint8_t stored[] = {0x01};
    CHECK(mesh_channel_hash("SFNarrow", stored, 1) != sf,
          "hashing the stored PSK must not accidentally equal the real hash");
}

/* ----------------------------------------------------------------- nonce -- */

static void test_nonce(void)
{
    printf("nonce: packet id, then node, then zeros\n");

    uint8_t n[MESH_NONCE_LEN];
    mesh_nonce(0x336A1B2Cu, 0x11223344u, n);

    const uint8_t want[MESH_NONCE_LEN] = {
        0x44, 0x33, 0x22, 0x11, 0x00, 0x00, 0x00, 0x00,  /* id as uint64 LE */
        0x2C, 0x1B, 0x6A, 0x33,                          /* from node LE    */
        0x00, 0x00, 0x00, 0x00,                          /* counter         */
    };
    if (memcmp(n, want, sizeof want) != 0) {
        CHECK(0, "nonce differs from the firmware's initNonce layout");
        hexdump("got: ", n, sizeof n);
        hexdump("want:", want, sizeof want);
    }

    /* The id occupies eight bytes even though the wire field is four. Writing
     * it as a uint32 would leave bytes 4-7 free for the node number and shift
     * everything — a mistake that still round-trips against itself. */
    mesh_nonce(0xFFFFFFFFu, 0xFFFFFFFFu, n);
    CHECK(n[4] == 0 && n[5] == 0 && n[6] == 0 && n[7] == 0,
          "the top four bytes of the packet id must stay zero");
    CHECK(n[8] == 0xFF && n[11] == 0xFF, "the node number must start at byte 8");
    CHECK(n[12] == 0 && n[15] == 0, "the counter must start at zero");
}

int main(void)
{
    printf("meshtastic: wire format against firmware v2.7.26.54e0d8d\n");
    test_header_layout();
    test_header_edges();
    test_hops_away();
    test_key_expand();
    test_channel_hash();
    test_nonce();

    if (fails) {
        printf("meshtastic: %d FAILED\n", fails);
        return 1;
    }
    printf("meshtastic: all checks passed\n");
    return 0;
}
