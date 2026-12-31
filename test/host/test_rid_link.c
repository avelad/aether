/* Host test for the P4↔co-processor link: no SDIO, no C6, no board.
 *
 * The framing is the one piece of Phase 5 that can be finished and proven with
 * neither chip present, and it is also the piece that is most expensive to get
 * wrong: both firmwares have to agree bit for bit, and they are flashed
 * separately.
 *
 * TWO FOREIGN VECTORS carry this file, and they are the only checks here that
 * could catch a mistake made identically in the code and in the test:
 *
 *   - CRC-16/CCITT-FALSE over "123456789" is 0x29B1. That is the published
 *     check value for the algorithm, not something derived from this code.
 *   - The COBS encodings below are the canonical examples from the original
 *     Cheshire & Baker paper's table, transcribed by hand.
 *
 * Everything else is round-trip and negative control. The negative controls are
 * the point: a receiver that accepts a corrupted frame is worse than one that
 * accepts nothing, because the aircraft it invents look exactly like real ones.
 */
#include <stdio.h>
#include <string.h>

#include "rid_link.h"

static int fails;

#define CHECK(c, m)                    \
    do {                               \
        if (!(c)) {                    \
            printf("  FAIL: %s\n", m); \
            fails++;                   \
        }                              \
    } while (0)

static void ieq(long got, long want, const char *msg)
{
    if (got != want) {
        printf("  FAIL: %s -> %ld, want %ld\n", msg, got, want);
        fails++;
    }
}

static void beq(const uint8_t *got, const uint8_t *want, size_t n, const char *msg)
{
    if (memcmp(got, want, n) != 0) {
        printf("  FAIL: %s -> ", msg);
        for (size_t i = 0; i < n; i++) {
            printf("%02x ", got[i]);
        }
        printf("| want ");
        for (size_t i = 0; i < n; i++) {
            printf("%02x ", want[i]);
        }
        printf("\n");
        fails++;
    }
}

/* --- the published CRC check value -------------------------------------- */

static void test_crc(void)
{
    printf("crc:\n");
    const uint8_t check[] = "123456789";
    ieq(rid_link_crc16(check, 9), 0x29B1, "CRC-16/CCITT-FALSE published check value");

    /* Not a vector, but the property that matters on a wire: a single flipped
     * bit anywhere must change it. */
    uint8_t a[] = {0x01, 0x02, 0x03, 0x04};
    uint8_t b[] = {0x01, 0x02, 0x03, 0x05};
    CHECK(rid_link_crc16(a, 4) != rid_link_crc16(b, 4), "one changed byte changes the CRC");

    /* An empty message still has a defined CRC — the init value. A framer that
     * special-cases zero length is a framer with an untested branch. */
    ieq(rid_link_crc16(a, 0), 0xFFFF, "empty input is the init value");
}

/* --- the canonical COBS table ------------------------------------------- */

static void cobs_case(const uint8_t *in, size_t n, const uint8_t *want, size_t wn, const char *name)
{
    uint8_t enc[512], dec[512];
    const size_t e = rid_link_cobs_encode(in, n, enc, sizeof enc);
    ieq((long)e, (long)wn, name);
    if (e == wn) {
        beq(enc, want, wn, name);
    }

    const size_t d = rid_link_cobs_decode(enc, e, dec, sizeof dec);
    ieq((long)d, (long)n, "round trip length");
    if (d == n && n) {
        beq(dec, in, n, "round trip bytes");
    }

    /* The property the whole scheme rests on. If a zero survives encoding, the
     * delimiter is not unique and every frame boundary is a guess. */
    for (size_t i = 0; i < e; i++) {
        if (enc[i] == 0) {
            printf("  FAIL: %s emitted a zero at %zu\n", name, i);
            fails++;
            break;
        }
    }
}

static void test_cobs_vectors(void)
{
    printf("cobs (paper's table):\n");

    const uint8_t i1[] = {0x00};
    const uint8_t o1[] = {0x01, 0x01};
    cobs_case(i1, 1, o1, 2, "single zero");

    const uint8_t i2[] = {0x00, 0x00};
    const uint8_t o2[] = {0x01, 0x01, 0x01};
    cobs_case(i2, 2, o2, 3, "two zeros");

    const uint8_t i3[] = {0x11, 0x22, 0x00, 0x33};
    const uint8_t o3[] = {0x03, 0x11, 0x22, 0x02, 0x33};
    cobs_case(i3, 4, o3, 5, "zero in the middle");

    const uint8_t i4[] = {0x11, 0x22, 0x33, 0x44};
    const uint8_t o4[] = {0x05, 0x11, 0x22, 0x33, 0x44};
    cobs_case(i4, 4, o4, 5, "no zeros at all");

    const uint8_t i5[] = {0x11, 0x00, 0x00, 0x00};
    const uint8_t o5[] = {0x02, 0x11, 0x01, 0x01, 0x01};
    cobs_case(i5, 4, o5, 5, "trailing zeros");

    /* The 254-byte group boundary — the branch that closes a full group without
     * consuming an input byte. Encoders that skip it are correct for every
     * short payload and wrong for exactly this one. */
    uint8_t big[254], want[255];
    for (int i = 0; i < 254; i++) {
        big[i] = (uint8_t)(i + 1);
    }
    want[0] = 0xFF;
    memcpy(want + 1, big, 254);
    cobs_case(big, 254, want, 255, "254 non-zero bytes");

    /* One past it, so a second group has to open. */
    uint8_t big2[255], want2[257];
    for (int i = 0; i < 255; i++) {
        big2[i] = (uint8_t)(i + 1);
    }
    want2[0] = 0xFF;
    memcpy(want2 + 1, big2, 254);
    want2[255] = 0x02;
    want2[256] = big2[254];
    cobs_case(big2, 255, want2, 257, "255 non-zero bytes");
}

static void test_cobs_hostile(void)
{
    printf("cobs (refusals):\n");
    uint8_t out[512];

    /* A code byte pointing past the end. This is what a truncated frame looks
     * like, and a decoder that trusts it reads off the buffer. Under ASan this
     * check is the difference between a test and a demonstration. */
    const uint8_t past[] = {0x05, 0x11, 0x22};
    ieq((long)rid_link_cobs_decode(past, 3, out, sizeof out), 0, "code runs past the end");

    /* A zero inside the payload cannot be valid: the encoder never emits one. */
    const uint8_t zero[] = {0x03, 0x11, 0x00};
    ieq((long)rid_link_cobs_decode(zero, 3, out, sizeof out), 0, "zero byte in COBS data");

    /* Output that will not fit must be refused, not truncated. */
    const uint8_t four[] = {0x05, 0x11, 0x22, 0x33, 0x44};
    ieq((long)rid_link_cobs_decode(four, 5, out, 2), 0, "decode into too small a buffer");
    ieq((long)rid_link_cobs_encode(four, 5, out, 3), 0, "encode into too small a buffer");
}

/* --- whole frames, a byte at a time ------------------------------------- */

/* Push a buffer through the receiver and report how many frames came out. */
static int feed(rid_link_rx_t *rx, const uint8_t *buf, size_t n, rid_link_hdr_t *hdr, uint8_t *body)
{
    int got = 0;
    for (size_t i = 0; i < n; i++) {
        if (rid_link_rx_byte(rx, buf[i], hdr, body)) {
            got++;
        }
    }
    return got;
}

