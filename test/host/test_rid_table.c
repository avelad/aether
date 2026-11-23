/* Host test for the aircraft table, and for the rule that a drone stays out of
 * the Bluetooth scanner.
 *
 * The payloads are the same two captured off the air in test_odid.c. Everything
 * expected here is decoded by hand from those bytes or read off the
 * transmitter's own web UI.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "rid_table.h"
#include "svc_scan.h"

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

/* The 25-byte ODID payloads, already unwrapped from their BLE container. */
static const uint8_t LOCATION[25] = {0x12, 0x20, 0x5a, 0x3c, 0x00, 0x8b, 0x36, 0xde, 0xe2, 0x3a, 0xbf, 0x73,
    0xb6, 0x48, 0x08, 0x48, 0x08, 0x48, 0x08, 0x4b, 0x03, 0xa4, 0x13, 0x01, 0x00};
static const uint8_t BASIC_ID[25] = {0x02, 0x12, 0x54, 0x45, 0x53, 0x54, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30,
    0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x31, 0x00, 0x00, 0x00};
/* And the whole advertisement, container and all, for the routing test. */
static const uint8_t AD_LOCATION[] = {0x1e, 0x16, 0xfa, 0xff, 0x0d, 0x84, 0x12, 0x20, 0x5a, 0x3c, 0x00, 0x8b,
    0x36, 0xde, 0xe2, 0x3a, 0xbf, 0x73, 0xb6, 0x48, 0x08, 0x48, 0x08, 0x48, 0x08, 0x4b, 0x03, 0xa4, 0x13,
    0x01, 0x00};

static const uint8_t A1[6] = {0xde, 0xad, 0xbe, 0xef, 0x00, 0x01};
static const uint8_t A2[6] = {0xde, 0xad, 0xbe, 0xef, 0x00, 0x02};

/* --------------------------------------------------------- accumulation */

static void test_accumulates(void)
{
    printf("Messages accumulate into one aircraft\n");

    rid_table_t t;
    rid_table_reset(&t);

    /* Location first — the identity has not arrived yet, so the row is keyed by
     * address and has no UAS ID. */
    rid_aircraft_t *a =
        rid_table_ingest(&t, A1, ODID_TECH_BLE_LEGACY, -29, 0, LOCATION, sizeof LOCATION, 1000);
    CHECK(a != NULL, "location ingested");
    ieq((long)t.n, 1, "one aircraft");
    seq(a->uas_id, "", "no identity yet");
    CHECK(rid_has_position(a), "but it does have a position");
    ieq(a->odid.Location.Status, ODID_STATUS_AIRBORNE, "Airborne");

    /* Then Basic ID. The SAME row is promoted, not a second one created. */
    a = rid_table_ingest(&t, A1, ODID_TECH_BLE_LEGACY, -30, 0, BASIC_ID, sizeof BASIC_ID, 2000);
    ieq((long)t.n, 1, "still one aircraft");
    seq(a->uas_id, "TEST0000000000000001", "promoted to its UAS ID");

    /* And the position survived the Basic ID, which carries none. Assigning the
     * whole decoded struct instead of merging is what loses it — so this checks
     * the DATA, not a flag: rid_has_position() reads a bool that such a bug
     * leaves standing while the coordinates underneath are gone. */
    CHECK(rid_has_position(a), "the earlier position was not wiped");
    ieq(a->odid.Location.Status, ODID_STATUS_AIRBORNE, "...and its status is still there");
    CHECK(a->odid.Location.Latitude < -48.87 && a->odid.Location.Latitude > -48.88,
        "...and the latitude is still the captured one");
    CHECK(a->odid.Location.SpeedHorizontal > 14.9 && a->odid.Location.SpeedHorizontal < 15.1,
        "...and the speed");
    ieq(a->odid.BasicID[0].UAType, ODID_UATYPE_HELICOPTER_OR_MULTIROTOR, "and the type arrived");
    ieq((long)a->msg_count, 2, "two messages counted");
    ieq(a->first_seen_ms, 1000, "first seen is the first message");
    ieq(a->last_seen_ms, 2000, "last seen is the latest");
}

/* ------------------------------------------------ the rotating address */

