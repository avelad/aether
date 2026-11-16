/*
 * The protobuf codec, against hand-computed wire bytes.
 *
 * Every expected byte string below was worked out from the protobuf encoding
 * spec and the field numbers in meshtastic/mesh.proto v2.7.26 — not produced by
 * running our own encoder. That distinction is the entire value of this file:
 * a codec that reads its own output is self-consistent and can still be
 * completely wrong about the wire, which is precisely the risk taken by
 * hand-writing this instead of generating it.
 */
#include <stdio.h>
#include <string.h>

#include "mesh_proto.h"

/* A LoRa frame is 255 bytes and the header takes 16. */
#define MESH_FUZZ_MAX 239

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

static void expect_bytes(const char *what, const uint8_t *got, size_t got_n,
                         const uint8_t *want, size_t want_n)
{
    if (got_n != want_n || memcmp(got, want, want_n) != 0) {
        CHECK(0, "%s: encoded bytes differ from the hand-computed form", what);
        hexdump("got: ", got, got_n);
        hexdump("want:", want, want_n);
    }
}

/* A plain channel text message — the commonest packet on any mesh, and the one
 * M1's gate is about. */
static void test_text_message(void)
{
    printf("Data: a text message, byte for byte\n");

    const char *text = "Hola";
    mesh_data_t d = {
        .portnum = MESH_PORT_TEXT_MESSAGE,
        .payload = (const uint8_t *)text,
        .payload_len = 4,
    };
    uint8_t buf[64];
    size_t n = mesh_data_encode(&d, buf, sizeof buf);

    /* field 1, varint  -> key (1<<3)|0 = 0x08, value 1
     * field 2, bytes   -> key (2<<3)|2 = 0x12, len 4, "Hola"
     * Everything else is at its proto3 default and must be ABSENT. */
    const uint8_t want[] = {0x08, 0x01, 0x12, 0x04, 'H', 'o', 'l', 'a'};
    expect_bytes("text message", buf, n, want, sizeof want);

    mesh_data_t back;
    CHECK(mesh_data_decode(buf, n, &back), "decode rejected our own encoding");
    CHECK(back.portnum == MESH_PORT_TEXT_MESSAGE, "portnum lost");
    CHECK(back.payload_len == 4 && memcmp(back.payload, "Hola", 4) == 0,
          "payload lost");
    CHECK(!back.want_response && back.dest == 0 && back.has_bitfield == false,
          "absent fields did not decode as their defaults");
}

/* The defaults matter more than they look: a real node omits them, so writing
 * zeros would make our bytes differ from a capture for a message that is
 * identical. */
static void test_defaults_are_omitted(void)
{
    printf("Data: proto3 defaults are absent, not zero\n");

    mesh_data_t empty = {0};
    uint8_t buf[32];
    size_t n = mesh_data_encode(&empty, buf, sizeof buf);
    CHECK(n == 0, "an all-default Data must encode to zero bytes, got %zu", n);

    /* But field 9 is `optional`, so a bitfield of 0 that was explicitly set
     * IS on the wire — absent and zero are different for that one field. */
    mesh_data_t bf = {.has_bitfield = true, .bitfield = 0};
    n = mesh_data_encode(&bf, buf, sizeof buf);
    const uint8_t want[] = {0x48, 0x00};   /* (9<<3)|0 = 0x48, value 0 */
    expect_bytes("explicit zero bitfield", buf, n, want, sizeof want);

    mesh_data_t back;
    mesh_data_decode(buf, n, &back);
    CHECK(back.has_bitfield && back.bitfield == 0,
          "an explicit zero bitfield decoded as absent");
}

/* fixed32 is little-endian and is NOT a varint. Encoding dest as a varint is a
 * mistake that decodes fine in our own reader and is invisible to a round
 * trip. */
static void test_fixed32_fields(void)
{
    printf("Data: fixed32 fields are four little-endian bytes\n");

    mesh_data_t d = {.portnum = MESH_PORT_ROUTING, .dest = 0x336A1B2Cu,
                     .request_id = 0x00000001u};
    uint8_t buf[64];
    size_t n = mesh_data_encode(&d, buf, sizeof buf);

    const uint8_t want[] = {
        0x08, 0x05,                            /* portnum = 5 (ROUTING)      */
        0x25, 0x2C, 0x1B, 0x6A, 0x33,          /* (4<<3)|5, dest LE          */
        0x35, 0x01, 0x00, 0x00, 0x00,          /* (6<<3)|5, request_id LE    */
    };
    expect_bytes("fixed32 fields", buf, n, want, sizeof want);

    mesh_data_t back;
    CHECK(mesh_data_decode(buf, n, &back), "decode failed");
    CHECK(back.dest == 0x336A1B2Cu, "dest: got %08x", back.dest);
    CHECK(back.request_id == 1, "request_id: got %08x", back.request_id);
}

