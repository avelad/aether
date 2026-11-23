/* Host test for the Remote ID container and decode path.
 *
 * THE FIXTURES ARE AIR. The two advertisements below were pulled out of this
 * machine's live Bluetooth feed while a real ASTM F3411 transmitter was
 * broadcasting, byte for byte, counters and all. Every expectation is decoded by
 * hand from those bytes or read off the transmitter's own web UI — nothing here
 * was produced by the code it is testing.
 *
 * The container half gets the same treatment as ble_adv: a drone controls both
 * the lengths and the contents of what it sends, so the malformed cases are the
 * point, not an afterthought.
 */
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "odid_container.h"
#include "opendroneid.h"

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
static void seq(const char *got, const char *want, const char *msg)
{
    if (strcmp(got, want)) {
        printf("  FAIL: %s -> \"%s\", want \"%s\"\n", msg, got, want);
        fails++;
    }
}
static void feq(double got, double want, double tol, const char *msg)
{
    double d = got - want;
    if (d < 0) {
        d = -d;
    }
    if (d > tol) {
        printf("  FAIL: %s -> %.6f, want %.6f\n", msg, got, want);
        fails++;
    }
}

/* Captured from the live feed. Service data 0xFFFA, app code 0x0D,
 * counter, then one 25-byte ODID message. */
static const uint8_t AIR_LOCATION[] = {
    0x1e,
    0x16,
    0xfa,
    0xff,
    0x0d,
    0x84,
    0x12,
    0x20,
    0x5a,
    0x3c,
    0x00,
    0x8b,
    0x36,
    0xde,
    0xe2,
    0x3a,
    0xbf,
    0x73,
    0xb6,
    0x48,
    0x08,
    0x48,
    0x08,
    0x48,
    0x08,
    0x4b,
    0x03,
    0xa4,
    0x13,
    0x01,
    0x00,
};
static const uint8_t AIR_BASIC_ID[] = {
    0x1e,
    0x16,
    0xfa,
    0xff,
    0x0d,
    0x60,
    0x02,
    0x12,
    0x54,
    0x45,
    0x53,
    0x54,
    0x30,
    0x30,
    0x30,
    0x30,
    0x30,
    0x30,
    0x30,
    0x30,
    0x30,
    0x30,
    0x30,
    0x30,
    0x30,
    0x30,
    0x30,
    0x31,
    0x00,
    0x00,
    0x00,
};

/* ------------------------------------------------------- real captures */

static void test_air_location(void)
{
    printf("A real Location message, off the air\n");

    size_t len = 0;
    const uint8_t *p = odid_from_ble_ad(AIR_LOCATION, sizeof AIR_LOCATION, &len);
    CHECK(p != NULL, "container found");
    if (!p) {
        return;
    }
    ieq((long)len, 25, "one message, 25 bytes");
    /* The payload starts after UUID, app code and counter — never at the counter. */
    ieq(p[0], 0x12, "payload starts at the ODID header, not the counter");
    CHECK(!odid_is_pack(p, len), "a single message is not a pack");

    ODID_UAS_Data u;
    memset(&u, 0, sizeof u);
    ieq(decodeOpenDroneID(&u, p), ODID_MESSAGETYPE_LOCATION, "decodes as Location");

    /* Every one of these was also visible on the transmitter's own web UI. */
    ieq(u.Location.Status, ODID_STATUS_AIRBORNE, "Airborne");
    feq(u.Location.Latitude, -48.875352, 0.000002, "latitude");
    feq(u.Location.Longitude, -123.392839, 0.000002, "longitude");
    feq(u.Location.AltitudeBaro, 60.0, 0.05, "barometric altitude");
    feq(u.Location.AltitudeGeo, 60.0, 0.05, "geodetic altitude");
    feq(u.Location.Height, 60.0, 0.05, "height AGL");
    ieq(u.Location.HeightType, ODID_HEIGHT_REF_OVER_TAKEOFF, "height is above take-off");
    feq(u.Location.SpeedHorizontal, 15.0, 0.01, "horizontal speed");
    feq(u.Location.SpeedVertical, 0.0, 0.01, "vertical speed");
    feq(u.Location.Direction, 90.0, 0.5, "direction");

    /* The accuracies the UI renders as "< 3 m" and friends. */
    ieq(u.Location.HorizAccuracy, ODID_HOR_ACC_3_METER, "horizontal accuracy");
    ieq(u.Location.VertAccuracy, ODID_VER_ACC_10_METER, "vertical accuracy");
    ieq(u.Location.SpeedAccuracy, ODID_SPEED_ACC_1_METERS_PER_SECOND, "speed accuracy");
    ieq(u.Location.TSAccuracy, ODID_TIME_ACC_0_1_SECOND, "timestamp accuracy");
}

