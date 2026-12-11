/*
 * The file service's framing against independent references: the COBS
 * examples of Cheshire and Baker's paper as Wikipedia's "Consistent Overhead
 * Byte Stuffing" article tabulates them, and the CRC-32 check value of the
 * CRC catalogue (CRC-32/ISO-HDLC, "123456789" -> 0xCBF43926).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "filesvc_proto.h"

static int fails;

#define CHECK(cond, ...)                                                                                     \
    do {                                                                                                     \
        if (!(cond)) {                                                                                       \
            printf("  FAIL %s:%d ", __FILE__, __LINE__);                                                     \
            printf(__VA_ARGS__);                                                                             \
            printf("\n");                                                                                    \
            fails++;                                                                                         \
        }                                                                                                    \
    } while (0)

static void cobs_vector(const char *name, const uint8_t *in, size_t n, const uint8_t *want, size_t wn)
{
    uint8_t enc[600];
    uint8_t dec[600];
    const size_t en = filesvc_cobs_encode(in, n, enc);
    CHECK(en == wn && memcmp(enc, want, wn) == 0, "cobs %s: encoding (%zu bytes, want %zu)", name, en, wn);
    const int dn = filesvc_cobs_decode(want, wn, dec, sizeof dec);
    CHECK(dn == (int)n && memcmp(dec, in, n) == 0, "cobs %s: decoding (%d bytes, want %zu)", name, dn, n);
}

static void cobs_vectors(void)
{
    static const uint8_t i1[] = {0x00}, o1[] = {0x01, 0x01};
    static const uint8_t i2[] = {0x00, 0x00}, o2[] = {0x01, 0x01, 0x01};
    static const uint8_t i3[] = {0x00, 0x11, 0x00}, o3[] = {0x01, 0x02, 0x11, 0x01};
    static const uint8_t i4[] = {0x11, 0x22, 0x00, 0x33}, o4[] = {0x03, 0x11, 0x22, 0x02, 0x33};
    static const uint8_t i5[] = {0x11, 0x22, 0x33, 0x44}, o5[] = {0x05, 0x11, 0x22, 0x33, 0x44};
    static const uint8_t i6[] = {0x11, 0x00, 0x00, 0x00}, o6[] = {0x02, 0x11, 0x01, 0x01, 0x01};
    cobs_vector("00", i1, sizeof i1, o1, sizeof o1);
    cobs_vector("00 00", i2, sizeof i2, o2, sizeof o2);
    cobs_vector("00 11 00", i3, sizeof i3, o3, sizeof o3);
    cobs_vector("11 22 00 33", i4, sizeof i4, o4, sizeof o4);
    cobs_vector("11 22 33 44", i5, sizeof i5, o5, sizeof o5);
    cobs_vector("11 00 00 00", i6, sizeof i6, o6, sizeof o6);

    uint8_t in[300];
    uint8_t out[300];
    /* 01 02 ... FE -> FF 01 02 ... FE */
    for (int i = 0; i < 254; i++) {
        in[i] = (uint8_t)(i + 1);
    }
    out[0] = 0xFF;
    memcpy(out + 1, in, 254);
    cobs_vector("01..FE", in, 254, out, 255);
    /* 00 01 02 ... FE -> 01 FF 01 02 ... FE */
    in[0] = 0;
    for (int i = 1; i < 255; i++) {
        in[i] = (uint8_t)i;
    }
    out[0] = 0x01;
    out[1] = 0xFF;
    memcpy(out + 2, in + 1, 254);
    cobs_vector("00..FE", in, 255, out, 256);
    /* 01 02 ... FF -> FF 01 02 ... FE 02 FF */
    for (int i = 0; i < 255; i++) {
        in[i] = (uint8_t)(i + 1);
    }
    out[0] = 0xFF;
    memcpy(out + 1, in, 254);
    out[255] = 0x02;
    out[256] = 0xFF;
    cobs_vector("01..FF", in, 255, out, 257);
    /* 02 03 ... FF 00 -> FF 02 03 ... FF 01 01 */
    for (int i = 0; i < 254; i++) {
        in[i] = (uint8_t)(i + 2);
    }
    in[254] = 0;
    out[0] = 0xFF;
    memcpy(out + 1, in, 254);
    out[255] = 0x01;
    out[256] = 0x01;
    cobs_vector("02..FF 00", in, 255, out, 257);
    /* 03 04 ... FF 00 01 -> FE 03 04 ... FF 02 01 */
    for (int i = 0; i < 253; i++) {
        in[i] = (uint8_t)(i + 3);
    }
    in[253] = 0;
    in[254] = 1;
    out[0] = 0xFE;
    memcpy(out + 1, in, 253);
    out[254] = 0x02;
    out[255] = 0x01;
    cobs_vector("03..FF 00 01", in, 255, out, 256);

    static const uint8_t bad[] = {0x03, 0x11, 0x00, 0x22};
    uint8_t dec[16];
    CHECK(filesvc_cobs_decode(bad, sizeof bad, dec, sizeof dec) < 0, "cobs: a zero inside is refused");
    static const uint8_t short_[] = {0x05, 0x11};
    CHECK(filesvc_cobs_decode(short_, sizeof short_, dec, sizeof dec) < 0, "cobs: a short block is refused");
}