static void test_frame_roundtrip(void)
{
    uint8_t scratch[RID_LINK_PAYLOAD_MAX];
    printf("frames:\n");
    const uint8_t odid[] = {0x0D, 0x00, 0x11, 0x22, 0x33, 0x00, 0x00, 0xAF};
    uint8_t frame[RID_LINK_FRAME_MAX];

    const size_t n =
        rid_link_frame(RID_LINK_MSG_ODID, 7, odid, sizeof odid, frame, sizeof frame, scratch, sizeof scratch);
    CHECK(n > 0, "a frame was built");
    ieq(frame[n - 1], 0x00, "frame ends with the delimiter");
    for (size_t i = 0; i < n - 1; i++) {
        if (frame[i] == 0) {
            printf("  FAIL: zero inside the frame at %zu\n", i);
            fails++;
            break;
        }
    }

    rid_link_rx_t rx;
    rid_link_hdr_t hdr;
    uint8_t body[RID_LINK_PAYLOAD_MAX];
    rid_link_rx_init(&rx);

    ieq(feed(&rx, frame, n, &hdr, body), 1, "one frame in, one frame out");
    ieq(hdr.version, RID_LINK_VERSION, "version");
    ieq(hdr.type, RID_LINK_MSG_ODID, "type");
    ieq(hdr.seq, 7, "seq");
    ieq(hdr.len, sizeof odid, "length");
    beq(body, odid, sizeof odid, "body survived the round trip");

    /* A message with no body at all — MODE_GET is exactly that. */
    const size_t z =
        rid_link_frame(RID_LINK_MSG_MODE_GET, 0, NULL, 0, frame, sizeof frame, scratch, sizeof scratch);
    CHECK(z > 0, "an empty-bodied frame was built");
    rid_link_rx_init(&rx);
    ieq(feed(&rx, frame, z, &hdr, body), 1, "empty body decodes");
    ieq(hdr.len, 0, "empty body has length 0");

    /* And the largest one that fits, since that is the boundary the buffer
     * sizes were chosen for. */
    uint8_t max[RID_LINK_PAYLOAD_MAX - RID_LINK_HDR_LEN - 2];
    for (size_t i = 0; i < sizeof max; i++) {
        max[i] = (uint8_t)(i | 1);  /* no zeros */
    }
    const size_t m = rid_link_frame(
        RID_LINK_MSG_WIFI_OBS, 1, max, sizeof max, frame, sizeof frame, scratch, sizeof scratch);
    CHECK(m > 0, "the largest payload still fits in a frame");
    rid_link_rx_init(&rx);
    ieq(feed(&rx, frame, m, &hdr, body), 1, "largest payload decodes");
    beq(body, max, sizeof max, "largest payload survived");

    /* One byte more must be refused rather than silently truncated. */
    uint8_t over[RID_LINK_PAYLOAD_MAX];
    ieq((long)rid_link_frame(
            RID_LINK_MSG_WIFI_OBS, 1, over, sizeof max + 1, frame, sizeof frame, scratch, sizeof scratch),
        0, "an over-long body is refused");
}

static void test_frame_refusals(void)
{
    uint8_t scratch[RID_LINK_PAYLOAD_MAX];
    printf("frames (refusals):\n");
    const uint8_t body_in[] = {0xAA, 0xBB, 0xCC, 0xDD};
    uint8_t frame[RID_LINK_FRAME_MAX];
    rid_link_rx_t rx;
    rid_link_hdr_t hdr;
    uint8_t body[RID_LINK_PAYLOAD_MAX];

    const size_t n = rid_link_frame(
        RID_LINK_MSG_BLE_OBS, 3, body_in, sizeof body_in, frame, sizeof frame, scratch, sizeof scratch);

    /* Corruption in the middle: the CRC must catch it. Flipping a bit rather
     * than replacing a byte, because that is what a marginal wire does. */
    for (size_t i = 0; i + 1 < n; i++) {
        uint8_t bad[RID_LINK_FRAME_MAX];
        memcpy(bad, frame, n);
        bad[i] ^= 0x01;
        if (bad[i] == 0) {
            continue;          /* that would make it a delimiter */
        }
        rid_link_rx_init(&rx);
        if (feed(&rx, bad, n, &hdr, body) != 0) {
            printf("  FAIL: a frame with byte %zu corrupted was accepted\n", i);
            fails++;
        }
    }
    printf("  (every single-bit corruption refused)\n");

    /* A frame from a co-processor speaking another version. */
    uint8_t old[RID_LINK_FRAME_MAX];
    {
        uint8_t raw[16];
        raw[0] = RID_LINK_VERSION + 1;
        raw[1] = RID_LINK_MSG_ODID;
        raw[2] = 0;
        raw[3] = 2;
        raw[4] = 0x11;
        raw[5] = 0x22;
        const uint16_t crc = rid_link_crc16(raw, 6);
        raw[6] = (uint8_t)(crc >> 8);
        raw[7] = (uint8_t)(crc & 0xFF);
        const size_t e = rid_link_cobs_encode(raw, 8, old, sizeof old - 1);
        old[e] = 0;
        rid_link_rx_init(&rx);
        ieq(feed(&rx, old, e + 1, &hdr, body), 0, "a frame with a future version is refused");
        ieq(rx.bad_ver, 1, "and counted as a version mismatch, not a CRC error");
    }

    /* A length field that disagrees with what arrived. The CRC is recomputed
     * so it stays valid — this is the case a CRC alone does NOT catch, which is
     * exactly why the check exists. */
    {
        uint8_t raw[16];
        raw[0] = RID_LINK_VERSION;
        raw[1] = RID_LINK_MSG_ODID;
        raw[2] = 0;
        raw[3] = 9;                     /* claims 9, carries 2 */
        raw[4] = 0x11;
        raw[5] = 0x22;
        const uint16_t crc = rid_link_crc16(raw, 6);
        raw[6] = (uint8_t)(crc >> 8);
        raw[7] = (uint8_t)(crc & 0xFF);
        uint8_t lie[RID_LINK_FRAME_MAX];
        const size_t e = rid_link_cobs_encode(raw, 8, lie, sizeof lie - 1);
        lie[e] = 0;
        rid_link_rx_init(&rx);
        ieq(feed(&rx, lie, e + 1, &hdr, body), 0, "a lying length field is refused");
    }

    /* Noise, then good frames. A receiver that cannot resynchronise dies at the
     * first glitch and stays dead — but resynchronisation happens ON a
     * delimiter and nowhere else, so noise carrying none of its own MERGES with
     * the frame behind it and costs exactly that one frame. That is the real
     * contract and it is worth writing down: "one frame lost per burst of
     * noise", not "no frames lost". */
    {
        rid_link_rx_init(&rx);
        const uint8_t noise[] = {0x7F, 0x12, 0x99, 0xA0, 0x03};
        feed(&rx, noise, sizeof noise, &hdr, body);
        ieq(feed(&rx, frame, n, &hdr, body), 0, "noise swallows the frame it ran into");
        ieq(feed(&rx, frame, n, &hdr, body), 1, "and the next one arrives");
        ieq(hdr.seq, 3, "with the right contents");

        /* Noise that does contain a delimiter costs nothing at all. */
        rid_link_rx_init(&rx);
        const uint8_t bounded[] = {0x7F, 0x12, 0x99, 0x00};
        feed(&rx, bounded, sizeof bounded, &hdr, body);
        ieq(feed(&rx, frame, n, &hdr, body), 1, "delimited noise costs no frame");
    }

    /* Back-to-back delimiters, which an idle line produces. Not an error and
     * not a frame. */
    {
        rid_link_rx_init(&rx);
        const uint8_t idle[] = {0x00, 0x00, 0x00};
        ieq(feed(&rx, idle, sizeof idle, &hdr, body), 0, "idle delimiters yield nothing");
        ieq(rx.bad_cobs, 0, "and are not counted as errors");
        ieq(feed(&rx, frame, n, &hdr, body), 1, "a frame after idle still arrives");
    }

    /* A frame longer than the buffer. The next one must still be found: the
     * failure mode being guarded against is treating the tail of an over-long
     * frame as the head of the next. */
    {
        rid_link_rx_init(&rx);
        uint8_t flood[RID_LINK_FRAME_MAX * 2];
        memset(flood, 0x5A, sizeof flood);
        ieq(feed(&rx, flood, sizeof flood, &hdr, body), 0, "an over-long frame yields nothing");
        const uint8_t delim = 0;
        rid_link_rx_byte(&rx, delim, &hdr, body);
        ieq(rx.overruns, 1, "and is counted as an overrun");
        ieq(feed(&rx, frame, n, &hdr, body), 1, "the frame after an overrun still arrives");
    }
}

/* --- STATUS: what the P4 is not allowed to assume ------------------------ */