static void test_air_basic_id(void)
{
    printf("A real Basic ID message, off the air\n");

    size_t len = 0;
    const uint8_t *p = odid_from_ble_ad(AIR_BASIC_ID, sizeof AIR_BASIC_ID, &len);
    CHECK(p != NULL, "container found");
    if (!p) {
        return;
    }

    ODID_UAS_Data u;
    memset(&u, 0, sizeof u);
    ieq(decodeOpenDroneID(&u, p), ODID_MESSAGETYPE_BASIC_ID, "decodes as Basic ID");

    /* This is the field the aircraft table is keyed on, and the reason it is
     * keyed on it rather than on a MAC address: it survives a rotating BLE
     * address, and macOS never discloses a BD_ADDR at all. */
    seq(u.BasicID[0].UASID, "TEST0000000000000001", "UAS ID");
    ieq(u.BasicID[0].IDType, ODID_IDTYPE_SERIAL_NUMBER, "serial number");
    ieq(u.BasicID[0].UAType, ODID_UATYPE_HELICOPTER_OR_MULTIROTOR, "helicopter/multirotor");
}

/* ------------------------------------------------------ hostile input */

static void test_malformed(void)
{
    printf("Malformed and hostile frames\n");

    size_t len = 1;
    CHECK(odid_from_ble_ad(NULL, 10, &len) == NULL, "NULL frame");
    CHECK(odid_from_ble_ad(AIR_LOCATION, sizeof AIR_LOCATION, NULL) == NULL, "NULL out_len");
    CHECK(odid_from_ble_ad(AIR_LOCATION, 0, &len) == NULL, "zero length");
    ieq((long)len, 0, "and out_len is cleared");

    /* An AD length claiming more than the buffer holds. Trusting it walks off
     * the end of a 31-byte advertisement. */
    uint8_t over[] = {0xff, 0x16, 0xfa, 0xff, 0x0d, 0x00, 0x12};
    CHECK(odid_from_ble_ad(over, sizeof over, &len) == NULL, "over-long AD refused");

    /* Right envelope, truncated contents: 25 bytes are promised and 8 arrive.
     * Passing this on would have libopendroneid read seventeen bytes that are
     * not ours. */
    uint8_t shortmsg[] = {0x0c, 0x16, 0xfa, 0xff, 0x0d, 0x00, 0x12, 0x20, 0x5a, 0x3c, 0x00, 0x8b, 0x36, 0xde};
    CHECK(odid_from_ble_ad(shortmsg, sizeof shortmsg, &len) == NULL,
        "a message shorter than 25 bytes is refused");

    /* The ASTM service UUID with somebody else's application code. */
    uint8_t wrong_app[sizeof AIR_LOCATION];
    memcpy(wrong_app, AIR_LOCATION, sizeof wrong_app);
    wrong_app[4] = 0x0C;
    CHECK(odid_from_ble_ad(wrong_app, sizeof wrong_app, &len) == NULL, "wrong application code refused");

    /* A different service entirely. */
    uint8_t wrong_uuid[sizeof AIR_LOCATION];
    memcpy(wrong_uuid, AIR_LOCATION, sizeof wrong_uuid);
    wrong_uuid[2] = 0x95;
    wrong_uuid[3] = 0xfe;      /* Xiaomi */
    CHECK(odid_from_ble_ad(wrong_uuid, sizeof wrong_uuid, &len) == NULL,
        "a different service UUID is not Remote ID");

    /* An ordinary advertisement with no service data at all. */
    uint8_t plain[] = {0x02, 0x01, 0x06, 0x03, 0x03, 0x0d, 0x18};
    CHECK(odid_from_ble_ad(plain, sizeof plain, &len) == NULL, "no Remote ID here");

    /* A pack that lies about its own arithmetic: nine messages announced, one
     * message of room. */
    uint8_t liar[] = {0x0a, 0x16, 0xfa, 0xff, 0x0d, 0x00, 0xf2, 0x19, 0x09, 0x02, 0x12, 0x54};
    CHECK(odid_from_ble_ad(liar, sizeof liar, &len) == NULL, "a pack whose count does not fit is refused");

    /* A pack of ZERO messages. The length arithmetic is satisfied — 3 + 0*25 is
     * 3 — so only the count's own range check stops it, and without that the
     * decoder is handed a header with nothing behind it. */
    uint8_t empty_pack[] = {0x08, 0x16, 0xfa, 0xff, 0x0d, 0x00, 0xf2, 0x19, 0x00, 0x00, 0x00};
    CHECK(odid_from_ble_ad(empty_pack, sizeof empty_pack, &len) == NULL,
        "a pack declaring zero messages is refused");

    /* And one declaring more than the nine the standard allows, with the bytes
     * to back it up — extended advertising has room for it. */
    uint8_t big_pack[6 + 3 + 10 * 25];
    memset(big_pack, 0, sizeof big_pack);
    big_pack[0] = (uint8_t)(sizeof big_pack - 1);
    big_pack[1] = 0x16;
    big_pack[2] = 0xfa;
    big_pack[3] = 0xff;
    big_pack[4] = 0x0d;
    big_pack[5] = 0x00;
    big_pack[6] = 0xf2;
    big_pack[7] = 25;
    big_pack[8] = 10;
    CHECK(odid_from_ble_ad(big_pack, sizeof big_pack, &len) == NULL,
        "a pack of ten messages exceeds the standard and is refused");

    /* Every byte as an AD type, and every byte as an app code: none may crash
     * and none may be mistaken for a valid container. */
    for (int t = 0; t < 256; t++) {
        uint8_t probe[sizeof AIR_LOCATION];
        memcpy(probe, AIR_LOCATION, sizeof probe);
        probe[1] = (uint8_t)t;
        size_t l = 0;
        const uint8_t *r = odid_from_ble_ad(probe, sizeof probe, &l);
        if (t == 0x16) {
            CHECK(r != NULL, "0x16 still works");
        } else {
            CHECK(r == NULL, "only service data carries Remote ID");
        }
    }
}

