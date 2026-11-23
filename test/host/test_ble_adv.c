/* Host test for the BLE advertisement parser: no hardware, no radio.
 *
 * Two jobs. First, that real payloads decode to the right thing — every
 * expected value here is read off the byte array by hand, not from the parser.
 * Second, and more important, that HOSTILE payloads cannot make it read past
 * the buffer: an advertisement is 31 bytes of attacker-controlled data with
 * attacker-controlled length fields inside it.
 *
 * The overrun cases are built so that a parser which trusts a length field
 * walks into a guard region. Run this under ASan to make that check mean
 * something: test/host/run.sh builds it plain, and the asan target rebuilds it.
 */
#include <stdio.h>
#include <string.h>
#include <math.h>

#include "ble_adv.h"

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
    if (strcmp(got, want) != 0) {
        printf("  FAIL: %s -> \"%s\", want \"%s\"\n", msg, got, want);
        fails++;
    }
}

/* --------------------------------------------------------------- real kit */

static void test_heart_rate_strap(void)
{
    printf("Advertisement with a name and a service list\n");

    /* 02 01 06          flags: LE general discoverable, no BR/EDR
     * 05 03 0d18 0a18   COMPLETE 16-bit UUIDs: 0x180D, 0x180A (little-endian)
     * 0a 09 "Polar H10" complete local name, 9 chars
     * 02 0a f4          TX power -12 dBm                                   */
    const uint8_t adv[] = {
        0x02,
        0x01,
        0x06,
        0x05,
        0x03,
        0x0d,
        0x18,
        0x0a,
        0x18,
        0x0a,
        0x09,
        'P',
        'o',
        'l',
        'a',
        'r',
        ' ',
        'H',
        '1',
        '0',
        0x02,
        0x0a,
        0xf4,
    };
    ble_adv_t a;
    CHECK(ble_adv_parse(adv, sizeof adv, &a), "parses");
    CHECK(!a.truncated, "not truncated");

    ieq(a.flags, 0x06, "flags");
    CHECK(a.has_name && a.name_complete, "complete name present");
    seq(a.name, "Polar H10", "name");
    ieq(a.tx_power, -12, "tx power is signed");

    ieq(a.uuid16_count, 2, "two service UUIDs");
    /* Little-endian on the wire: 0d 18 is 0x180D, not 0x0D18. */
    ieq(a.uuid16[0], 0x180D, "first UUID is Heart Rate, byte-swapped");
    ieq(a.uuid16[1], 0x180A, "second is Device Information");
    CHECK(a.uuid16_complete, "list claims to be complete");

    /* Nothing here identifies a vendor format. */
    ieq(a.kind, BLE_KIND_UNKNOWN, "no format claimed");
    CHECK(!a.has_mfg && !a.has_svc_data, "no vendor data");
}

static void test_mute_device(void)
{
    printf("The 7-byte advertisement\n");

    /* What serious kit and your own boards usually look like. */
    const uint8_t adv[] = {0x02, 0x01, 0x06, 0x03, 0x02, 0x0a, 0x18};
    ble_adv_t a;
    CHECK(ble_adv_parse(adv, sizeof adv, &a), "parses");

    ieq(a.uuid16_count, 1, "one UUID");
    ieq(a.uuid16[0], 0x180A, "Device Information offered");
    /* AD type 0x02 is the INCOMPLETE list. This flag is the whole reason you
     * cannot enumerate a device's services without connecting. */
    CHECK(!a.uuid16_complete, "list is explicitly incomplete");
    CHECK(!a.has_name, "no name at all");
}

/* --------------------------------------------------------------- beacons */