static void test_status(void)
{
    uint8_t scratch[RID_LINK_PAYLOAD_MAX];
    printf("status:\n");
    const rid_link_status_t air = {
        .chip = RID_LINK_CHIP_C5,
        .mode = RID_LINK_MODE_RID_SCAN,
        .bands = RID_LINK_BAND_2G4 | RID_LINK_BAND_5G,
        .radios = RID_LINK_RADIO_BLE | RID_LINK_RADIO_WIFI,
        .uptime_s = 0x01020304,
        .ble_heard = 4000,
        .ble_dropped = 123456,
        .wifi_heard = 77,
        .wifi_dropped = 909,
    };
    uint8_t buf[RID_LINK_STATUS_MAX];
    ieq((long)rid_link_status_encode(&air, buf, sizeof buf), RID_LINK_STATUS_MAX, "encoded");

    /* The wire order is little-endian and is checked here byte by byte, not by
     * round-tripping: a round trip passes just as happily if both ends are
     * wrong together, and the other end of this wire is a different chip. */
    ieq(buf[4], 0x04, "uptime byte 0 is the low byte");
    ieq(buf[5], 0x03, "uptime byte 1");
    ieq(buf[6], 0x02, "uptime byte 2");
    ieq(buf[7], 0x01, "uptime byte 3 is the high byte");

    rid_link_status_t got;
    CHECK(rid_link_status_decode(buf, sizeof buf, &got), "decoded");
    ieq(got.chip, RID_LINK_CHIP_C5, "chip");
    ieq(got.bands, RID_LINK_BAND_2G4 | RID_LINK_BAND_5G, "bands");
    ieq((long)got.uptime_s, 0x01020304, "uptime");
    ieq((long)got.ble_dropped, 123456, "drop count survives");

    /* THE TWO RADIOS ARE COUNTED APART. One pair of numbers could not say
     * whether the Wi-Fi half was hearing anything, and BLE's drop rate in a
     * busy street reads exactly like a Wi-Fi capture forwarding nothing. */
    ieq((long)got.wifi_heard, 77, "the Wi-Fi half is counted separately");
    ieq((long)got.wifi_dropped, 909, "and so is what it dropped");
    ieq(got.radios, RID_LINK_RADIO_BLE | RID_LINK_RADIO_WIFI, "both radios declared");
    CHECK(got.per_radio, "this record carries per-radio counters");

    /* The base board says 2.4 only, and that has to be distinguishable from
     * "AIR with nothing on 5 GHz" — the whole reason this is reported. */
    const rid_link_status_t base = {.chip = RID_LINK_CHIP_C6, .bands = RID_LINK_BAND_2G4};
    rid_link_status_encode(&base, buf, sizeof buf);
    CHECK(rid_link_status_decode(buf, sizeof buf, &got), "base decoded");
    CHECK((got.bands & RID_LINK_BAND_5G) == 0, "the base board does not claim 5 GHz");

    /* Short is refused; longer is accepted, because a newer co-processor
     * appending a field must not become a flag day for two separately flashed
     * chips. */
    CHECK(!rid_link_status_decode(buf, RID_LINK_STATUS_LEN - 1, &got), "a truncated status is refused");
    uint8_t longer[RID_LINK_STATUS_MAX + 4] = {0};
    memcpy(longer, buf, RID_LINK_STATUS_MAX);
    CHECK(rid_link_status_decode(longer, sizeof longer, &got), "a longer status is accepted");
    ieq(got.chip, RID_LINK_CHIP_C6, "and reads the fields it knows");

    /* THE SHORT FORM IS AN OLDER CO-PROCESSOR, and the P4 meets one every time
     * an update is pending -- including the update that would fix it. It must
     * read what is there and say that the rest is ABSENT, not zero: a Wi-Fi
     * count of nought would otherwise be indistinguishable from a chip that
     * has no idea what Wi-Fi is. */
    uint8_t old16[RID_LINK_STATUS_LEN];
    memcpy(old16, buf, RID_LINK_STATUS_LEN);
    old16[3] = 0;                       /* the reserved byte, version 1's spot */
    CHECK(rid_link_status_decode(old16, sizeof old16, &got), "the old 16-byte status still decodes");
    ieq(got.chip, RID_LINK_CHIP_C6, "and its fields are read");
    CHECK(!got.per_radio, "but it does not claim per-radio counters");
    ieq((long)got.wifi_heard, 0, "the absent counters are zero");
    ieq(got.radios, 0, "and no radio is declared");

    /* THE CAPABILITY BYTE IS BYTE 28, and a 28-byte record (the image before
     * it) says nothing about it rather than claiming no capability by accident
     * of a short read. */
    const rid_link_status_t sdr = {.chip = RID_LINK_CHIP_C6, .features = RID_LINK_FEAT_SDR};
    ieq((long)rid_link_status_encode(&sdr, buf, sizeof buf), 29, "the record is 29 bytes");
    ieq(buf[28], 0x01, "the SDR capability is bit 0 of byte 28");
    CHECK(rid_link_status_decode(buf, 29, &got) && got.features == RID_LINK_FEAT_SDR, "and decodes");
    CHECK(rid_link_status_decode(buf, 28, &got) && got.features == 0, "a 28-byte record has no capabilities");

    /* And through a real frame, since that is how it actually travels. */
    uint8_t frame[RID_LINK_FRAME_MAX], body[RID_LINK_PAYLOAD_MAX];
    rid_link_status_encode(&air, buf, sizeof buf);
    const size_t n =
        rid_link_frame(RID_LINK_MSG_STATUS, 0, buf, sizeof buf, frame, sizeof frame, scratch, sizeof scratch);
    rid_link_rx_t rx;
    rid_link_hdr_t hdr;
    rid_link_rx_init(&rx);
    ieq(feed(&rx, frame, n, &hdr, body), 1, "status survives a frame");
    ieq(hdr.type, RID_LINK_MSG_STATUS, "as a STATUS frame");
    CHECK(rid_link_status_decode(body, hdr.len, &got), "and decodes out of it");
    ieq(got.chip, RID_LINK_CHIP_C5, "still a C5 at the other end");
}

static void test_ble_obs(void)
{
    uint8_t scratch[RID_LINK_PAYLOAD_MAX];
    uint8_t buf[RID_LINK_PAYLOAD_MAX];
    rid_link_ble_obs_t o = {
        .addr = {0xC0, 0xFF, 0xEE, 0x00, 0x11, 0x22},
        .addr_type = 1,
        .rssi = -73,
        .flags = RID_LINK_BLE_F_EXTENDED | RID_LINK_BLE_F_CODED,
        .adv_len = 5,
        .adv = {0x02, 0x01, 0x06, 0xAB, 0xCD},
    };

    const size_t n = rid_link_ble_obs_encode(&o, buf, sizeof buf);
    ieq((int)n, RID_LINK_BLE_OBS_HDR + 5, "an observation encodes to header plus payload");

    rid_link_ble_obs_t got;
    CHECK(rid_link_ble_obs_decode(buf, n, &got), "and decodes again");
    CHECK(memcmp(got.addr, o.addr, 6) == 0, "the address survives");
    ieq(got.rssi, -73, "a negative RSSI stays negative");
    ieq(got.flags, o.flags, "the flags survive");
    ieq(got.adv_len, 5, "the payload length survives");
    CHECK(memcmp(got.adv, o.adv, 5) == 0, "and so do its bytes");

    /* An advertisement with nothing in it is a real thing to hear. */
    rid_link_ble_obs_t empty = {.adv_len = 0};
    ieq((int)rid_link_ble_obs_encode(&empty, buf, sizeof buf), RID_LINK_BLE_OBS_HDR,
        "an empty advertisement is still a sighting");

    /* The biggest that fits, and one past it. */
    rid_link_ble_obs_t big = {.adv_len = RID_LINK_BLE_ADV_MAX};
    CHECK(rid_link_ble_obs_encode(&big, buf, sizeof buf) != 0, "the largest payload fits");
    big.adv_len = RID_LINK_BLE_ADV_MAX + 1;
    ieq((int)rid_link_ble_obs_encode(&big, buf, sizeof buf), 0, "one byte more is refused, not truncated");

    /* HOSTILE: the length byte says more than the record carries. Trusting it
     * reads past the frame -- exactly the shape of bug the framer's own length
     * checks exist to stop. */
    uint8_t lying[RID_LINK_BLE_OBS_HDR + 2] = {0};
    lying[9] = 200;
    CHECK(!rid_link_ble_obs_decode(lying, sizeof lying, &got), "a length longer than the record is refused");
    lying[9] = 255;
    CHECK(!rid_link_ble_obs_decode(lying, sizeof lying, &got), "and so is one longer than any record");
    CHECK(!rid_link_ble_obs_decode(lying, 3, &got), "a truncated header is refused");

    /* Through a real frame, since that is how it travels. */
    uint8_t frame[RID_LINK_FRAME_MAX], body[RID_LINK_PAYLOAD_MAX];
    const size_t enc = rid_link_ble_obs_encode(&o, buf, sizeof buf);
    const size_t fn =
        rid_link_frame(RID_LINK_MSG_BLE_OBS, 7, buf, enc, frame, sizeof frame, scratch, sizeof scratch);
    rid_link_rx_t rx;
    rid_link_hdr_t hdr;
    rid_link_rx_init(&rx);
    ieq(feed(&rx, frame, fn, &hdr, body), 1, "an observation survives a frame");
    ieq(hdr.type, RID_LINK_MSG_BLE_OBS, "as a BLE_OBS frame");
    CHECK(rid_link_ble_obs_decode(body, hdr.len, &got), "and decodes out of it");
    ieq(got.rssi, -73, "with its RSSI intact");
}