static void test_address_rotation(void)
{
    printf("A transmitter that changes address mid-flight\n");

    rid_table_t t;
    rid_table_reset(&t);

    /* Known aircraft, on its first address. */
    rid_table_ingest(&t, A1, ODID_TECH_BLE_LEGACY, -29, 0, BASIC_ID, 25, 1000);
    rid_table_ingest(&t, A1, ODID_TECH_BLE_LEGACY, -29, 0, LOCATION, 25, 1100);
    ieq((long)t.n, 1, "one aircraft");

    /* It rotates. The first thing heard on the new address is a Location, which
     * carries no identity — so a second row legitimately appears. */
    rid_table_ingest(&t, A2, ODID_TECH_BLE_LEGACY, -31, 0, LOCATION, 25, 2000);
    ieq((long)t.n, 2, "an unidentified second row, as it must be");

    /* Then its Basic ID arrives on the new address, and the two are one. This
     * is the entire reason the key is the UAS ID and not the MAC. */
    rid_aircraft_t *a = rid_table_ingest(&t, A2, ODID_TECH_BLE_LEGACY, -31, 0, BASIC_ID, 25, 2100);
    ieq((long)t.n, 1, "merged back into one aircraft");
    ieq((long)t.merged, 1, "and the merge was counted");
    seq(a->uas_id, "TEST0000000000000001", "under its identity");
    CHECK(a->has_addr && memcmp(a->addr, A2, 6) == 0, "showing the address it uses now");
    ieq(a->first_seen_ms, 1000, "and the flight still starts when it started");
    ieq((long)a->msg_count, 4, "all four messages counted");
}

/* ------------------------------------------------------------- tracks */

static void test_track(void)
{
    printf("Track history\n");

    rid_table_t t;
    rid_table_reset(&t);
    rid_table_ingest(&t, A1, ODID_TECH_BLE_LEGACY, -29, 0, BASIC_ID, 25, 1000);

    /* The same position five times over. A hovering aircraft must not fill the
     * ring with one coordinate and push out the history of how it arrived. */
    for (int i = 0; i < 5; i++) {
        rid_table_ingest(&t, A1, ODID_TECH_BLE_LEGACY, -29, 0, LOCATION, 25, (uint32_t)(2000 + i * 100));
    }

    rid_point_t pts[RID_TRACK_POINTS];
    size_t n = rid_track_read(&t.e[0], pts, RID_TRACK_POINTS);
    ieq((long)n, 1, "five identical fixes make one track point");
    CHECK(pts[0].lat < -48.87 && pts[0].lat > -48.88, "at the captured latitude");

    ieq((long)rid_track_read(NULL, pts, 4), 0, "NULL aircraft");
    ieq((long)rid_track_read(&t.e[0], NULL, 4), 0, "NULL out");
    ieq((long)rid_track_read(&t.e[0], pts, 0), 0, "zero length");
}

/* ------------------------------------------------------------ ageing */

static void test_expiry(void)
{
    printf("Ageing\n");

    rid_table_t t;
    rid_table_reset(&t);
    rid_table_ingest(&t, A1, ODID_TECH_BLE_LEGACY, -29, 0, BASIC_ID, 25, 1000);
    ieq((long)rid_table_expire(&t, 1000 + 600000, 600000), 0, "exactly at the TTL survives");
    ieq((long)rid_table_expire(&t, 1001 + 600000, 600000), 1, "a millisecond past does not");
    ieq((long)t.n, 0, "and the table is empty");

    /* The millisecond clock wraps every 49.7 days. Ingested 4 s before the wrap
     * and asked 1 s after it, the real gap is 5120 ms. */
    rid_table_reset(&t);
    rid_table_ingest(&t, A1, ODID_TECH_BLE_LEGACY, -29, 0, BASIC_ID, 25, 0xFFFFF000u);
    ieq((long)rid_table_expire(&t, 0x00000400u, 600000), 0, "survives the rollover within TTL");
    ieq((long)t.n, 1, "still there");

    /* And the case that tells the two implementations apart: the same wrap with
     * a TTL SHORTER than the gap. An implementation that clamps a backwards
     * subtraction to zero keeps this aircraft for ever, and the check above
     * would never notice — it agrees with both. */
    ieq((long)rid_table_expire(&t, 0x00000400u, 5000), 1, "and expires across it when due");
    ieq((long)t.n, 0, "gone");
}