static void test_ibeacon(void)
{
    printf("iBeacon\n");

    /* 1a ff  4c00  0215  <16-byte UUID>  <major>  <minor>  <tx>
     * Apple manufacturer data whose first two bytes are exactly 02 15. */
    const uint8_t adv[] = {
        0x02, 0x01, 0x06, 0x1a, 0xff, 0x4c, 0x00, 0x02, 0x15, 0xf7, 0x82, 0x6d, 0xa6, 0x4f, 0xa2, 0x4e, 0x98,
        0x80, 0x24, 0xbc, 0x5b, 0x71, 0xe0, 0x89, 0x3e, 0x2e, 0x81,          /* major 11905, BIG-endian */
        0xa4, 0xcb,          /* minor 42187, BIG-endian */
        0xc5,                /* measured power at 1 m: -59 dBm */
    };
    ble_adv_t a;
    CHECK(ble_adv_parse(adv, sizeof adv, &a), "parses");
    ieq(a.kind, BLE_KIND_IBEACON, "classified as iBeacon");
    ieq(a.company, BLE_CO_APPLE, "company is Apple");

    ieq(a.ibeacon_major, 11905, "major is big-endian");
    ieq(a.ibeacon_minor, 42187, "minor is big-endian");
    ieq(a.ibeacon_tx_1m, -59, "measured power is signed");
    CHECK(a.ibeacon_uuid[0] == 0xf7 && a.ibeacon_uuid[15] == 0x3e, "UUID copied in order");

    /* The reason to bother: this beacon TELLS us its reference power, so the
     * distance estimate stops being built on a guess. */
    CHECK(ble_kind_has_tx_reference(a.kind), "iBeacon carries a tx reference");

    /* An iBeacon one byte short is not an iBeacon. It must fall back to plain
     * Continuity rather than reading a truncated UUID. */
    uint8_t shorter[sizeof adv - 1];
    memcpy(shorter, adv, sizeof shorter);
    shorter[3] = 0x19;                       /* fix the AD length too */
    ble_adv_t b;
    ble_adv_parse(shorter, sizeof shorter, &b);
    CHECK(b.kind != BLE_KIND_IBEACON, "a byte-short iBeacon is rejected");
    ieq(b.kind, BLE_KIND_APPLE_CONTINUITY, "...and falls back to Continuity");
}

static void test_eddystone_url(void)
{
    printf("Eddystone-URL\n");

    /* 0e 16 aafe  10 e2 03 "ejemplo" 07
     * frame 0x10 = URL, tx -30 at 0 m, scheme 3 = "https://", suffix 7 = ".com" */
    const uint8_t adv[] = {
        0x02,
        0x01,
        0x06,
        0x03,
        0x03,
        0xaa,
        0xfe,
        0x0e,
        0x16,
        0xaa,
        0xfe,
        0x10,
        0xe2,
        0x03,
        'e',
        'j',
        'e',
        'm',
        'p',
        'l',
        'o',
        0x07,
    };
    ble_adv_t a;
    CHECK(ble_adv_parse(adv, sizeof adv, &a), "parses");
    ieq(a.kind, BLE_KIND_EDDYSTONE_URL, "classified");
    ieq(a.svc_uuid, BLE_SVC_EDDYSTONE, "service UUID byte-swapped to 0xFEAA");
    ieq(a.eddy_tx_0m, -30, "ranging data is signed");
    seq(a.eddy_url, "https://ejemplo.com", "scheme and suffix both expanded");

    /* Reserved bytes must be dropped, not rendered. 0x15 is in the reserved
     * 0x0E..0x20 range. */
    const uint8_t junk[] = {
        0x09,
        0x16,
        0xaa,
        0xfe,
        0x10,
        0xe2,
        0x02,
        'a',
        0x15,
        'b',
    };
    ble_adv_t j;
    ble_adv_parse(junk, sizeof junk, &j);
    seq(j.eddy_url, "http://ab", "reserved byte dropped");
}