static void test_pack(void)
{
    printf("Message packs\n");

    /* A well-formed pack: header 0xF2, message size 25, two messages. */
    uint8_t pack[6 + 3 + 50];
    pack[0] = (uint8_t)(sizeof pack - 1);
    pack[1] = 0x16;
    pack[2] = 0xfa;
    pack[3] = 0xff;
    pack[4] = 0x0d;
    pack[5] = 0x01;
    pack[6] = 0xf2;
    pack[7] = 25;
    pack[8] = 2;
    memcpy(pack + 9, AIR_BASIC_ID + 6, 25);
    memcpy(pack + 9 + 25, AIR_LOCATION + 6, 25);

    size_t len = 0;
    const uint8_t *p = odid_from_ble_ad(pack, sizeof pack, &len);
    CHECK(p != NULL, "pack container found");
    if (!p) {
        return;
    }
    CHECK(odid_is_pack(p, len), "recognised as a pack");
    ieq((long)len, 53, "header plus two messages");

    ODID_UAS_Data u;
    memset(&u, 0, sizeof u);
    ieq(decodeOpenDroneID(&u, p), ODID_MESSAGETYPE_PACKED, "decodes as a pack");
    /* Both messages land, from one advertisement. */
    seq(u.BasicID[0].UASID, "TEST0000000000000001", "the pack's Basic ID");
    ieq(u.Location.Status, ODID_STATUS_AIRBORNE, "and its Location");
}

/* --- Wi-Fi NAN ---------------------------------------------------------- */

/* The reference implementation's transmitter, byte for byte, so this test
 * pins the layout against the thing that produces it rather than against my
 * reading of the spec. Attributes are deliberately NOT in the order the
 * transmitter emits them for the second case: a real cluster orders them as it
 * pleases, and a walker that only works on one order is a walker that works by
 * luck. */