static void test_degenerate(void)
{
    printf("Degenerate input\n");

    rid_table_t t;
    rid_table_reset(&t);
    CHECK(rid_table_ingest(NULL, A1, ODID_TECH_BLE_LEGACY, 0, 0, BASIC_ID, 25, 0) == NULL, "NULL table");
    CHECK(rid_table_ingest(&t, A1, ODID_TECH_BLE_LEGACY, 0, 0, NULL, 25, 0) == NULL, "NULL payload");
    CHECK(rid_table_ingest(&t, A1, ODID_TECH_BLE_LEGACY, 0, 0, BASIC_ID, 0, 0) == NULL, "zero length");

    /* A payload that is not ODID at all must not become an aircraft. */
    uint8_t junk[25];
    memset(junk, 0xAA, sizeof junk);
    rid_table_ingest(&t, A1, ODID_TECH_BLE_LEGACY, 0, 0, junk, sizeof junk, 0);
    ieq((long)t.n, 0, "undecodable bytes make no aircraft");

    /* No address at all — the macOS case, where CoreBluetooth discloses none. */
    rid_aircraft_t *a = rid_table_ingest(&t, NULL, ODID_TECH_BLE_LEGACY, -40, 0, BASIC_ID, 25, 100);
    CHECK(a != NULL, "an aircraft with no address still lands");
    CHECK(!a->has_addr, "and is honest about not having one");
    seq(a->uas_id, "TEST0000000000000001", "identified by UAS ID alone");

    /* Full table. */
    rid_table_reset(&t);
    for (int i = 0; i < RID_MAX + 4; i++) {
        uint8_t addr[6] = {0, 0, 0, 0, 0, (uint8_t)i};
        rid_table_ingest(&t, addr, ODID_TECH_BLE_LEGACY, -50, 0, LOCATION, 25, 1000);
    }
    ieq((long)t.n, RID_MAX, "capped at RID_MAX");
    ieq((long)t.dropped, 4, "and the refusals are counted");
}

/* ============ the rule: a drone is not a Bluetooth gadget ============= */

static void write_feed(const char *path, const char *body)
{
    FILE *f = fopen(path, "w");
    if (!f) {
        printf("  FAIL: cannot write %s\n", path);
        fails++;
        return;
    }
    fputs(body, f);
    fclose(f);
}

static void test_not_in_ble_list(void)
{
    printf("Remote ID stays OUT of the Bluetooth device list\n");

    char base[256], feed[300];
    snprintf(base, sizeof base, "/tmp/aether_rid_route_fixture");
    snprintf(feed, sizeof feed, "%s", base);
    setenv("AETHER_SCAN_FEED", base, 1);

    /* Two advertisements: one a real drone, one an ordinary gadget. */
    char body[1024];
    char hex[128];
    size_t at = 0;
    for (size_t i = 0; i < sizeof AD_LOCATION; i++) {
        at += (size_t)snprintf(hex + at, sizeof hex - at, "%02x", AD_LOCATION[i]);
    }

    snprintf(body, sizeof body,
        "# fixture\n"
        "S\tble\t1\n"
        "S\tssid\t1\n"
        "B\taabbccddee01\t-29\t0\t%s\n"
        "B\taabbccddee02\t-60\t1\t0201060303aafe\n",
        hex);
    write_feed(feed, body);

    svc_scan_start();
    svc_scan_poll(1000);

    const scan_dev_table_t *dev = svc_scan_devices();
    const rid_table_t *air = svc_scan_aircraft();

    /* The whole point of the test. */
    ieq((long)air->n, 1, "the drone is in the aircraft table");
    ieq((long)dev->n, 1, "and NOT in the device list — only the gadget is there");
    CHECK(dev->n == 0 || memcmp(dev->e[0].addr, "\xaa\xbb\xcc\xdd\xee\x02", 6) == 0,
        "the device left in the list is the gadget, not the drone");

    /* And it decoded on the way through, rather than being merely filtered. */
    CHECK(rid_has_position(&air->e[0]), "the aircraft has its position");
    ieq(air->e[0].odid.Location.Status, ODID_STATUS_AIRBORNE, "Airborne");

    svc_scan_stop();
    remove(feed);
}