static void test_eddystone_tlm(void)
{
    printf("Eddystone-TLM\n");

    /* 11 16 aafe  20 00  0b62  1880  0000007b  000d2f00
     * battery 2914 mV, temp 0x1880/256 = 24.5 C, uptime 864000 * 0.1 s = 1 day */
    const uint8_t adv[] = {
        0x02,
        0x01,
        0x06,
        0x11,
        0x16,
        0xaa,
        0xfe,
        0x20,
        0x00,
        0x0b,
        0x62,
        0x18,
        0x80,
        0x00,
        0x00,
        0x00,
        0x7b,
        0x00,
        0x0d,
        0x2f,
        0x00,
    };
    ble_adv_t a;
    CHECK(ble_adv_parse(adv, sizeof adv, &a), "parses");
    ieq(a.kind, BLE_KIND_EDDYSTONE_TLM, "classified");
    ieq(a.eddy_batt_mv, 2914, "battery in mV, big-endian");
    CHECK(a.has_eddy_temp && fabsf(a.eddy_temp_c - 24.5f) < 0.01f, "8.8 fixed-point temp");
    /* The units trap: the field counts tenths of a second. */
    ieq((long)a.eddy_uptime_s, 86400, "uptime converted from 0.1 s units");

    /* This is the counterexample the whole analysis turned on: a battery level
     * with no connection, because the FORMAT broadcasts it. */
    CHECK(a.eddy_batt_mv > 0, "battery known without connecting");

    /* 0x8000 means "no temperature sensor", not -128 C. */
    uint8_t nots[sizeof adv];
    memcpy(nots, adv, sizeof adv);
    nots[11] = 0x80;
    nots[12] = 0x00;
    ble_adv_t n;
    ble_adv_parse(nots, sizeof nots, &n);
    CHECK(!n.has_eddy_temp, "0x8000 is 'unsupported', not a temperature");

    /* One byte short of a TLM frame is not a TLM frame. */
    const uint8_t stub[] = {0x05, 0x16, 0xaa, 0xfe, 0x20, 0x00};
    ble_adv_t s;
    ble_adv_parse(stub, sizeof stub, &s);
    ieq(s.kind, BLE_KIND_UNKNOWN, "short TLM claims nothing");
    ieq(s.eddy_batt_mv, 0, "and invents no battery");
}

/* ----------------------------------------------------------- vendor formats */

static void test_apple_continuity(void)
{
    printf("Apple Continuity and Find My\n");

    /* AirPods announcing proximity pairing: Apple company id, type 0x07. */
    const uint8_t pods[] = {
        0x02,
        0x01,
        0x06,
        0x16,
        0xff,
        0x4c,
        0x00,
        0x07,
        0x19,
        0x01,
        0x20,
        0x2b,
        0x7b,
        0x41,
        0x98,
        0x8f,
        0x04,
        0x51,
        0xab,
        0x8f,
        0x05,
        0xc1,
        0xf0,
        0x12,
        0x00,
        0x00,
    };
    ble_adv_t a;
    CHECK(ble_adv_parse(pods, sizeof pods, &a), "parses");
    ieq(a.kind, BLE_KIND_APPLE_CONTINUITY, "Continuity");
    ieq(a.apple_type, BLE_APPLE_PROXIMITY_PAIR, "proximity pairing subtype");
    ieq(a.company, 0x004C, "Apple company id, byte-swapped");
    /* No connection was involved and none is possible: identification here is
     * everything we will ever get from these. */
    CHECK(!ble_kind_has_tx_reference(a.kind), "Continuity carries no tx reference");

    /* An AirTag in separated mode: same company, type 0x12. */
    const uint8_t tag[] = {0x07, 0xff, 0x4c, 0x00, 0x12, 0x19, 0x01, 0x00};
    ble_adv_t t;
    ble_adv_parse(tag, sizeof tag, &t);
    ieq(t.kind, BLE_KIND_APPLE_FINDMY, "Find My distinguished from Continuity");

    /* Find My also has its own service UUID, which must reach the same verdict
     * by a different route. */
    const uint8_t svc[] = {0x03, 0x03, 0x44, 0xfd};
    ble_adv_t v;
    ble_adv_parse(svc, sizeof svc, &v);
    ieq(v.kind, BLE_KIND_APPLE_FINDMY, "Find My by service UUID");
}