static void test_wifi_obs(void)
{
    uint8_t buf[RID_LINK_PAYLOAD_MAX];
    rid_link_wifi_obs_t o = {
        .bssid = {0xDE, 0xAD, 0xBE, 0xEF, 0x00, 0x01},
        .rssi = -58,
        .channel = 11,
        .band = 1,
        .auth = RID_LINK_AUTH_WPA2_WPA3_PSK,
        .phy = 0x0D,
        .sec = 2,
        .width_mhz = 80,
        .hidden = false,
        .ssid_len = 7,
    };
    memcpy(o.ssid, "MiCasa5", 7);

    const size_t n = rid_link_wifi_obs_encode(&o, buf, sizeof buf);
    ieq((int)n, RID_LINK_WIFI_OBS_HDR + 7, "a network encodes to header plus its name");

    rid_link_wifi_obs_t got;
    CHECK(rid_link_wifi_obs_decode(buf, n, &got), "and decodes again");
    CHECK(memcmp(got.bssid, o.bssid, 6) == 0, "the BSSID survives");
    ieq(got.rssi, -58, "a negative RSSI stays negative");
    ieq(got.channel, 11, "the channel survives");
    ieq(got.auth, RID_LINK_AUTH_WPA2_WPA3_PSK, "so does the security");
    ieq((int)got.width_mhz, 80, "and a width that does not fit in a byte");
    ieq(got.ssid_len, 7, "the name length survives");
    CHECK(memcmp(got.ssid, "MiCasa5", 7) == 0, "and the name itself");

    /* Hidden: no name at all, and that is a fact rather than a missing field. */
    rid_link_wifi_obs_t h = {.hidden = true, .ssid_len = 0};
    const size_t hn = rid_link_wifi_obs_encode(&h, buf, sizeof buf);
    ieq((int)hn, RID_LINK_WIFI_OBS_HDR, "a hidden network is header only");
    CHECK(rid_link_wifi_obs_decode(buf, hn, &got), "and decodes");
    CHECK(got.hidden, "still hidden at the other end");
    ieq(got.ssid_len, 0, "with no name");

    /* A 32-byte SSID is legal; 33 is not a long name, it is a bad record. */
    rid_link_wifi_obs_t big = {.ssid_len = RID_LINK_SSID_MAX};
    CHECK(rid_link_wifi_obs_encode(&big, buf, sizeof buf) != 0, "32 bytes of name fits");
    big.ssid_len = RID_LINK_SSID_MAX + 1;
    ieq((int)rid_link_wifi_obs_encode(&big, buf, sizeof buf), 0, "one more is refused, not truncated");

    /* HOSTILE: a length byte longer than the record. */
    uint8_t lying[RID_LINK_WIFI_OBS_HDR + 2] = {0};
    lying[15] = 32;
    CHECK(!rid_link_wifi_obs_decode(lying, sizeof lying, &got), "a name longer than the record is refused");
    lying[15] = 200;
    CHECK(!rid_link_wifi_obs_decode(lying, sizeof lying, &got), "and one longer than any record");
    CHECK(!rid_link_wifi_obs_decode(lying, 4, &got), "a truncated header is refused");
}

static void test_odid_msg(void)
{
    uint8_t buf[RID_LINK_PAYLOAD_MAX];
    rid_link_odid_t o = {
        .addr = {0x02, 0x11, 0x22, 0x33, 0x44, 0x55},
        .rssi = -80,
        .tech = 2 /* ODID_TECH_WIFI_BEACON */,
        .channel = 6,
        .len = 25,
    };
    for (int i = 0; i < 25; i++) {
        o.data[i] = (uint8_t)i;
    }

    const size_t n = rid_link_odid_encode(&o, buf, sizeof buf);
    ieq((int)n, RID_LINK_ODID_HDR + 25, "a container encodes to header plus payload");

    rid_link_odid_t got;
    CHECK(rid_link_odid_decode(buf, n, &got), "and decodes again");
    ieq(got.tech, 2, "the transport survives");
    ieq(got.channel, 6, "the channel survives");
    ieq(got.len, 25, "one ODID message is 25 bytes");
    CHECK(memcmp(got.data, o.data, 25) == 0, "and its bytes are untouched");

    /* A pack of nine messages is what a busy aircraft sends. */
    rid_link_odid_t pack = {.len = 25 * 9 + 1};
    CHECK(rid_link_odid_encode(&pack, buf, sizeof buf) != 0, "a nine-message pack still fits a frame");

    rid_link_odid_t over = {.len = RID_LINK_ODID_MAX + 1};
    ieq((int)rid_link_odid_encode(&over, buf, sizeof buf), 0, "past the frame is refused");

    uint8_t lying[RID_LINK_ODID_HDR + 1] = {0};
    lying[9] = 240;
    CHECK(!rid_link_odid_decode(lying, sizeof lying, &got), "a length longer than the record is refused");
}

/* --- a piece of a GATT walk ---------------------------------------------
 *
 * The other bodies in this file carry numbers a radio produced. This one
 * carries TEXT A STRANGER'S DEVICE CHOSE — a model number, a manufacturer
 * name, the reason a read was refused — which is the same class of input as an
 * advertisement and gets the same treatment: the length byte on the wire is a
 * claim, and the frame is the only thing that knows the truth.
 */
static void test_gatt_record(void)
{
    uint8_t buf[RID_LINK_PAYLOAD_MAX];
    rid_link_gatt_t g = {
        .seq = 7,
        .kind = RID_LINK_GATT_VAL,
        .a = 3,
        .b = RID_LINK_GATT_V_HAS,
        .len = 11,
    };
    memcpy(g.text, "SM-R177NZKA", 11);

    const size_t n = rid_link_gatt_encode(&g, buf, sizeof buf);
    ieq((int)n, RID_LINK_GATT_HDR + 11, "a record encodes to header plus text");

    rid_link_gatt_t got;
    CHECK(rid_link_gatt_decode(buf, n, &got), "and decodes again");
    ieq(got.seq, 7,
        "the sequence number survives — a walk's answers must not "
        "land in the next walk's device");
    ieq(got.kind, RID_LINK_GATT_VAL, "the kind survives");
    ieq(got.a, 3, "and which characteristic it belongs to");
    ieq(got.b, RID_LINK_GATT_V_HAS, "and that the read succeeded");
    ieq(got.len, 11, "the text length survives");
    CHECK(memcmp(got.text, "SM-R177NZKA", 11) == 0, "and its bytes are untouched");

    /* No terminator on the wire, so nothing may depend on one. A device that
     * answers with a NUL in the middle of its model number is answering
     * badly, not attacking, and the record must still come back whole. */
    rid_link_gatt_t nul = {.seq = 1, .kind = RID_LINK_GATT_VAL, .len = 5};
    memcpy(nul.text, "ab\0cd", 5);
    const size_t nn = rid_link_gatt_encode(&nul, buf, sizeof buf);
    CHECK(rid_link_gatt_decode(buf, nn, &got), "an embedded NUL decodes");
    ieq(got.len, 5, "and does not shorten the record");
    CHECK(memcmp(got.text, "ab\0cd", 5) == 0, "and the bytes after it survive");

    /* The failure text is the longest thing that travels this way. */
    rid_link_gatt_t full = {.kind = RID_LINK_GATT_STATE,
        .a = 6 /* GATT_FAILED */,
        .b = 6 /* GATT_ERR_AUTH */,
        .len = RID_LINK_GATT_TEXT_MAX};
    memset(full.text, 'x', RID_LINK_GATT_TEXT_MAX);
    ieq((int)rid_link_gatt_encode(&full, buf, sizeof buf), RID_LINK_GATT_HDR + RID_LINK_GATT_TEXT_MAX,
        "a full-length text fits");
    CHECK(RID_LINK_GATT_HDR + RID_LINK_GATT_TEXT_MAX <= RID_LINK_PAYLOAD_MAX,
        "and fits a frame with room to spare");

    rid_link_gatt_t over = {.len = RID_LINK_GATT_TEXT_MAX + 1};
    ieq((int)rid_link_gatt_encode(&over, buf, sizeof buf), 0, "past the buffer is refused");
    ieq((int)rid_link_gatt_encode(&g, buf, n - 1), 0, "so is a cap one byte short");

    /* --- and now the hostile side ------------------------------------- */
    uint8_t lying[RID_LINK_GATT_HDR + 2] = {0};
    lying[5] = 32;
    CHECK(!rid_link_gatt_decode(lying, sizeof lying, &got), "a text longer than the record is refused");
    lying[5] = 255;
    CHECK(!rid_link_gatt_decode(lying, sizeof lying, &got), "and one longer than any record");
    CHECK(!rid_link_gatt_decode(lying, 5, &got), "a truncated header is refused");
    CHECK(!rid_link_gatt_decode(NULL, 40, &got), "and no record at all");

    /* A header with no text is a legitimate record: STATE carries its meaning
     * in `a` and `b`, and most states have nothing to say beyond that. */
    uint8_t bare[RID_LINK_GATT_HDR] = {9, RID_LINK_GATT_STATE, 1, 0, 0, 0};
    CHECK(rid_link_gatt_decode(bare, sizeof bare, &got), "a bare header decodes");
    ieq(got.a, 1 /* GATT_CONNECTING */, "carrying only its state");
    ieq(got.len, 0, "and no text");

    /* Trailing bytes are ignored rather than fatal — the record says how long
     * it is, and a frame that carries more is not this decoder's problem. */
    uint8_t extra[RID_LINK_GATT_HDR + 4] = {1, RID_LINK_GATT_SVC, 0, 0, 0, 2, 'o', 'k', 0xFF, 0xFF};
    CHECK(rid_link_gatt_decode(extra, sizeof extra, &got), "trailing bytes are ignored");
    ieq(got.len, 2, "and do not lengthen the text");
    CHECK(memcmp(got.text, "ok", 2) == 0, "which stays what it was");
}