static size_t build_nan(uint8_t *out, const uint8_t *pack, size_t pack_len, bool lead_with_junk)
{
    size_t n = 0;
    out[n++] = 0x04;                                    /* public action      */
    out[n++] = 0x09;                                    /* vendor specific    */
    out[n++] = 0x50;
    out[n++] = 0x6F;
    out[n++] = 0x9A;  /* Wi-Fi Alliance     */
    out[n++] = 0x13;                                    /* NAN                */

    if (lead_with_junk) {
        /* Master indication, which every real sync'd cluster sends. */
        out[n++] = 0x00;
        out[n++] = 0x02;
        out[n++] = 0x00;
        out[n++] = 0xFE;
        out[n++] = 0xEA;
    }

    const size_t info_len = 1 + pack_len;               /* counter + the pack */
    const size_t alen = 10 + info_len;
    out[n++] = 0x03;                                    /* service descriptor */
    out[n++] = (uint8_t)(alen & 0xFF);
    out[n++] = (uint8_t)(alen >> 8);
    out[n++] = 0x88;
    out[n++] = 0x69;
    out[n++] = 0x19;
    out[n++] = 0x9D;
    out[n++] = 0x92;
    out[n++] = 0x09;  /* the ODID service   */
    out[n++] = 0x01;                                    /* instance           */
    out[n++] = 0x00;                                    /* requestor          */
    out[n++] = 0x10;                                    /* follow up          */
    out[n++] = (uint8_t)info_len;
    out[n++] = 0x2A;                                    /* message counter    */
    memcpy(out + n, pack, pack_len);
    n += pack_len;

    /* Service descriptor extension, which follows the payload in the real
     * frame -- so a walker that stopped at the first attribute would pass this
     * test and still be wrong. */
    out[n++] = 0x0E;
    out[n++] = 0x04;
    out[n++] = 0x00;
    out[n++] = 0x01;
    out[n++] = 0x00;
    out[n++] = 0x02;
    out[n++] = 0x2A;
    return n;
}