static void test_key(void)
{
    printf("One key across screens\n");

    rid_table_t t;
    rid_table_reset(&t);
    char k[ODID_ID_SIZE + 1];

    /* Heard through a Location only: no identity, so the key is the address.
     * The list, the detail and the map card each derived this inline and each
     * drifted — the card matched nothing at all because it compared against the
     * UAS ID alone, and an aircraft simply never appeared on it. */
    rid_table_ingest(&t, A1, ODID_TECH_BLE_LEGACY, -29, 0, LOCATION, 25, 1000);
    rid_key(&t.e[0], k, sizeof k);
    seq(k, "DE:AD:BE:EF:00:01",
        "an unidentified aircraft is keyed by its address,\n                         and spelled the way the "
        "list shows it");

    /* Then its Basic ID arrives and the key becomes the identity. */
    rid_table_ingest(&t, A1, ODID_TECH_BLE_LEGACY, -29, 0, BASIC_ID, 25, 1100);
    rid_key(&t.e[0], k, sizeof k);
    seq(k, "TEST0000000000000001", "and by its UAS ID once it says one");

    rid_key(NULL, k, sizeof k);
    seq(k, "", "NULL aircraft yields an empty key, not a crash");
    rid_key(&t.e[0], NULL, 8);       /* must not crash */
    rid_key(&t.e[0], k, 0);
}

/* ------------------------------------------------------- arrivals queue */

/* The captured Basic ID frame with a different UAS ID written into it. Bytes
 * 2..21 are the ID field; everything else stays the frame that came off the
 * air, so this tests the real decode path rather than a fabricated one. */
static void basic_with_id(uint8_t out[25], const char *id)
{
    memcpy(out, BASIC_ID, 25);
    memset(out + 2, 0, 20);
    size_t n = strlen(id);
    if (n > 20) {
        n = 20;
    }
    memcpy(out + 2, id, n);
}

static void test_arrivals(void)
{
    printf("New aircraft are announced once each\n");
    rid_table_t t = {0};
    char key[64];
    uint8_t frame[25];

    CHECK(!rid_table_take_new(&t, key, sizeof key), "an empty table announces nothing");

    basic_with_id(frame, "ALPHA0001");
    rid_table_ingest(&t, A1, ODID_TECH_BLE_LEGACY, -40, 0, frame, 25, 1000);
    ieq((long)t.arrivals, 1, "one arrival");
    CHECK(rid_table_take_new(&t, key, sizeof key), "it is announced");
    seq(key, "ALPHA0001", "announced by its UAS ID, not by its address");
    CHECK(!rid_table_take_new(&t, key, sizeof key), "and only once");

    /* More of the same aircraft is not another arrival. */
    rid_table_ingest(&t, A1, ODID_TECH_BLE_LEGACY, -41, 0, frame, 25, 2000);
    ieq((long)t.arrivals, 1, "a second message is not a second aircraft");
    CHECK(!rid_table_take_new(&t, key, sizeof key), "nothing announced");

    /* The same aircraft on a NEW address. rid_table merges it, and a merge is
     * an aircraft learning its name — not an arrival. Without this, a
     * transmitter that rotates its address would notify on every rotation,
     * which is the failure mode this whole queue exists to avoid. */
    rid_table_ingest(&t, A2, ODID_TECH_BLE_LEGACY, -42, 0, frame, 25, 3000);
    CHECK(!rid_table_take_new(&t, key, sizeof key), "a rotated address does not announce a second aircraft");

    /* A genuinely different aircraft does. */
    uint8_t a3[6] = {0xde, 0xad, 0xbe, 0xef, 0x00, 0x03};
    basic_with_id(frame, "BRAVO0002");
    rid_table_ingest(&t, a3, ODID_TECH_BLE_LEGACY, -43, 0, frame, 25, 4000);
    CHECK(rid_table_take_new(&t, key, sizeof key), "a different aircraft announces");
    seq(key, "BRAVO0002", "and by its own id");

    /* The queue is deliberately small. Overflowing must drop the excess, not
     * run off the end of the buffer. */
    for (int i = 0; i < RID_NEW_QUEUE + 4; i++) {
        uint8_t a[6] = {0x99, 0x99, 0x99, 0x99, 0x99, (uint8_t)i};
        char id[32];
        snprintf(id, sizeof id, "SWARM%02d", i);
        basic_with_id(frame, id);
        rid_table_ingest(&t, a, ODID_TECH_BLE_LEGACY, -50, 0, frame, 25, 5000 + (uint32_t)i);
    }
    int drained = 0;
    while (rid_table_take_new(&t, key, sizeof key)) {
        drained++;
    }
    ieq(drained, RID_NEW_QUEUE, "overflow drops the excess, it does not overrun");
}