/* --- version 1, readable ------------------------------------------------
 *
 * The co-processor cannot be reflashed except THROUGH this link, so a receiver
 * that refuses the other side's version turns a mismatched pair into a USB-TTL
 * adapter and two buttons on a device that may not be near a desk. Version 1's
 * four-byte header with an eight-bit length is therefore parsed, and this is
 * the test that says so — because "it is compatible" is exactly the kind of
 * claim that quietly stops being true.
 */
static void test_legacy_version(void)
{
    printf("version 1, which is a repair path and not politeness\n");

    /* Hand-built: nothing here emits version 1, so it has to be forged.
     * version(1) type(1) seq(1) len(1) then the body, then the CRC. */
    uint8_t raw[16];
    raw[0] = RID_LINK_VERSION_V1;
    raw[1] = RID_LINK_MSG_PING;
    raw[2] = 42;
    raw[3] = 3;
    raw[4] = 0xAA;
    raw[5] = 0xBB;
    raw[6] = 0xCC;
    const size_t n = RID_LINK_HDR_LEN_V1 + 3;
    const uint16_t crc = rid_link_crc16(raw, n);
    raw[n] = (uint8_t)(crc >> 8);
    raw[n + 1] = (uint8_t)(crc & 0xFF);

    uint8_t frame[RID_LINK_FRAME_MAX];
    const size_t enc = rid_link_cobs_encode(raw, n + 2, frame, sizeof frame - 1);
    frame[enc] = 0x00;

    rid_link_rx_t rx;
    rid_link_hdr_t hdr;
    uint8_t body[RID_LINK_PAYLOAD_MAX];
    rid_link_rx_init(&rx);
    ieq(feed(&rx, frame, enc + 1, &hdr, body), 1, "a version 1 frame still decodes");
    ieq(hdr.version, RID_LINK_VERSION_V1, "and says which version it was");
    ieq(hdr.type, RID_LINK_MSG_PING, "the type is read from the right offset");
    ieq(hdr.seq, 42, "and so is the sequence");
    ieq(hdr.len, 3, "an eight-bit length, read as eight bits");
    CHECK(body[0] == 0xAA && body[1] == 0xBB && body[2] == 0xCC, "and the body survives");

    /* A version nobody has ever emitted is still refused: this is a repair
     * path for one known predecessor, not an invitation to guess. */
    raw[0] = 99;
    const uint16_t c2 = rid_link_crc16(raw, n);
    raw[n] = (uint8_t)(c2 >> 8);
    raw[n + 1] = (uint8_t)(c2 & 0xFF);
    const size_t e2 = rid_link_cobs_encode(raw, n + 2, frame, sizeof frame - 1);
    frame[e2] = 0x00;
    rid_link_rx_init(&rx);
    ieq(feed(&rx, frame, e2 + 1, &hdr, body), 0, "an unknown version is refused");
    ieq((long)rx.bad_ver, 1, "and counted as a version mismatch");
}

/* THE BLOCK DECODER MUST BE THE BYTE DECODER, EXACTLY.
 *
 * rid_link_rx_block() exists only to avoid a call per byte; the instant it
 * decides anything differently -- one frame more, one counter off, one byte of
 * body -- it is a second protocol implementation and the two chips are running
 * different ones. So this feeds identical bytes to both and compares the whole
 * SEQUENCE of frames plus every counter, over inputs chosen to land on the
 * edges: empty runs, runs of delimiters, a truncated frame, garbage, and a
 * frame split across every possible block boundary.
 */
#define CAP_FRAMES 8

typedef struct {
    int n;
    rid_link_hdr_t hdr[CAP_FRAMES];
    uint8_t body[CAP_FRAMES][700];
} caught_t;

static void catch_frame(caught_t *c, const rid_link_hdr_t *h, const uint8_t *b)
{
    if (c->n >= CAP_FRAMES) {
        c->n++;
        return;
    }
    c->hdr[c->n] = *h;
    if (h->len && h->len <= sizeof c->body[0]) {
        memcpy(c->body[c->n], b, h->len);
    }
    c->n++;
}

static void feed_byte_at_a_time(const uint8_t *buf, size_t n, rid_link_rx_t *rx, caught_t *c)
{
    rid_link_hdr_t h;
    static uint8_t b[RID_LINK_PAYLOAD_MAX];
    for (size_t i = 0; i < n; i++) {
        if (rid_link_rx_byte(rx, buf[i], &h, b)) {
            catch_frame(c, &h, b);
        }
    }
}

static void feed_in_blocks(const uint8_t *buf, size_t n, size_t chunk, rid_link_rx_t *rx, caught_t *c)
{
    rid_link_hdr_t h;
    static uint8_t b[RID_LINK_PAYLOAD_MAX];
    for (size_t off = 0; off < n;) {
        const size_t end = (off + chunk < n) ? off + chunk : n;
        size_t i = off;
        while (i < end) {
            bool got = false;
            i += rid_link_rx_block(rx, buf + i, end - i, &h, b, &got);
            if (got) {
                catch_frame(c, &h, b);
            }
        }
        off = end;
    }
}

static int same(const caught_t *a, const caught_t *b, const rid_link_rx_t *ra, const rid_link_rx_t *rb)
{
    if (a->n != b->n) {
        return 0;
    }
    for (int i = 0; i < a->n && i < CAP_FRAMES; i++) {
        /* Field by field, NOT memcmp on the struct: rid_link_hdr_t has padding
         * between its bytes and its length, the decoders write fields rather
         * than whole structs, and so the padding is whatever each caller's
         * stack happened to hold. Comparing it made this test fail against a
         * decoder that was in fact byte-for-byte correct. */
        if (a->hdr[i].version != b->hdr[i].version) {
            return 0;
        }
        if (a->hdr[i].type != b->hdr[i].type) {
            return 0;
        }
        if (a->hdr[i].seq != b->hdr[i].seq) {
            return 0;
        }
        if (a->hdr[i].len != b->hdr[i].len) {
            return 0;
        }
        const uint16_t len = a->hdr[i].len;
        if (len && len <= sizeof a->body[0] && memcmp(a->body[i], b->body[i], len) != 0) {
            return 0;
        }
    }
    return ra->frames == rb->frames && ra->bad_crc == rb->bad_crc && ra->bad_cobs == rb->bad_cobs &&
           ra->bad_ver == rb->bad_ver && ra->overruns == rb->overruns;
}