/* Telemetry's port number is 67, which needs two varint bytes. A one-byte
 * assumption survives every port below 128 and then quietly breaks. */
static void test_multibyte_varint(void)
{
    printf("Data: a port number above 127 takes two bytes\n");

    mesh_data_t d = {.portnum = MESH_PORT_TELEMETRY};
    uint8_t buf[16];
    size_t n = mesh_data_encode(&d, buf, sizeof buf);
    const uint8_t want[] = {0x08, 0x43};       /* 67 = 0x43, still one byte  */
    expect_bytes("telemetry port", buf, n, want, sizeof want);

    /* And one that genuinely needs the continuation bit. */
    mesh_data_t big = {.portnum = 300};
    n = mesh_data_encode(&big, buf, sizeof buf);
    const uint8_t want2[] = {0x08, 0xAC, 0x02}; /* 300 -> 0xAC 0x02          */
    expect_bytes("port 300", buf, n, want2, sizeof want2);

    mesh_data_t back;
    mesh_data_decode(buf, n, &back);
    CHECK(back.portnum == 300, "multi-byte varint decoded as %u", back.portnum);
}

/* Forward compatibility is the property that makes a hand-written reader
 * defensible, so it gets its own test. */
static void test_unknown_fields_are_skipped(void)
{
    printf("Data: a field from a newer Meshtastic is skipped, not fatal\n");

    const uint8_t wire[] = {
        0x08, 0x01,                             /* portnum = TEXT           */
        0xF8, 0x01, 0x2A,                       /* field 31, varint 42      */
        0xFA, 0x01, 0x03, 'a', 'b', 'c',        /* field 31, bytes "abc"    */
        0x12, 0x02, 'h', 'i',                   /* payload = "hi"           */
    };
    mesh_data_t d;
    CHECK(mesh_data_decode(wire, sizeof wire, &d),
          "an unknown field made the whole message fail");
    CHECK(d.portnum == MESH_PORT_TEXT_MESSAGE, "portnum lost past unknown fields");
    CHECK(d.payload_len == 2 && memcmp(d.payload, "hi", 2) == 0,
          "the field AFTER the unknown ones was lost");
}

/* The reader primitives, directly.
 *
 * These are public API, and a caller using mesh_pb_bytes() on its own is the
 * one place where a missing bounds check is genuinely dangerous: it would hand
 * back TRUE together with a pointer and a length that run past the buffer.
 * mesh_data_decode() happens to survive that — its end-of-buffer check catches
 * the bad position afterwards — which is exactly why testing only through the
 * Data message let a deliberately removed bounds check go unnoticed. Test the
 * layer where the guarantee lives. */
static void test_reader_primitives(void)
{
    printf("reader: a length longer than the buffer is refused at the source\n");

    const uint8_t wire[] = {0x40, 'a', 'b'};   /* claims 64 bytes, has 2 */
    mesh_pb_reader_t r;
    mesh_pb_reader_init(&r, wire, sizeof wire);

    const uint8_t *p = (const uint8_t *)0xDEAD;
    size_t n = 12345;
    CHECK(!mesh_pb_bytes(&r, &p, &n),
          "mesh_pb_bytes accepted a length past the end of the buffer");
    CHECK(!mesh_pb_ok(&r), "the reader should be spent after a bad length");

    /* Exactly to the end is legal — an off-by-one here rejects valid packets. */
    const uint8_t exact[] = {0x02, 'h', 'i'};
    mesh_pb_reader_init(&r, exact, sizeof exact);
    CHECK(mesh_pb_bytes(&r, &p, &n) && n == 2 && p == exact + 1,
          "a bytes field ending exactly at the buffer end was refused");

    /* One byte too many. */
    const uint8_t over[] = {0x03, 'h', 'i'};
    mesh_pb_reader_init(&r, over, sizeof over);
    CHECK(!mesh_pb_bytes(&r, &p, &n), "a length one past the end was accepted");

    /* Skipping is the forward-compatibility path and has the same exposure. */
    mesh_pb_reader_init(&r, wire, sizeof wire);
    CHECK(!mesh_pb_skip(&r, MESH_PB_BYTES), "skip accepted an overlong length");
    mesh_pb_reader_init(&r, exact, sizeof exact);
    CHECK(mesh_pb_skip(&r, MESH_PB_BYTES), "skip refused a valid field");
}