static void test_other_vendors(void)
{
    printf("Swift Pair, Fast Pair, Tile, Xiaomi, Tuya\n");

    const uint8_t swift[] = {0x06, 0xff, 0x06, 0x00, 0x03, 0x01, 0x80};
    ble_adv_t a;
    ble_adv_parse(swift, sizeof swift, &a);
    ieq(a.kind, BLE_KIND_MS_SWIFT_PAIR, "Swift Pair");

    /* Microsoft company id but not the Swift Pair scenario byte. */
    const uint8_t ms[] = {0x06, 0xff, 0x06, 0x00, 0x01, 0x01, 0x80};
    ble_adv_t m;
    ble_adv_parse(ms, sizeof ms, &m);
    ieq(m.kind, BLE_KIND_UNKNOWN, "Microsoft alone is not Swift Pair");

    const uint8_t fp[] = {0x06, 0x16, 0x2c, 0xfe, 0x00, 0x11, 0x22};
    ble_adv_t f;
    ble_adv_parse(fp, sizeof fp, &f);
    ieq(f.kind, BLE_KIND_GOOGLE_FAST_PAIR, "Fast Pair");

    const uint8_t tile[] = {0x03, 0x03, 0xed, 0xfe};
    ble_adv_t t;
    ble_adv_parse(tile, sizeof tile, &t);
    ieq(t.kind, BLE_KIND_TILE, "Tile by service UUID");

    /* The hallway thermometer from the analysis. */
    const uint8_t xiaomi[] = {
        0x02,
        0x01,
        0x06,
        0x15,
        0x16,
        0x95,
        0xfe,
        0x30,
        0x58,
        0x5b,
        0x05,
        0x07,
        0x9f,
        0x13,
        0xd0,
        0xa8,
        0x65,
        0x4c,
        0x08,
        0x10,
        0x04,
        0xd4,
        0x00,
        0xd1,
        0x01,
    };
    ble_adv_t x;
    ble_adv_parse(xiaomi, sizeof xiaomi, &x);
    ieq(x.kind, BLE_KIND_XIAOMI, "Xiaomi MiBeacon");
    ieq(x.svc_uuid, 0xFE95, "service UUID");
    ieq(x.svc_data_len, 18, "18 opaque bytes after the UUID");

    const uint8_t tuya[] = {0x05, 0xff, 0xd0, 0x07, 0x01, 0x02};
    ble_adv_t u;
    ble_adv_parse(tuya, sizeof tuya, &u);
    ieq(u.kind, BLE_KIND_TUYA, "Tuya");
}

/* ------------------------------------------------------- hostile  payloads */