static void test_rx_block_matches_byte(void)
{
    puts("the block decoder and the byte decoder agree");

    /* Three good frames, a run of stray delimiters, a truncated frame and some
     * noise -- everything the state machine has a branch for. */
    static uint8_t stream[4096];
    size_t n = 0;
    static uint8_t scratch[RID_LINK_PAYLOAD_MAX];
    uint8_t body[600];
    for (size_t i = 0; i < sizeof body; i++) {
        body[i] = (uint8_t)(i * 7 + 1);
    }

    for (int k = 0; k < 3; k++) {
        const size_t len = (k == 0) ? 1 : (k == 1) ? 250 : 600;
        n += rid_link_frame(
            RID_LINK_MSG_LOG, (uint8_t)k, body, len, stream + n, sizeof stream - n, scratch, sizeof scratch);
    }
    stream[n++] = 0x00;
    stream[n++] = 0x00;
    stream[n++] = 0x00;  /* idle line */
    stream[n++] = 0x41;
    stream[n++] = 0x42;                      /* truncated */
    stream[n++] = 0x00;
    for (int i = 0; i < 40; i++) {
        stream[n++] = (uint8_t)(i | 1); /* noise */
    }
    stream[n++] = 0x00;

    static caught_t ref;
    rid_link_rx_t rxb;
    rid_link_rx_init(&rxb);
    memset(&ref, 0, sizeof ref);
    feed_byte_at_a_time(stream, n, &rxb, &ref);
    ieq(ref.n, 3, "the byte decoder finds the three good frames");

    /* Every chunking, because a block decoder's bugs live on the boundaries. */
    int worst = -1;
    for (size_t chunk = 1; chunk <= 64; chunk++) {
        static caught_t got;
        rid_link_rx_t rxk;
        rid_link_rx_init(&rxk);
        memset(&got, 0, sizeof got);
        feed_in_blocks(stream, n, chunk, &rxk, &got);
        if (!same(&ref, &got, &rxb, &rxk)) {
            worst = (int)chunk;
            break;
        }
    }
    ieq(worst, -1, "identical at every block size from 1 to 64");

    /* One pass with the whole stream as a single block, which is what the P4
     * actually does with an SDIO read. */
    {
        static caught_t got;
        rid_link_rx_t rxk;
        rid_link_rx_init(&rxk);
        memset(&got, 0, sizeof got);
        feed_in_blocks(stream, n, n, &rxk, &got);
        ieq(same(&ref, &got, &rxb, &rxk), 1, "and in one block, as the P4 reads it");
    }

    /* An over-long frame: the overrun path is the one the block version had to
     * reimplement, so it gets its own case rather than riding on the above. */
    {
        static uint8_t over[3002];
        for (size_t i = 0; i < 3000; i++) {
            over[i] = (uint8_t)(i | 1);
        }
        over[3000] = 0x00;

        static caught_t cb, ck;
        rid_link_rx_t ob, ok;
        rid_link_rx_init(&ob);
        rid_link_rx_init(&ok);
        memset(&cb, 0, sizeof cb);
        memset(&ck, 0, sizeof ck);
        feed_byte_at_a_time(over, 3001, &ob, &cb);
        feed_in_blocks(over, 3001, 512, &ok, &ck);
        ieq((long)ob.overruns, 1, "an over-long frame overruns the byte decoder");
        ieq((long)ok.overruns, (long)ob.overruns, "and the block decoder alike");
        ieq(same(&cb, &ck, &ob, &ok), 1, "with nothing else different");
    }
}

/* --- the fast CRC and COBS against independent references ---------------
 *
 * The CRC is sliced four bytes a step and COBS copies whole groups; both have
 * to produce what the plain forms produce, byte for byte, or one chip running
 * new firmware and the other old stops understanding it. These references are
 * written from the definitions -- the polynomial, and the paper's
 * byte-by-byte algorithm -- not from the code under test, and they are fed
 * frames of every length up to a full one at several zero densities: none,
 * where the 254-byte group split decides everything, through mostly zeros. */
static uint16_t ref_crc16(const uint8_t *d, size_t n)
{
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < n; i++) {
        crc ^= (uint16_t)d[i] << 8;
        for (int b = 0; b < 8; b++) {
            crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
        }
    }
    return crc;
}

static size_t ref_cobs(const uint8_t *in, size_t len, uint8_t *out)
{
    size_t r = 0, w = 1, code_at = 0;
    uint8_t code = 1;
    while (r < len) {
        if (in[r] == 0) {
            out[code_at] = code;
            code_at = w++;
            code = 1;
            r++;
            continue;
        }
        out[w++] = in[r++];
        if (++code == 0xFF && r < len) {
            out[code_at] = code;
            code_at = w++;
            code = 1;
        }
    }
    out[code_at] = code;
    return w;
}

static void test_fast_paths_match_reference(void)
{
    static uint8_t in[RID_LINK_PAYLOAD_MAX], a[RID_LINK_FRAME_MAX], b[RID_LINK_FRAME_MAX];
    uint32_t x = 0x12345678;
    /* zeros one byte in N: never, 1/1000, 1/50, 1/4, 1/1 */
    static const unsigned per[] = {0, 1000, 50, 4, 1};
    int bad_crc = 0, bad_cobs = 0, cases = 0;
    for (size_t pi = 0; pi < sizeof per / sizeof per[0]; pi++) {
        for (size_t n = 0; n <= RID_LINK_PAYLOAD_MAX; n += (n < 600 ? 1 : 7)) {
            for (size_t i = 0; i < n; i++) {
                x = x * 1103515245u + 12345u;
                const uint8_t v = (uint8_t)(x >> 16);
                in[i] = (per[pi] && (x >> 8) % per[pi] == 0) ? 0 : (v ? v : 0xA5);
            }
            cases++;
            if (rid_link_crc16(in, n) != ref_crc16(in, n)) {
                bad_crc++;
            }
            const size_t ea = rid_link_cobs_encode(in, n, a, sizeof a);
            const size_t eb = ref_cobs(in, n, b);
            if (ea != eb || memcmp(a, b, eb) != 0) {
                bad_cobs++;
            }
        }
    }
    ieq(bad_crc, 0, "sliced CRC differs from the bitwise reference");
    ieq(bad_cobs, 0, "group COBS differs from the bytewise reference");
    CHECK(cases > 3000, "enough cases ran");

    /* The exact edges of a group: 253, 254 and 255 non-zero bytes, with and
     * without a zero after them. */
    for (size_t n = 252; n <= 512; n++) {
        for (int tail0 = 0; tail0 < 2; tail0++) {
            memset(in, 0x5A, n);
            if (tail0) {
                in[n - 1] = 0;
            }
            const size_t ea = rid_link_cobs_encode(in, n, a, sizeof a);
            const size_t eb = ref_cobs(in, n, b);
            if (ea != eb || memcmp(a, b, eb) != 0) {
                printf("  FAIL: COBS edge n=%u tail0=%d\n", (unsigned)n, tail0);
                fails++;
            }
        }
    }

    /* Too small a buffer still refuses, at exactly the size it needs less one. */
    memset(in, 0x5A, 600);
    const size_t need = ref_cobs(in, 600, b);
    ieq((long)rid_link_cobs_encode(in, 600, a, need - 1), 0, "one byte short is refused");
    ieq((long)rid_link_cobs_encode(in, 600, a, need), (long)need, "exactly enough is accepted");
}

/* STA_CONNECT's argument. The expected bytes are written out by hand from the
 * layout in rid_link.h (length-prefixed SSID, key, then -- Enterprise only --
 * identity and username), not produced by the encoder, so a field written in
 * the wrong order or with the wrong length fails here. */