/* Everything a hostile or broken sender can do with 255 bytes. */
static void test_malformed(void)
{
    printf("Data: malformed input is refused, not walked off the end of\n");

    mesh_data_t d;

    /* A length that claims more than the buffer holds. */
    const uint8_t overrun[] = {0x12, 0x40, 'a', 'b'};
    CHECK(!mesh_data_decode(overrun, sizeof overrun, &d),
          "a bytes field longer than the buffer was accepted");

    /* A varint with no terminator. */
    const uint8_t runaway[] = {0x08, 0x80, 0x80, 0x80, 0x80, 0x80,
                               0x80, 0x80, 0x80, 0x80, 0x80, 0x80};
    CHECK(!mesh_data_decode(runaway, sizeof runaway, &d),
          "an unterminated varint was accepted");

    /* Field number 0 is illegal. */
    const uint8_t zero_field[] = {0x00, 0x01};
    CHECK(!mesh_data_decode(zero_field, sizeof zero_field, &d),
          "field number 0 was accepted");

    /* A deprecated group marker (wire type 3). */
    const uint8_t group[] = {0x0B, 0x01};
    CHECK(!mesh_data_decode(group, sizeof group, &d),
          "a group wire type was accepted");

    /* Right field, wrong wire type: portnum as bytes rather than a varint. */
    const uint8_t wrong_wire[] = {0x0A, 0x01, 0x05};
    CHECK(!mesh_data_decode(wrong_wire, sizeof wrong_wire, &d),
          "portnum with the wrong wire type was accepted");

    /* Truncated fixed32. */
    const uint8_t short_fixed[] = {0x25, 0x01, 0x02};
    CHECK(!mesh_data_decode(short_fixed, sizeof short_fixed, &d),
          "a fixed32 with three bytes left was accepted");

    /* Empty is valid: every field is at its default. */
    CHECK(mesh_data_decode(NULL, 0, &d), "an empty Data should decode");
    CHECK(d.portnum == 0 && d.payload_len == 0, "empty Data was not all-default");
}

/* A failed decode must leave NOTHING usable behind.
 *
 * This test exists because a negative control found the hole: removing the
 * bounds check inside mesh_pb_bytes did not fail the suite. The decode still
 * returned false — the reader's end-of-buffer check caught it — but `out` was
 * left holding a payload pointer and a length read straight off the wire, and
 * that pair ran past the caller's buffer. Nothing here dereferenced it, so not
 * even the sanitizers noticed. Anyone who logged the payload before checking
 * the return value would have read out of bounds. */
static void test_failure_leaves_nothing(void)
{
    printf("Data: a rejected message leaves no dangling payload\n");

    const uint8_t cases[][8] = {
        {0x12, 0x40, 'a', 'b'},                    /* length past the end     */
        {0x08, 0x01, 0x12, 0x7F, 'x'},             /* good field, then a lie  */
        {0x12, 0x02, 'o', 'k', 0x25, 0x01},        /* good bytes, short fixed */
    };
    const size_t lens[] = {4, 5, 6};

    for (size_t i = 0; i < sizeof lens / sizeof *lens; i++) {
        mesh_data_t d;
        /* Pre-dirty the struct, so "left alone" and "cleared" differ. */
        memset(&d, 0xAB, sizeof d);
        const bool ok = mesh_data_decode(cases[i], lens[i], &d);
        CHECK(!ok, "case %zu should have been rejected", i);
        if (!ok) {
            CHECK(d.payload == NULL && d.payload_len == 0,
                  "case %zu: rejected but left payload=%p len=%zu",
                  i, (const void *)d.payload, d.payload_len);
            CHECK(d.portnum == 0 && d.dest == 0 && !d.has_bitfield,
                  "case %zu: rejected but left fields set", i);
        }
    }
}

static void test_writer_overflow(void)
{
    printf("Data: a payload that does not fit reports it\n");

    uint8_t big[300];
    memset(big, 'x', sizeof big);
    mesh_data_t d = {.portnum = 1, .payload = big, .payload_len = sizeof big};

    uint8_t out[32];
    CHECK(mesh_data_encode(&d, out, sizeof out) == 0,
          "an oversized message must return 0, not a truncated packet");

    /* Exactly the boundary: 4 bytes of overhead plus 4 of text needs 8. */
    mesh_data_t small = {.portnum = 1, .payload = (const uint8_t *)"Hola",
                         .payload_len = 4};
    CHECK(mesh_data_encode(&small, out, 8) == 8, "8 bytes should be exactly enough");
    CHECK(mesh_data_encode(&small, out, 7) == 0, "7 bytes should not be enough");
}