/* Measured on V1, against a transmitter cycling BT4, BT5, Wi-Fi
 * Beacon and NAN with one address per carrier: every return to Bluetooth
 * begins with a Location from an address the table does not hold, which must
 * not make a second row -- announced at once, by MAC -- before its Basic ID
 * folds it back in: one aircraft, a "new aircraft" notification per cycle. */
static void test_unidentified_rows_wait_for_a_name(void)
{
    printf("A row known only by address is not announced until it has a name\n");
    rid_table_t t = {0};
    char key[64];

    /* First sighting is a Location: no name yet, so nothing to say. */
    rid_table_ingest(&t, A1, ODID_TECH_BLE_LEGACY, -40, 0, LOCATION, 25, 1000);
    CHECK(!rid_table_take_new(&t, key, sizeof key), "an address alone is not announced at once");
    rid_table_ingest(&t, A1, ODID_TECH_BLE_LEGACY, -40, 0, BASIC_ID, 25, 1500);
    CHECK(rid_table_take_new(&t, key, sizeof key), "the name announces it");
    seq(key, "TEST0000000000000001", "by its UAS ID, not by the address it was first heard on");
    CHECK(!rid_table_take_new(&t, key, sizeof key), "once");

    /* Back on another carrier's address, Location first again. */
    rid_table_ingest(&t, A2, ODID_TECH_BLE_LEGACY, -41, 0, LOCATION, 25, 60000);
    CHECK(!rid_table_take_new(&t, key, sizeof key), "a known aircraft on another address is not new");
    rid_table_ingest(&t, A2, ODID_TECH_BLE_LEGACY, -41, 0, BASIC_ID, 25, 60500);
    ieq((long)t.n, 1, "folded back into one aircraft");
    CHECK(!rid_table_take_new(&t, key, sizeof key), "and the merge announces nothing");

    /* A transmitter that never sends its Basic ID is still an aircraft: it is
     * announced by address once the grace has passed, from the periodic
     * expiry sweep even if it has gone quiet meanwhile. */
    uint8_t a3[6] = {0xde, 0xad, 0xbe, 0xef, 0x00, 0x03};
    rid_table_reset(&t);
    rid_table_ingest(&t, a3, ODID_TECH_BLE_LEGACY, -45, 0, LOCATION, 25, 100000);
    rid_table_expire(&t, 100000 + RID_ANNOUNCE_GRACE_MS - 1, 600000);
    CHECK(!rid_table_take_new(&t, key, sizeof key), "not before the grace");
    rid_table_expire(&t, 100000 + RID_ANNOUNCE_GRACE_MS, 600000);
    CHECK(rid_table_take_new(&t, key, sizeof key), "announced by address after the grace");
    seq(key, "DE:AD:BE:EF:00:03", "under the address, the only name it has");
}

int main(void)
{
    printf("rid_table host tests\n");
    test_accumulates();
    test_address_rotation();
    test_track();
    test_expiry();
    test_degenerate();
    test_key();
    test_not_in_ble_list();
    test_arrivals();
    test_unidentified_rows_wait_for_a_name();

    if (fails) {
        printf("%d FAILED\n", fails);
        return 1;
    }
    printf("rid_table: all pass\n");
    return 0;
}