static void test_sta_join(void)
{
    uint8_t buf[RID_LINK_STA_JOIN_MAX];
    rid_link_sta_join_t got;

    /* Personal: "home" / "pw12". Exactly what an older P4 sends. */
    static const uint8_t personal[] = {
        4,
        'h',
        'o',
        'm',
        'e',
        4,
        'p',
        'w',
        '1',
        '2',
    };
    rid_link_sta_join_t j = {
        .ssid = (const uint8_t *)"home",
        .ssid_len = 4,
        .pass = (const uint8_t *)"pw12",
        .pass_len = 4,
    };
    size_t n = rid_link_sta_join_encode(&j, buf, sizeof buf);
    ieq((long)n, (long)sizeof personal, "personal join length");
    if (n == sizeof personal) {
        beq(buf, personal, n, "personal join bytes");
    }
    CHECK(rid_link_sta_join_decode(personal, sizeof personal, &got), "personal decodes");
    ieq(got.user_len, 0, "no username: not Enterprise");
    ieq(got.ident_len, 0, "no identity");
    CHECK(got.ssid_len == 4 && memcmp(got.ssid, "home", 4) == 0, "ssid read back");
    CHECK(got.pass_len == 4 && memcmp(got.pass, "pw12", 4) == 0, "key read back");

    /* Open: an empty key, still a length byte. */
    static const uint8_t open_net[] = {3, 'c', 'a', 'f', 0};
    j = (rid_link_sta_join_t){.ssid = (const uint8_t *)"caf", .ssid_len = 3};
    n = rid_link_sta_join_encode(&j, buf, sizeof buf);
    ieq((long)n, (long)sizeof open_net, "open join length");
    if (n == sizeof open_net) {
        beq(buf, open_net, n, "open join bytes");
    }

    /* Enterprise: "eduroam", password "s3", outer "anon@x.es", user "ana@x.es". */
    static const uint8_t ent[] = {
        7,
        'e',
        'd',
        'u',
        'r',
        'o',
        'a',
        'm',
        2,
        's',
        '3',
        9,
        'a',
        'n',
        'o',
        'n',
        '@',
        'x',
        '.',
        'e',
        's',
        8,
        'a',
        'n',
        'a',
        '@',
        'x',
        '.',
        'e',
        's',
    };
    j = (rid_link_sta_join_t){
        .ssid = (const uint8_t *)"eduroam",
        .ssid_len = 7,
        .pass = (const uint8_t *)"s3",
        .pass_len = 2,
        .ident = (const uint8_t *)"anon@x.es",
        .ident_len = 9,
        .user = (const uint8_t *)"ana@x.es",
        .user_len = 8,
    };
    n = rid_link_sta_join_encode(&j, buf, sizeof buf);
    ieq((long)n, (long)sizeof ent, "enterprise join length");
    if (n == sizeof ent) {
        beq(buf, ent, n, "enterprise join bytes");
    }
    CHECK(rid_link_sta_join_decode(ent, sizeof ent, &got), "enterprise decodes");
    CHECK(got.ident_len == 9 && memcmp(got.ident, "anon@x.es", 9) == 0, "identity read back");
    CHECK(got.user_len == 8 && memcmp(got.user, "ana@x.es", 8) == 0, "username read back");
    CHECK(got.pass_len == 2 && memcmp(got.pass, "s3", 2) == 0, "EAP password read back");

    /* Enterprise without an outer identity: a zero length, then the user. */
    static const uint8_t ent_noid[] = {1, 'X', 0, 0, 1, 'u'};
    j = (rid_link_sta_join_t){
        .ssid = (const uint8_t *)"X",
        .ssid_len = 1,
        .user = (const uint8_t *)"u",
        .user_len = 1,
    };
    n = rid_link_sta_join_encode(&j, buf, sizeof buf);
    ieq((long)n, (long)sizeof ent_noid, "enterprise without identity length");
    if (n == sizeof ent_noid) {
        beq(buf, ent_noid, n, "enterprise without identity bytes");
    }

    /* AN OLD CO-PROCESSOR reads `ssid_len ssid pass_len pass` and stops; the
     * tail must not change where those two fields are. */
    CHECK(rid_link_sta_join_decode(ent, 1 + 7 + 1 + 2, &got) && got.user_len == 0,
        "the head of an Enterprise join is a valid personal join");

    /* Refusals: a tail that does not add up is never a personal join. */
    CHECK(!rid_link_sta_join_decode(ent, sizeof ent - 1, &got), "truncated username refused");
    CHECK(!rid_link_sta_join_decode(ent, 1 + 7 + 1 + 2 + 1, &got), "identity length alone refused");
    static const uint8_t empty_user[] = {1, 'X', 0, 0, 0};
    CHECK(!rid_link_sta_join_decode(empty_user, sizeof empty_user, &got), "empty username refused");
    static const uint8_t trailing[] = {1, 'X', 0, 0, 1, 'u', 'z'};
    CHECK(!rid_link_sta_join_decode(trailing, sizeof trailing, &got), "trailing byte refused");
    static const uint8_t no_ssid[] = {0, 0};
    CHECK(!rid_link_sta_join_decode(no_ssid, sizeof no_ssid, &got), "empty SSID refused");
    static const uint8_t long_key[] = {1, 'X', 65};
    CHECK(!rid_link_sta_join_decode(long_key, sizeof long_key, &got), "65-byte key refused");

    j = (rid_link_sta_join_t){
        .ssid = (const uint8_t *)"X",
        .ssid_len = 1,
        .ident = (const uint8_t *)"i",
        .ident_len = 1,
    };
    ieq((long)rid_link_sta_join_encode(&j, buf, sizeof buf), 0, "identity without username refused");
    j = (rid_link_sta_join_t){
        .ssid = (const uint8_t *)"X", .ssid_len = 1, .user = (const uint8_t *)"u", .user_len = 1};
    ieq((long)rid_link_sta_join_encode(&j, buf, 5), 0, "too small a buffer refused");

    /* The longest of everything fits the declared maximum. */
    uint8_t big[128];
    memset(big, 'a', sizeof big);
    j = (rid_link_sta_join_t){
        .ssid = big,
        .ssid_len = 32,
        .pass = big,
        .pass_len = RID_LINK_STA_PASS_MAX,
        .ident = big,
        .ident_len = RID_LINK_STA_IDENT_MAX,
        .user = big,
        .user_len = RID_LINK_STA_IDENT_MAX,
    };
    ieq((long)rid_link_sta_join_encode(&j, buf, sizeof buf), RID_LINK_STA_JOIN_MAX,
        "the largest join fills RID_LINK_STA_JOIN_MAX exactly");
}

/* The peripheral record and the bond list, against bytes written out by hand
 * from the layout in rid_link.h, not from what the encoder produces. */
static void test_periph(void)
{
    const rid_link_periph_t p = {
        .state = RID_LINK_PERIPH_PASSKEY,
        .why = RID_LINK_PERIPH_WHY_NONE,
        .addr_type = 1,
        .addr = {0xc0, 0x11, 0x22, 0x33, 0x44, 0x55},
        .bonded = 0,
        .passkey = 482917, /* 0x00075E65 */
        .mtu = 247,        /* 0x00F7 */
        .name = "Aether 3F2A",
    };
    static const uint8_t want[] = {3, 0, 1, 0xc0, 0x11, 0x22, 0x33, 0x44, 0x55, 0, 0x65, 0x5e, 0x07, 0x00, 0xf7, 0x00, 'A', 'e',
        't', 'h', 'e', 'r', ' ', '3', 'F', '2', 'A'};
    uint8_t buf[64];
    const size_t n = rid_link_periph_encode(&p, buf, sizeof buf);
    CHECK(n == sizeof want && memcmp(buf, want, n) == 0, "periph record: the bytes of the layout");
    rid_link_periph_t got;
    CHECK(rid_link_periph_decode(want, sizeof want, &got), "periph record decodes");
    CHECK(got.passkey == 482917 && got.mtu == 247 && strcmp(got.name, "Aether 3F2A") == 0 && got.addr[0] == 0xc0,
        "periph record: passkey, name and address");
    CHECK(!rid_link_periph_decode(want, RID_LINK_PERIPH_HDR - 1, &got), "a short periph record is refused");
    uint8_t longer[RID_LINK_PERIPH_HDR + RID_LINK_PERIPH_NAME_MAX + 1] = {0};
    CHECK(!rid_link_periph_decode(longer, sizeof longer, &got), "a name past 29 bytes is refused");
    CHECK(rid_link_periph_encode(&p, buf, RID_LINK_PERIPH_HDR + 10) == 0, "too small a buffer: nothing written");

    const rid_link_bond_t b[2] = {{0, {1, 2, 3, 4, 5, 6}}, {1, {0xc1, 0xb2, 0xa3, 0x94, 0x85, 0x76}}};
    static const uint8_t bw[] = {2, 0, 1, 2, 3, 4, 5, 6, 1, 0xc1, 0xb2, 0xa3, 0x94, 0x85, 0x76};
    const size_t bn = rid_link_bonds_encode(b, 2, buf, sizeof buf);
    CHECK(bn == sizeof bw && memcmp(buf, bw, bn) == 0, "bond list: the bytes of the layout");
    rid_link_bond_t gb[RID_LINK_BOND_MAX];
    CHECK(rid_link_bonds_decode(bw, sizeof bw, gb, RID_LINK_BOND_MAX) == 2 && gb[1].type == 1 && gb[1].addr[5] == 0x76,
        "bond list decodes");
    CHECK(rid_link_bonds_decode(bw, sizeof bw - 1, gb, RID_LINK_BOND_MAX) == -1, "a list shorter than its count is refused");
    const uint8_t none[] = {0};
    CHECK(rid_link_bonds_decode(none, 1, gb, RID_LINK_BOND_MAX) == 0, "an empty list is zero peers");
    CHECK(rid_link_bonds_decode(bw, sizeof bw, gb, 1) == -1, "more peers than the caller has room for is refused");
}