static void test_malformed(void)
{
    printf("Malformed and hostile payloads\n");

    /* A length field claiming far more than the buffer holds. A parser that
     * trusts it reads 253 bytes past the end. */
    const uint8_t overrun[] = {0xff, 0x09, 'A', 'B'};
    ble_adv_t a;
    ble_adv_parse(overrun, sizeof overrun, &a);
    CHECK(a.truncated, "over-long length is flagged");
    CHECK(!a.has_name, "and nothing was taken from it");

    /* Off by exactly one: length says the value runs one byte past the end. */
    const uint8_t off_by_one[] = {0x04, 0x09, 'A', 'B'};   /* needs 5 bytes */
    ble_adv_t b;
    ble_adv_parse(off_by_one, sizeof off_by_one, &b);
    CHECK(b.truncated, "off-by-one overrun caught");

    /* Exactly fitting is NOT an overrun — the boundary must not be off by one
     * in the safe direction either, or valid advertisements get dropped. */
    const uint8_t exact[] = {0x03, 0x09, 'A', 'B'};
    ble_adv_t c;
    CHECK(ble_adv_parse(exact, sizeof exact, &c), "exactly-fitting AD parses");
    CHECK(!c.truncated, "exact fit is not truncation");
    seq(c.name, "AB", "and yields its value");

    /* Zero length terminates: everything after is padding, often uninitialised
     * stack on the sending side. Parsing it would leak someone's memory onto
     * our screen. */
    const uint8_t padded[] = {0x03, 0x09, 'A', 'B', 0x00, 0xff, 0xff, 0xff};
    ble_adv_t d;
    ble_adv_parse(padded, sizeof padded, &d);
    seq(d.name, "AB", "stopped at the zero length");
    CHECK(!d.has_mfg, "padding after the terminator was not parsed");
    CHECK(!d.truncated, "padding is not truncation");

    /* A type byte with no value at all (length 1). */
    const uint8_t empty_val[] = {0x01, 0x09, 0x01, 0x0a};
    ble_adv_t e;
    ble_adv_parse(empty_val, sizeof empty_val, &e);
    CHECK(!e.has_name, "zero-length name is not a name");
    CHECK(!e.has_tx_power, "zero-length tx power is not a power");

    /* Service data and manufacturer data need 2 bytes of UUID/company before
     * any payload; one byte is not enough to be either. */
    const uint8_t stub_svc[] = {0x02, 0x16, 0xaa};
    ble_adv_t f;
    ble_adv_parse(stub_svc, sizeof stub_svc, &f);
    CHECK(!f.has_svc_data, "one-byte service data rejected");
    const uint8_t stub_mfg[] = {0x02, 0xff, 0x4c};
    ble_adv_t g;
    ble_adv_parse(stub_mfg, sizeof stub_mfg, &g);
    CHECK(!g.has_mfg, "one-byte manufacturer data rejected");

    /* An odd-length UUID list: the trailing half-UUID must be ignored, not
     * assembled from one byte plus whatever follows. */
    const uint8_t odd[] = {0x06, 0x03, 0x0d, 0x18, 0x0a, 0x18, 0x0f};
    ble_adv_t h;
    ble_adv_parse(odd, sizeof odd, &h);
    ieq(h.uuid16_count, 2, "odd trailing byte dropped");

    /* More UUIDs than the array holds. */
    uint8_t many[2 + 2 * 12];
    many[0] = (uint8_t)(1 + 2 * 12);
    many[1] = 0x03;
    for (int i = 0; i < 12; i++) {
        many[2 + 2 * i] = (uint8_t)i;
        many[3 + 2 * i] = 0x18;
    }
    ble_adv_t k;
    ble_adv_parse(many, sizeof many, &k);
    ieq(k.uuid16_count, BLE_ADV_UUID16_MAX, "UUID list capped at the array size");

    /* A name longer than the field. */
    uint8_t longname[2 + 60];
    longname[0] = 61;
    longname[1] = 0x09;
    memset(longname + 2, 'x', 60);
    ble_adv_t l;
    ble_adv_parse(longname, sizeof longname, &l);
    ieq((long)strlen(l.name), BLE_ADV_NAME_MAX - 1, "name truncated to the buffer");
    CHECK(l.name[BLE_ADV_NAME_MAX - 1] == '\0', "and still NUL-terminated");

    /* Control bytes in a name reach a screen and a log. They must not survive. */
    const uint8_t esc[] = {0x07, 0x09, 'a', 0x1b, '[', '2', 'J', 'b'};
    ble_adv_t m;
    ble_adv_parse(esc, sizeof esc, &m);
    CHECK(strchr(m.name, 0x1b) == NULL, "escape byte scrubbed from the name");
    seq(m.name, "a.[2Jb", "control byte replaced, printable kept");

    /* Degenerate inputs. */
    ble_adv_t z;
    CHECK(!ble_adv_parse(NULL, 10, &z), "NULL data refused");
    CHECK(!ble_adv_parse((const uint8_t *)"", 0, &z), "zero length refused");
    CHECK(!ble_adv_parse((const uint8_t *)"\x00\x00\x00", 3, &z), "all-zero yields nothing");
    ieq(z.kind, BLE_KIND_UNKNOWN, "and a safe empty struct");
    const uint8_t one = 0x05;
    ble_adv_t p;
    ble_adv_parse(&one, 1, &p);
    CHECK(p.truncated, "a lone length byte is truncation");
    CHECK(ble_adv_parse(NULL, 0, NULL) == false, "NULL out refused");

    /* Every byte value as an AD type, none of which may crash or be understood
     * as something it is not. */
    for (int t = 0; t < 256; t++) {
        uint8_t probe[] = {0x03, (uint8_t)t, 0x41, 0x42};
        ble_adv_t q;
        ble_adv_parse(probe, sizeof probe, &q);
        CHECK(q.kind < BLE_KIND_COUNT, "classification stays in range");
    }
}

static void test_aliasing(void)
{
    printf("Pointer lifetime\n");

    /* svc_data and mfg_data point INTO the caller's buffer by design — the
     * header says so, and a caller that keeps them past the buffer's life gets
     * what it deserves. Pin the contract so nobody "fixes" it into a copy
     * without noticing the struct has no room for one. */
    const uint8_t adv[] = {0x05, 0x16, 0x95, 0xfe, 0xaa, 0xbb};
    ble_adv_t a;
    ble_adv_parse(adv, sizeof adv, &a);
    CHECK(a.svc_data == adv + 4, "service data aliases the input buffer");
    ieq(a.svc_data_len, 2, "and its length excludes the UUID");
}

int main(void)
{
    printf("ble_adv host tests\n");
    test_heart_rate_strap();
    test_mute_device();
    test_ibeacon();
    test_eddystone_url();
    test_eddystone_tlm();
    test_apple_continuity();
    test_other_vendors();
    test_malformed();
    test_aliasing();

    if (fails) {
        printf("%d FAILED\n", fails);
        return 1;
    }
    printf("ble_adv: all pass\n");
    return 0;
}