static void crc_vectors(void)
{
    CHECK(filesvc_crc32((const uint8_t *)"123456789", 9) == 0xCBF43926u, "crc32 check value");
    CHECK(filesvc_crc32((const uint8_t *)"", 0) == 0u, "crc32 of nothing");
}

static void frames(void)
{
    filesvc_reader_t *r = malloc(sizeof *r);
    uint8_t *wire = malloc(FILESVC_WIRE_MAX);
    uint8_t payload[FILESVC_DATA_MAX + 16];
    for (size_t i = 0; i < sizeof payload; i++) {
        payload[i] = (uint8_t)(i * 7);
    }
    filesvc_reader_init(r);
    /* Log text first: it holds no zero and must be skipped. */
    const char *log = "I (123) boot: hello\r\n";
    for (const char *p = log; *p; p++) {
        CHECK(!filesvc_reader_feed(r, (uint8_t)*p), "log text is not a frame");
    }
    const size_t n = filesvc_frame(FILESVC_READ | FILESVC_RESPONSE, 42, payload, sizeof payload, wire);
    CHECK(n > 0 && n <= FILESVC_WIRE_MAX, "frame fits the wire bound (%zu)", n);
    int got = 0;
    for (size_t i = 0; i < n; i++) {
        if (filesvc_reader_feed(r, wire[i])) {
            got++;
            CHECK(r->type == (FILESVC_READ | FILESVC_RESPONSE) && r->seq == 42, "type and seq");
            CHECK(r->payload_len == sizeof payload && memcmp(r->payload, payload, sizeof payload) == 0, "payload");
        }
    }
    CHECK(got == 1, "one frame (%d)", got);
    /* One bit changed: the CRC refuses it. */
    const size_t m = filesvc_frame(FILESVC_HELLO, 1, NULL, 0, wire);
    wire[3] ^= 0x01;
    got = 0;
    for (size_t i = 0; i < m; i++) {
        got += filesvc_reader_feed(r, wire[i]);
    }
    CHECK(got == 0, "a damaged frame is dropped");
    CHECK(filesvc_frame(1, 1, payload, FILESVC_BODY_MAX, wire) == 0, "an oversized payload is refused");
    free(r);
    free(wire);
}

static void paths(void)
{
    CHECK(filesvc_path_ok("apps/walkie.aeapp", false), "a plain path");
    CHECK(filesvc_path_ok("DCIM/2026 12/x y.jpg", false), "spaces");
    CHECK(filesvc_path_ok("", true) && !filesvc_path_ok("", false), "the root, only where allowed");
    const char *bad[] = {"/apps", "apps/", "apps//x", "..", "a/../b", "./a", "a/.", "a:b", "a\\b", "a*", "a?",
        "a\"b", "a<b", "a>b", "a|b", "a\tb"};
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        CHECK(!filesvc_path_ok(bad[i], true), "refused: %s", bad[i]);
    }
    char longp[FILESVC_PATH_MAX + 2];
    memset(longp, 'a', sizeof longp - 1);
    longp[sizeof longp - 1] = '\0';
    CHECK(!filesvc_path_ok(longp, false), "too long");
    CHECK(filesvc_path_ok(".hidden/a.txt", false), "a leading dot is a name, not '.'");
}

int main(void)
{
    cobs_vectors();
    crc_vectors();
    frames();
    paths();
    if (fails) {
        printf("filesvc_proto: %d FAILED\n", fails);
        return 1;
    }
    printf("filesvc_proto: COBS and CRC-32 reference vectors, framing and the path rule passed\n");
    return 0;
}