static void test_route_discovery(void)
{
    printf("RouteDiscovery: packed and unpacked hops, SNR and bounds\n");
    /* Field 1 packed fixed32, field 2 packed int32, field 3 unpacked
     * fixed32, field 4 unpacked int32. Computed from mesh.proto, not our
     * encoder. */
    static const uint8_t packet[] = {
        0x0a, 0x08, 0x44, 0x33, 0x22, 0x11, 0x88, 0x77, 0x66, 0x55,
        0x12, 0x0b, 0x10, 0xf8, 0xff, 0xff, 0xff, 0xff, 0xff,
        0xff, 0xff, 0xff, 0x01,
        0x1d, 0xcc, 0xbb, 0xaa, 0x99,
        0x20, 0x08,
    };
    mesh_route_t route;
    CHECK(mesh_route_decode(packet, sizeof packet, &route), "route did not decode");
    CHECK(route.route_count == 2 && route.route[0] == 0x11223344u &&
          route.route[1] == 0x55667788u, "outward nodes wrong");
    CHECK(route.snr_towards_count == 2 && route.snr_towards[0] == 16 &&
          route.snr_towards[1] == -8, "quarter-dB readings wrong");
    CHECK(route.route_back_count == 1 && route.route_back[0] == 0x99aabbccu &&
          route.snr_back_count == 1 && route.snr_back[0] == 8,
          "return path wrong");
    uint8_t encoded[120];
    size_t n = mesh_route_encode(&route, encoded, sizeof encoded);
    mesh_route_t again;
    CHECK(n > 0 && mesh_route_decode(encoded, n, &again), "encoded route invalid");
    CHECK(again.route_count == 2 && again.route_back[0] == 0x99aabbccu &&
          again.snr_towards[1] == -8, "route round trip lost data");
    CHECK(mesh_route_encode(&route, encoded, 4) == 0, "truncation accepted");
    static const uint8_t malformed[] = {0x0a, 0x03, 0x01, 0x02, 0x03};
    CHECK(!mesh_route_decode(malformed, sizeof malformed, &again),
          "partial fixed32 accepted");
    uint8_t too_many[2 + 4 * (MESH_ROUTE_MAX_HOPS + 1)];
    too_many[0] = 0x0a;
    too_many[1] = 4 * (MESH_ROUTE_MAX_HOPS + 1);
    memset(too_many + 2, 0, sizeof too_many - 2);
    CHECK(!mesh_route_decode(too_many, sizeof too_many, &again),
          "unbounded hop list accepted");
}

/* Random bytes, because this parser's input arrives from strangers over a radio
 * and "malformed" is not a list somebody thought of in advance. A fixed seed so
 * a failure is reproducible; run under ASan, where an out-of-bounds read is a
 * crash rather than a wrong answer. Decoding must never do anything but return
 * true or false. */
static void test_fuzz(void)
{
    printf("Data: 200000 random buffers, under the sanitizers\n");

    uint32_t seed = 0x5EED1234u;
    uint8_t buf[MESH_FUZZ_MAX];
    int accepted = 0;

    for (int i = 0; i < 200000; i++) {
        /* xorshift32: tiny, deterministic, and good enough to shake a parser. */
        seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5;
        const size_t n = seed % (MESH_FUZZ_MAX + 1);
        for (size_t j = 0; j < n; j++) {
            seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5;
            buf[j] = (uint8_t)seed;
        }
        mesh_data_t d;
        if (mesh_data_decode(buf, n, &d)) {
            accepted++;
            /* If it claimed success, the payload it handed back must sit inside
             * the buffer we gave it — a parser that returns a pointer past the
             * end is the bug this is really hunting. */
            if (d.payload_len > 0) {
                CHECK(d.payload >= buf && d.payload + d.payload_len <= buf + n,
                      "accepted a payload pointing outside the input buffer");
            }
        }
    }
    /* A fuzz run where nothing is ever accepted is testing the rejection path
     * only, and would pass with `return false;` as the whole function. */
    CHECK(accepted > 100, "only %d of 200000 random buffers parsed — the fuzz "
          "is not reaching the accept path", accepted);
    printf("        %d accepted, none out of bounds\n", accepted);
}

/* NODE_STATUS_APP. Expected bytes from the official StatusMessage, compiled
 * from meshtastic/protobufs mesh.proto with protoc and serialized by Google's
 * protobuf library -- not from our encoder. */