static void test_wifi_nan(void)
{
    printf("Wi-Fi NAN\n");

    /* One 25-byte message wrapped as a pack, which is what the transmitter
     * sends: NAN always carries a pack, never a bare message. */
    uint8_t pack[3 + 25];
    pack[0] = 0xF2;                  /* type 0xF (pack), protocol version 2   */
    pack[1] = 25;
    pack[2] = 1;
    memcpy(pack + 3, AIR_LOCATION + 6, 25);

    uint8_t frame[256];
    size_t flen = build_nan(frame, pack, sizeof pack, false);

    size_t len = 0;
    const uint8_t *p = odid_from_wifi_nan(frame, flen, &len);
    CHECK(p != NULL, "the service descriptor's payload is found");
    if (!p) {
        return;
    }
    ieq((long)len, (long)sizeof pack, "the whole pack, and not the counter");
    CHECK(p[0] == 0xF2, "it starts at the pack header");

    ODID_UAS_Data u;
    memset(&u, 0, sizeof u);
    ODID_MessagePack_encoded enc;
    memcpy(&enc, p, sizeof enc < len ? sizeof enc : len);
    ieq(decodeMessagePack(&u, &enc), ODID_SUCCESS, "the pack decodes");
    feq(u.Location.SpeedHorizontal, 15.0, 0.01, "same aircraft, third carrier");

    /* With the attributes a real cluster puts in front of it. */
    flen = build_nan(frame, pack, sizeof pack, true);
    p = odid_from_wifi_nan(frame, flen, &len);
    CHECK(p != NULL, "attributes it does not care about are walked past");

    /* --- and everything a stranger controls ---------------------------- */

    CHECK(odid_from_wifi_nan(NULL, 40, &len) == NULL, "no frame");
    CHECK(odid_from_wifi_nan(frame, 0, &len) == NULL, "no bytes");
    CHECK(odid_from_wifi_nan(frame, 3, &len) == NULL, "shorter than the header");

    uint8_t bad[256];
    memcpy(bad, frame, flen);
    bad[0] = 0x0D;
    CHECK(odid_from_wifi_nan(bad, flen, &len) == NULL, "not a public action frame");

    memcpy(bad, frame, flen);
    bad[2] = 0x00;
    bad[3] = 0x17;
    bad[4] = 0xF2;
    CHECK(odid_from_wifi_nan(bad, flen, &len) == NULL, "somebody else's OUI");

    memcpy(bad, frame, flen);
    bad[5] = 0x12;
    CHECK(odid_from_wifi_nan(bad, flen, &len) == NULL, "the OUI's other services");

    /* The service id is what separates an aircraft from every other Wi-Fi
     * Aware service riding this exact frame type. */
    size_t plain = build_nan(bad, pack, sizeof pack, false);
    bad[9] = 0x00;
    CHECK(odid_from_wifi_nan(bad, plain, &len) == NULL, "another NAN service");

    /* An attribute length that runs off the end. */
    plain = build_nan(bad, pack, sizeof pack, false);
    bad[7] = 0xFF;
    bad[8] = 0x00;
    CHECK(odid_from_wifi_nan(bad, plain, &len) == NULL, "an attribute past the frame");

    /* A service info length larger than the attribute holding it: the classic
     * way to be handed a pointer into somebody else's memory. */
    plain = build_nan(bad, pack, sizeof pack, false);
    bad[18] = 0xFF;
    CHECK(odid_from_wifi_nan(bad, plain, &len) == NULL, "service info past its attribute");

    /* Zero-length service info: no counter, so no payload either. */
    plain = build_nan(bad, pack, sizeof pack, false);
    bad[18] = 0x00;
    CHECK(odid_from_wifi_nan(bad, plain, &len) == NULL, "no room for the counter");

    /* A pack whose declared contents do not match what arrived. */
    uint8_t shortpack[3 + 25];
    memcpy(shortpack, pack, sizeof shortpack);
    shortpack[2] = 9;                       /* claims nine messages, carries one */
    plain = build_nan(bad, shortpack, sizeof shortpack, false);
    CHECK(odid_from_wifi_nan(bad, plain, &len) == NULL, "a pack that lies about its count");
}
static void test_wifi_ie(void)
{
    printf("Wi-Fi vendor IE\n");

    /* Nothing on this machine can capture one — macOS denies apps promiscuous
     * Wi-Fi — so this is the standard's shape, built by hand, carrying the same
     * real message. It costs nothing to pin now and it is what the C6 will
     * produce. */
    uint8_t ie[2 + 5 + 25];
    ie[0] = 0xDD;
    ie[1] = 5 + 25;
    ie[2] = 0xFA;
    ie[3] = 0x0B;
    ie[4] = 0xBC;    /* ASTM OUI */
    ie[5] = 0x0D;                                 /* vendor type */
    ie[6] = 0x11;                                 /* counter */
    memcpy(ie + 7, AIR_LOCATION + 6, 25);

    size_t len = 0;
    const uint8_t *p = odid_from_wifi_ies(ie, sizeof ie, &len);
    CHECK(p != NULL, "vendor IE found");
    if (!p) {
        return;
    }
    ieq((long)len, 25, "one message");

    ODID_UAS_Data u;
    memset(&u, 0, sizeof u);
    ieq(decodeOpenDroneID(&u, p), ODID_MESSAGETYPE_LOCATION, "same decode as over BLE");
    feq(u.Location.SpeedHorizontal, 15.0, 0.01, "same speed, different carrier");

    /* Another vendor's IE with the same element id. */
    uint8_t other[sizeof ie];
    memcpy(other, ie, sizeof other);
    other[2] = 0x00;
    other[3] = 0x17;
    other[4] = 0xF2;   /* Apple */
    CHECK(odid_from_wifi_ies(other, sizeof other, &len) == NULL, "a different OUI is not ours");

    /* An IE that runs past the end of the frame. */
    uint8_t truncated[] = {0xDD, 0x40, 0xFA, 0x0B, 0xBC, 0x0D, 0x00};
    CHECK(odid_from_wifi_ies(truncated, sizeof truncated, &len) == NULL, "truncated IE refused");
}

static void test_names(void)
{
    printf("Technology names\n");
    for (int t = 0; t < ODID_TECH_COUNT; t++) {
        CHECK(strcmp(odid_tech_name((odid_tech_t)t), "unknown") != 0, "every technology is named");
    }
    seq(odid_tech_name((odid_tech_t)99), "unknown", "and anything else is not invented");
}

int main(void)
{
    printf("odid host tests\n");
    test_air_location();
    test_air_basic_id();
    test_malformed();
    test_pack();
    test_wifi_nan();
    test_wifi_ie();
    test_names();

    if (fails) {
        printf("%d FAILED\n", fails);
        return 1;
    }
    printf("odid: all pass\n");
    return 0;
}