/* --- baseband capture ---------------------------------------------------
 *
 * The bytes below are worked out by hand from the layout in rid_link.h, not
 * taken from the encoder: the far end is a different chip and a round trip
 * passes just as happily when both ends share a mistake. */
static void test_sdr(void)
{
    printf("sdr:\n");
    const rid_link_sdr_req_t req = {
        .centre_khz = 2442000, .rate = RID_LINK_SDR_RATE_40M, .filter = RID_LINK_SDR_FILTER_CAL, .gain = 40, .n = 4092,
        .flags = RID_LINK_SDR_AT, .at = 0x89ABCDEFu};
    uint8_t b[32];
    ieq((long)rid_link_sdr_req_encode(&req, b, sizeof b), 14, "a request is fourteen bytes");
    /* 2442000 = 0x00254310, little-endian; 4092 = 0x0FFC; then the flags and
     * the time, little-endian. */
    const uint8_t want_req[14] = {0x10, 0x43, 0x25, 0x00, 0x01, 0xFF, 0x28, 0xFC, 0x0F, 0x01, 0xEF, 0xCD, 0xAB, 0x89};
    beq(b, want_req, 14, "request bytes");
    rid_link_sdr_req_t r;
    CHECK(rid_link_sdr_req_decode(want_req, 14, &r), "the request decodes");
    ieq((long)r.centre_khz, 2442000, "centre");
    ieq(r.n, 4092, "count");
    CHECK(r.flags == RID_LINK_SDR_AT && r.at == 0x89ABCDEFu, "the time");
    /* An older P4 sends the first nine bytes only: no time. */
    CHECK(rid_link_sdr_req_decode(want_req, 9, &r) && r.n == 4092 && r.flags == 0 && r.at == 0,
        "an older P4's request decodes without a time");
    uint8_t bad[14];
    memcpy(bad, want_req, 14);
    bad[4] = 3;
    CHECK(rid_link_sdr_req_decode(bad, 14, &r) && r.rate == RID_LINK_SDR_RATE_20M, "code 3 is the C5's 20 MS/s");
    bad[4] = 4;
    CHECK(!rid_link_sdr_req_decode(bad, 14, &r), "an unknown rate is refused");
    memcpy(bad, want_req, 14);
    bad[7] = 0x00;
    bad[8] = 0x40;  /* 16384 */
    CHECK(rid_link_sdr_req_decode(bad, 14, &r) && r.n == 16384, "the long mode's count decodes");
    bad[7] = 0x01;  /* 16385 */
    CHECK(!rid_link_sdr_req_decode(bad, 14, &r), "more samples than the engine takes are refused");
    memcpy(bad, want_req, 14);
    bad[5] = 64;
    CHECK(!rid_link_sdr_req_decode(bad, 14, &r), "a filter code past six bits is refused");
    CHECK(!rid_link_sdr_req_decode(want_req, 8, &r), "a short request is refused");
    ieq((long)rid_link_sdr_rate_hz(RID_LINK_SDR_RATE_16M), 16000000, "16 MS/s");
    ieq((long)rid_link_sdr_rate_hz(RID_LINK_SDR_RATE_20M), 20000000, "20 MS/s");

    const rid_link_sdr_cap_t cap = {.lo_khz = 2000000, .n = 2048, .rate = RID_LINK_SDR_RATE_80M,
        .flags = RID_LINK_SDR_DIVIDED | RID_LINK_SDR_COMPLETE, .gain_min = 50, .gain_max = 78, .clipped = 0x0102,
        .burst_us = 209, .filter = 12, .t_trig = 0x01020304u, .now = 0xA0B0C0D0u};
    ieq((long)rid_link_sdr_cap_encode(&cap, b, sizeof b), 23, "a capture answer is 23 bytes");
    /* 2000000 = 0x001E8480; the two times little-endian. */
    const uint8_t want_cap[23] = {0x80, 0x84, 0x1E, 0x00, 0x00, 0x08, 0x00, 0x03, 50, 78, 0x02, 0x01, 209, 0, 12,
        0x04, 0x03, 0x02, 0x01, 0xD0, 0xC0, 0xB0, 0xA0};
    beq(b, want_cap, 23, "capture answer bytes");
    rid_link_sdr_cap_t c;
    CHECK(rid_link_sdr_cap_decode(want_cap, 23, &c) && c.clipped == 0x0102 && c.filter == 12 &&
              c.t_trig == 0x01020304u && c.now == 0xA0B0C0D0u,
        "and decodes");
    CHECK(rid_link_sdr_cap_decode(want_cap, 15, &c) && c.n == 2048 && c.t_trig == 0 && c.now == 0,
        "an older co-processor's answer decodes without the clock");
    CHECK(!rid_link_sdr_cap_decode(want_cap, 14, &c), "a short answer is refused");

    /* Two samples, five bytes. I0=1 Q0=-1 I1=-512 Q1=511 are the fields
     * 0x001 0x3FF 0x200 0x1FF; least significant first that is the 40-bit
     * number 0x7FE00FFC01. */
    const int16_t two[4] = {1, -1, -512, 511};
    ieq((long)rid_link_sdr_pack(two, 2, b, sizeof b), 5, "two samples pack into five bytes");
    const uint8_t want_two[5] = {0x01, 0xFC, 0x0F, 0xE0, 0x7F};
    beq(b, want_two, 5, "packed pair");
    /* A lone last sample: I=-2 Q=3 are 0x3FE and 0x003, so 0x000FFE. */
    const int16_t three[6] = {1, -1, -512, 511, -2, 3};
    ieq((long)rid_link_sdr_pack(three, 3, b, sizeof b), 8, "three samples take five plus three bytes");
    const uint8_t want_odd[3] = {0xFE, 0x0F, 0x00};
    beq(b + 5, want_odd, 3, "the odd sample");
    int16_t back[8] = {0};
    ieq((long)rid_link_sdr_unpack(b, 8, back, 4), 3, "three come back");
    CHECK(memcmp(back, three, sizeof three) == 0, "with their signs");
    const int16_t loud[2] = {600, -700};
    rid_link_sdr_pack(loud, 1, b, sizeof b);
    rid_link_sdr_unpack(b, 3, back, 1);
    CHECK(back[0] == 511 && back[1] == -512, "out-of-range values are clamped, not wrapped");
    ieq((long)rid_link_sdr_packed_len(RID_LINK_SDR_READ_MAX), 1520, "a full READ is 1520 bytes");
    ieq((long)rid_link_sdr_pack(three, 3, b, 7), 0, "a buffer too small is refused");
}

int main(void)
{
    test_crc();
    test_cobs_vectors();
    test_cobs_hostile();
    test_frame_roundtrip();
    test_frame_refusals();
    test_status();
    test_ble_obs();
    test_wifi_obs();
    test_odid_msg();
    test_gatt_record();
    test_legacy_version();
    test_rx_block_matches_byte();
    test_fast_paths_match_reference();
    test_sta_join();
    test_periph();
    test_sdr();

    if (fails) {
        printf("%d FAILED\n", fails);
        return 1;
    }
    printf("rid_link: all pass\n");
    return 0;
}