static void test_status(void)
{
    static const uint8_t ready[] = {0x0a, 0x05, 0x52, 0x65, 0x61, 0x64, 0x79};
    static const uint8_t goriz[] = {
        0x0a, 0x11, 0x45, 0x6e, 0x20, 0x72, 0x65, 0x66, 0x75, 0x67, 0x69, 0x6f,
        0x20, 0x47, 0xc3, 0xb3, 0x72, 0x69, 0x7a};
    uint8_t buf[96];
    size_t n = 99;
    CHECK(mesh_status_encode("Ready", buf, sizeof buf, &n), "status did not encode");
    expect_bytes("status Ready", buf, n, ready, sizeof ready);
    CHECK(mesh_status_encode("En refugio Góriz", buf, sizeof buf, &n), "UTF-8 status");
    expect_bytes("status UTF-8", buf, n, goriz, sizeof goriz);
    CHECK(mesh_status_encode("", buf, sizeof buf, &n) && n == 0,
          "an empty status is a valid zero-byte payload, got %zu", n);
    CHECK(!mesh_status_encode("Ready", buf, 3, &n), "overflow must be refused");

    char st[MESH_STATUS_MAX];
    CHECK(mesh_status_decode(goriz, sizeof goriz, st) &&
          strcmp(st, "En refugio Góriz") == 0, "decode: got \"%s\"", st);
    strcpy(st, "stale");
    CHECK(mesh_status_decode(NULL, 0, st) && st[0] == '\0',
          "a zero-byte payload clears the status");

    /* Somebody else's firmware may not respect 80 bytes: the cut lands on a
     * character boundary, never inside the two bytes of "ó". */
    uint8_t lng[2 + 90];
    lng[0] = 0x0a; lng[1] = 90;
    memset(lng + 2, 'a', 90);
    lng[2 + 79] = 0xc3; lng[2 + 80] = 0xb3;
    CHECK(mesh_status_decode(lng, sizeof lng, st) && strlen(st) == 79,
          "long status cut at %zu bytes, want 79", strlen(st));

    /* A newline is a line break in status.txt: it becomes a space. Unknown
     * fields from a later schema are skipped. */
    static const uint8_t ctl[] = {0x10, 0x01, 0x0a, 0x03, 'a', '\n', 'b'};
    CHECK(mesh_status_decode(ctl, sizeof ctl, st) && strcmp(st, "a b") == 0,
          "control characters: got \"%s\"", st);
    static const uint8_t cut[] = {0x0a, 0x05, 'R', 'e'};
    CHECK(!mesh_status_decode(cut, sizeof cut, st) && st[0] == '\0',
          "a truncated payload is refused and leaves nothing");
}

/* mesh.proto User.public_key max_size=32 and optional bool field 9. */
static void test_user_bounds_and_capability(void)
{
    mesh_user_t u;
    uint8_t oversized[35] = {0x42, 0x21, 1};
    CHECK(!mesh_user_decode(oversized, sizeof oversized, &u) && !u.public_key_len,
          "33-byte key must be rejected, never accepted as its 32-byte prefix");
    uint8_t exact[36] = {0x42, 0x20, 1};
    exact[34] = 0x48; exact[35] = 1;
    CHECK(mesh_user_decode(exact, sizeof exact, &u) && u.public_key_len == 32 &&
          u.public_key[0] == 1 && u.has_is_unmessagable && u.is_unmessagable,
          "exact key and explicit refusal decode");
    const uint8_t allow[] = {0x48, 0};
    CHECK(mesh_user_decode(allow, sizeof allow, &u) && u.has_is_unmessagable && !u.is_unmessagable,
          "explicit false is distinct from absence");
    CHECK(mesh_user_decode(allow, 0, &u) && !u.has_is_unmessagable, "absence remains absent");
    const uint8_t wrong_wire[] = {0x4a, 0};
    CHECK(!mesh_user_decode(wrong_wire, sizeof wrong_wire, &u), "boolean requires varint wire type");
}

int main(void)
{
    printf("mesh_proto: protobuf against meshtastic/protobufs v2.7.26\n");
    test_user_bounds_and_capability();
    test_text_message();
    test_defaults_are_omitted();
    test_fixed32_fields();
    test_multibyte_varint();
    test_unknown_fields_are_skipped();
    test_reader_primitives();
    test_malformed();
    test_failure_leaves_nothing();
    test_writer_overflow();
    test_route_discovery();
    test_status();
    test_fuzz();

    if (fails) {
        printf("mesh_proto: %d FAILED\n", fails);
        return 1;
    }
    printf("mesh_proto: all checks passed\n");
    return 0;
}
