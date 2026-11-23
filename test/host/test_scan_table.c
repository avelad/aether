/* Host test for the device and network tables: no hardware, no radio.
 *
 * The clock is a plain variable, so the ageing and rollover cases are ordinary
 * arithmetic rather than something you wait 49 days to observe. Every expected
 * ordering is worked out by hand from the inputs.
 */
#include <stdio.h>
#include <string.h>
#include <math.h>

#include "scan_table.h"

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

/* Addresses that differ only in the last byte, so ordering can never be an
 * accident of memcmp on the earlier ones. */
static void mk_addr(uint8_t out[6], uint8_t last)
{
    static const uint8_t base[6] = {0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0x00};
    memcpy(out, base, 6);
    out[5] = last;
}

static scan_dev_t *obs(scan_dev_table_t *t, uint8_t id, int8_t rssi, uint32_t ms)
{
    uint8_t a[6];
    mk_addr(a, id);
    return scan_dev_observe(t, a, SCAN_ADDR_PUBLIC, rssi, true, NULL, 1.0f, ms);
}

/* ------------------------------------------------------------ dedup */

static void test_dedup(void)
{
    printf("Deduplication\n");

    scan_dev_table_t t;
    scan_dev_reset(&t);

    /* A device advertising every 100 ms is 600 reports a minute. One row. */
    for (int i = 0; i < 50; i++) {
        obs(&t, 1, -60, (uint32_t)(1000 + i * 100));
    }
    ieq((long)t.n, 1, "fifty sightings make one row");
    ieq((long)t.e[0].sightings, 50, "but the count is kept");
    ieq(t.e[0].first_seen_ms, 1000, "first seen never moves");
    ieq(t.e[0].last_seen_ms, 5900, "last seen tracks the newest");

    obs(&t, 2, -70, 6000);
    ieq((long)t.n, 2, "a different address makes a second row");

    uint8_t a1[6];
    mk_addr(a1, 1);
    CHECK(scan_dev_find(&t, a1) == &t.e[0], "find returns the row");
    uint8_t a9[6];
    mk_addr(a9, 9);
    CHECK(scan_dev_find(&t, a9) == NULL, "and NULL for a stranger");
}

static void test_smoothing_and_fields(void)
{
    printf("Smoothing and field merging\n");

    scan_dev_table_t t;
    scan_dev_reset(&t);
    uint8_t a[6];
    mk_addr(a, 1);

    /* alpha 0.5: seed -60, then -40 -> -50, then -40 -> -45. */
    scan_dev_observe(&t, a, SCAN_ADDR_PUBLIC, -60, true, NULL, 0.5f, 100);
    CHECK(fabsf(t.e[0].rssi.value - -60.0f) < 0.01f, "seeded with the first sample");
    scan_dev_observe(&t, a, SCAN_ADDR_PUBLIC, -40, true, NULL, 0.5f, 200);
    CHECK(fabsf(t.e[0].rssi.value - -50.0f) < 0.01f, "smoothed, not replaced");
    scan_dev_observe(&t, a, SCAN_ADDR_PUBLIC, -40, true, NULL, 0.5f, 300);
    CHECK(fabsf(t.e[0].rssi.value - -45.0f) < 0.01f, "and again");
    ieq(t.e[0].rssi_last, -40, "the raw sample is kept too");

    /* A shortened name arrives, then the complete one: the complete one wins.
     * Then a payload with no name at all: the name must survive. */
    ble_adv_t s = {0};
    s.has_name = true;
    s.name_complete = false;
    strcpy(s.name, "Pol");
    scan_dev_observe(&t, a, SCAN_ADDR_PUBLIC, -50, true, &s, 0.5f, 400);
    seq(t.e[0].name, "Pol", "shortened name taken when nothing better");

    ble_adv_t c = {0};
    c.has_name = true;
    c.name_complete = true;
    strcpy(c.name, "Polar H10");
    scan_dev_observe(&t, a, SCAN_ADDR_PUBLIC, -50, true, &c, 0.5f, 500);
    seq(t.e[0].name, "Polar H10", "complete name replaces the short one");

    ble_adv_t none = {0};
    scan_dev_observe(&t, a, SCAN_ADDR_PUBLIC, -50, true, &none, 0.5f, 600);
    seq(t.e[0].name, "Polar H10", "a nameless advertisement does not erase it");

    /* Same for the classification: one anonymous frame must not make an
     * identified device flicker back to Unknown on screen. */
    ble_adv_t k = {0};
    k.kind = BLE_KIND_TILE;
    scan_dev_observe(&t, a, SCAN_ADDR_PUBLIC, -50, true, &k, 0.5f, 700);
    ieq(t.e[0].kind, BLE_KIND_TILE, "kind recorded");
    scan_dev_observe(&t, a, SCAN_ADDR_PUBLIC, -50, true, &none, 0.5f, 800);
    ieq(t.e[0].kind, BLE_KIND_TILE, "and not cleared by an anonymous frame");
}

/* An Eddystone beacon does not send one kind of frame. It rotates UID, URL and
 * TLM from a single address, seconds apart, and that is the case the table has
 * to survive: the obvious storage — one union, last frame wins — makes the URL
 * visible for about a second in every three and absent the rest of the time,
 * which on screen looks like a bug in the radio rather than a bug here. */
static void test_eddystone_rotation(void)
{
    printf("eddystone rotation:\n");
    scan_dev_table_t t;
    scan_dev_reset(&t);
    const uint8_t a[6] = {0xAA, 0xBB, 0xCC, 0x01, 0x02, 0x03};

    ble_adv_t url = {0};
    url.kind = BLE_KIND_EDDYSTONE_URL;
    url.eddy_tx_0m = -20;
    snprintf(url.eddy_url, sizeof url.eddy_url, "https://aether.example/p");

    ble_adv_t tlm = {0};
    tlm.kind = BLE_KIND_EDDYSTONE_TLM;
    tlm.eddy_batt_mv = 2900;
    tlm.has_eddy_temp = true;
    tlm.eddy_temp_c = 21.5f;
    tlm.eddy_uptime_s = 86400;

    scan_dev_observe(&t, a, SCAN_ADDR_PUBLIC, -55, false, &url, 0.5f, 1000);
    scan_dev_observe(&t, a, SCAN_ADDR_PUBLIC, -55, false, &tlm, 0.5f, 2000);

    const scan_dev_t *d = &t.e[0];
    ieq(t.n, 1, "one beacon, not two");

    /* The point of the whole change. */
    CHECK(d->has_url, "the URL survived the TLM frame that followed it");
    seq(d->url, "https://aether.example/p", "and it is the URL that was sent");
    CHECK(d->has_tlm, "the telemetry was kept too");
    ieq(d->tlm_batt_mv, 2900, "battery");
    ieq((long)d->tlm_uptime_s, 86400, "uptime");

    /* And the row must not have been relabelled by the telemetry. */
    ieq(d->kind, BLE_KIND_EDDYSTONE_URL, "TLM did not rename a URL beacon");

    /* The other order, because a device is not guaranteed to introduce itself
     * first — we might tune in mid-rotation. */
    scan_dev_reset(&t);
    scan_dev_observe(&t, a, SCAN_ADDR_PUBLIC, -55, false, &tlm, 0.5f, 1000);
    ieq(t.e[0].kind, BLE_KIND_EDDYSTONE_TLM, "TLM alone is all we know at first");
    scan_dev_observe(&t, a, SCAN_ADDR_PUBLIC, -55, false, &url, 0.5f, 2000);
    ieq(t.e[0].kind, BLE_KIND_EDDYSTONE_URL, "and the URL frame identifies it");
    CHECK(t.e[0].has_tlm && t.e[0].has_url, "both halves kept, whichever came first");
}

/* iBeacon and Apple Continuity: the fields the detail screens exist to show. */
static void test_payload_kept(void)
{
    printf("payload:\n");
    scan_dev_table_t t;
    scan_dev_reset(&t);
    const uint8_t a[6] = {1, 2, 3, 4, 5, 6};

    ble_adv_t ib = {0};
    ib.kind = BLE_KIND_IBEACON;
    ib.ibeacon_major = 42;
    ib.ibeacon_minor = 7;
    ib.ibeacon_tx_1m = -59;
    for (int i = 0; i < 16; i++) {
        ib.ibeacon_uuid[i] = (uint8_t)(0xF0 + i);
    }
    scan_dev_observe(&t, a, SCAN_ADDR_PUBLIC, -70, false, &ib, 0.5f, 100);

    CHECK(t.e[0].has_ibeacon, "the iBeacon payload reached the table");
    ieq(t.e[0].ibeacon_major, 42, "major");
    ieq(t.e[0].ibeacon_minor, 7, "minor");
    ieq(t.e[0].ibeacon_uuid[0], 0xF0, "UUID first byte");
    ieq(t.e[0].ibeacon_uuid[15], 0xFF, "UUID last byte");

    /* A later anonymous advertisement from the same beacon must not erase it —
     * the same rule the name and the company already follow. */
    ble_adv_t none = {0};
    scan_dev_observe(&t, a, SCAN_ADDR_PUBLIC, -70, false, &none, 0.5f, 200);
    CHECK(t.e[0].has_ibeacon, "an anonymous frame did not erase the payload");
    ieq(t.e[0].ibeacon_major, 42, "and did not blank the major");

    const uint8_t b[6] = {9, 9, 9, 9, 9, 9};
    ble_adv_t ap = {0};
    ap.kind = BLE_KIND_APPLE_CONTINUITY;
    ap.apple_type = BLE_APPLE_PROXIMITY_PAIR;
    scan_dev_observe(&t, b, SCAN_ADDR_RANDOM_STATIC, -50, false, &ap, 0.5f, 300);
    CHECK(t.e[1].has_apple_type, "the Continuity type reached the table");
    ieq(t.e[1].apple_type, BLE_APPLE_PROXIMITY_PAIR, "and is the one sent");

    /* A device that never said any of this must not claim it did. */
    const uint8_t c[6] = {7, 7, 7, 7, 7, 7};
    scan_dev_observe(&t, c, SCAN_ADDR_PUBLIC, -80, true, &none, 0.5f, 400);
    CHECK(!t.e[2].has_ibeacon, "a plain device claims no iBeacon");
    CHECK(!t.e[2].has_url && !t.e[2].has_tlm, "nor a URL nor telemetry");
    CHECK(!t.e[2].has_apple_type, "nor a Continuity type");
}

/* Filters. Every one has to be derivable from what an advertisement offers, and
 * the interesting assertions here are the ones that prove a filter does NOT
 * quietly hide something it has no business hiding. */
static void test_filters(void)
{
    printf("filters:\n");
    scan_dev_table_t t;
    scan_dev_reset(&t);

    ble_adv_t named = {0};
    named.has_name = true;
    named.name_complete = true;
    snprintf(named.name, sizeof named.name, "Polar H10");
    named.kind = BLE_KIND_UNKNOWN;

    ble_adv_t beacon = {0};
    beacon.kind = BLE_KIND_IBEACON;

    const uint8_t a[6] = {1, 1, 1, 1, 1, 1};   /* named, connectable, strong, unknown */
    const uint8_t b[6] = {2, 2, 2, 2, 2, 2};   /* anonymous, not connectable, weak, iBeacon */
    const uint8_t c[6] = {3, 3, 3, 3, 3, 3};   /* nothing at all */
    scan_dev_observe(&t, a, SCAN_ADDR_PUBLIC, -40, true, &named, 1.0f, 100);
    scan_dev_observe(&t, b, SCAN_ADDR_PUBLIC, -88, false, &beacon, 1.0f, 100);
    scan_dev_observe(&t, c, SCAN_ADDR_PUBLIC, -60, true, NULL, 1.0f, 100);

    const scan_filter_t none = {0};
    CHECK(!scan_filter_any(&none), "an empty filter is not a filter");
    ieq((long)scan_dev_count_passing(&t, &none), 3, "and passes everything");
    ieq((long)scan_dev_count_passing(&t, NULL), 3, "as does no filter at all");

    const scan_filter_t f_named = {.named = true};
    ieq((long)scan_dev_count_passing(&t, &f_named), 1, "only the named one");

    const scan_filter_t f_conn = {.connectable = true};
    ieq((long)scan_dev_count_passing(&t, &f_conn), 2, "the two connectable ones");

    const scan_filter_t f_near = {.near = true};
    ieq((long)scan_dev_count_passing(&t, &f_near), 2, "-40 and -60 are near, -88 is not");

    const scan_filter_t f_ident = {.identified = true};
    ieq((long)scan_dev_count_passing(&t, &f_ident), 1, "only the iBeacon was identified");

    /* Combined, and the combination is AND: a device must satisfy all of them.
     * The beacon is identified but neither named nor connectable. */
    const scan_filter_t both = {.identified = true, .connectable = true};
    ieq((long)scan_dev_count_passing(&t, &both), 0, "filters combine with AND, not OR");

    /* The EMA, not the last sample. A device sitting on the boundary must not
     * blink in and out of the list as the signal wanders a dB — which is the
     * whole reason the table smooths at all. */
    scan_dev_reset(&t);
    const uint8_t d[6] = {4, 4, 4, 4, 4, 4};
    scan_dev_observe(&t, d, SCAN_ADDR_PUBLIC, -60, true, NULL, 0.25f, 100);
    scan_dev_observe(&t, d, SCAN_ADDR_PUBLIC, -95, true, NULL, 0.25f, 200);
    CHECK(t.e[0].rssi_last < SCAN_NEAR_DBM, "the raw sample dropped below the line");
    CHECK(scan_dev_passes(&t.e[0], &f_near), "but one bad sample does not drop it out of the near list");

    CHECK(!scan_dev_passes(NULL, &none), "a NULL device passes nothing");
}

/* Advertised services. The list is a menu, and the interesting behaviour is how
 * two advertisements from one device combine — because a device alternates
 * between frames and last-wins would blank the list every other time. */
static void test_services(void)
{
    printf("services:\n");
    scan_dev_table_t t;
    scan_dev_reset(&t);
    const uint8_t a[6] = {5, 5, 5, 5, 5, 5};

    /* First frame: an INCOMPLETE list, which is what a busy 31 bytes produces. */
    ble_adv_t f1 = {0};
    f1.uuid16_count = 2;
    f1.uuid16[0] = 0x180D;              /* Heart Rate */
    f1.uuid16[1] = 0x180A;              /* Device Information */
    f1.uuid16_complete = false;
    scan_dev_observe(&t, a, SCAN_ADDR_PUBLIC, -60, true, &f1, 1.0f, 100);

    ieq(t.e[0].uuid16_count, 2, "two services from the first frame");
    CHECK(!t.e[0].uuid16_complete, "and the list is marked incomplete");

    /* Second frame: the name and nothing else. The services must survive. */
    ble_adv_t f2 = {0};
    f2.has_name = true;
    f2.name_complete = true;
    snprintf(f2.name, sizeof f2.name, "Polar H10");
    scan_dev_observe(&t, a, SCAN_ADDR_PUBLIC, -60, true, &f2, 1.0f, 200);
    ieq(t.e[0].uuid16_count, 2, "a frame carrying no services did not blank them");

    /* Third frame: a repeat plus one new. Merged, not duplicated. */
    ble_adv_t f3 = {0};
    f3.uuid16_count = 2;
    f3.uuid16[0] = 0x180D;              /* already known */
    f3.uuid16[1] = 0x180F;              /* Battery -- the one §11.8 says gets dropped */
    scan_dev_observe(&t, a, SCAN_ADDR_PUBLIC, -60, true, &f3, 1.0f, 300);
    ieq(t.e[0].uuid16_count, 3, "the new one was added, the repeat was not");

    /* A COMPLETE list supersedes: it is authoritative, where the others were
     * whatever fitted. */
    ble_adv_t f4 = {0};
    f4.uuid16_count = 1;
    f4.uuid16[0] = 0x1812;              /* HID, and nothing else */
    f4.uuid16_complete = true;
    scan_dev_observe(&t, a, SCAN_ADDR_PUBLIC, -60, true, &f4, 1.0f, 400);
    ieq(t.e[0].uuid16_count, 1, "a complete list replaces the accumulated guesses");
    ieq(t.e[0].uuid16[0], 0x1812, "with what it actually said");
    CHECK(t.e[0].uuid16_complete, "and the list is now complete");

    /* More services than the table can hold must not run off the end. */
    scan_dev_reset(&t);
    ble_adv_t big = {0};
    big.uuid16_count = BLE_ADV_UUID16_MAX;
    for (int i = 0; i < BLE_ADV_UUID16_MAX; i++) {
        big.uuid16[i] = (uint16_t)(0x1800 + i);
    }
    scan_dev_observe(&t, a, SCAN_ADDR_PUBLIC, -60, true, &big, 1.0f, 100);
    ble_adv_t more = {0};
    more.uuid16_count = 2;
    more.uuid16[0] = 0xFE59;
    more.uuid16[1] = 0xFEAA;
    scan_dev_observe(&t, a, SCAN_ADDR_PUBLIC, -60, true, &more, 1.0f, 200);
    ieq(t.e[0].uuid16_count, BLE_ADV_UUID16_MAX, "the list stops at its capacity");

    /* The names, since the screen shows those rather than hex where it can. */
    seq(ble_svc_name(0x180D), "Heart Rate", "a named service");
    seq(ble_svc_name(0x180A), "Device Information", "another");
    CHECK(ble_svc_name(0x1234) == NULL, "an unnamed one returns NULL, not a guess");
}

/* Which networks need what typed in. The C5 and C6 both support WPA3-Personal
 * and OWE out of the box, so the only thing this device genuinely cannot do is
 * a captive portal — it has no browser. Nothing here may answer "unsupported". */
static void test_credentials(void)
{
    printf("credentials:\n");
    ieq(scan_auth_credentials(SCAN_AUTH_OPEN), SCAN_CRED_NONE, "open needs nothing");
    ieq(scan_auth_credentials(SCAN_AUTH_OWE), SCAN_CRED_NONE, "OWE needs nothing typed");
    /* ...but OWE is NOT open, and the two questions must not collapse into one:
     * one decides whether to show a field, the other whether to warn about the
     * traffic being readable. */
    CHECK(!scan_auth_is_open(SCAN_AUTH_OWE), "OWE is still not an open network");
    CHECK(scan_auth_is_open(SCAN_AUTH_OPEN), "open is");

    ieq(scan_auth_credentials(SCAN_AUTH_WPA2_PSK), SCAN_CRED_PSK, "WPA2");
    ieq(scan_auth_credentials(SCAN_AUTH_WPA3_PSK), SCAN_CRED_PSK, "WPA3 is one password too");
    ieq(scan_auth_credentials(SCAN_AUTH_WPA2_WPA3_PSK), SCAN_CRED_PSK, "and so is transition mode");
    ieq(scan_auth_credentials(SCAN_AUTH_WAPI_PSK), SCAN_CRED_PSK, "WAPI");
    ieq(scan_auth_credentials(SCAN_AUTH_WEP), SCAN_CRED_PSK, "WEP");

    ieq(scan_auth_credentials(SCAN_AUTH_ENTERPRISE), SCAN_CRED_ENTERPRISE, "enterprise");
    ieq(scan_auth_credentials(SCAN_AUTH_WPA3_ENT_192), SCAN_CRED_ENTERPRISE, "and the 192-bit suite");

    /* Every value in the enum must be answerable. A new auth type that falls
     * through to a screen with no fields is one nobody can join. */
    for (int a = 0; a < SCAN_AUTH_COUNT; a++) {
        const scan_cred_t c = scan_auth_credentials((scan_auth_t)a);
        if (c != SCAN_CRED_NONE && c != SCAN_CRED_PSK && c != SCAN_CRED_ENTERPRISE) {
            printf("  FAIL: auth %d has no credential shape\n", a);
            fails++;
        }
    }
}

static void test_tx_reference(void)
{
    printf("Beacon reference power\n");

    scan_dev_table_t t;
    scan_dev_reset(&t);
    uint8_t a[6];
    mk_addr(a, 1);

    ble_adv_t ib = {0};
    ib.kind = BLE_KIND_IBEACON;
    ib.ibeacon_tx_1m = -59;
    scan_dev_observe(&t, a, SCAN_ADDR_PUBLIC, -70, true, &ib, 1.0f, 100);
    CHECK(t.e[0].has_tx_ref, "iBeacon reference taken");
    ieq(t.e[0].tx_ref, -59, "at 1 m, used as-is");

    /* Eddystone advertises power at 0 m; the model wants 1 m. The spec's own
     * correction is -41 dB, and forgetting it makes every Eddystone beacon
     * appear about a hundred times further away than it is. */
    uint8_t b[6];
    mk_addr(b, 2);
    ble_adv_t ed = {0};
    ed.kind = BLE_KIND_EDDYSTONE_URL;
    ed.eddy_tx_0m = -18;
    scan_dev_observe(&t, b, SCAN_ADDR_PUBLIC, -70, true, &ed, 1.0f, 100);
    CHECK(t.e[1].has_tx_ref, "Eddystone reference taken");
    ieq(t.e[1].tx_ref, -59, "converted from 0 m to 1 m");

    /* Continuity carries no reference at all, so the app must fall back to a
     * default rather than to zero. */
    uint8_t c[6];
    mk_addr(c, 3);
    ble_adv_t ap = {0};
    ap.kind = BLE_KIND_APPLE_CONTINUITY;
    scan_dev_observe(&t, c, SCAN_ADDR_PUBLIC, -70, true, &ap, 1.0f, 100);
    CHECK(!t.e[2].has_tx_ref, "Continuity offers no reference");
}

/* -------------------------------------------------------------- ageing */

static void test_ageing(void)
{
    printf("Ageing\n");

    scan_dev_table_t t;
    scan_dev_reset(&t);
    obs(&t, 1, -50, 1000);
    obs(&t, 2, -60, 5000);
    obs(&t, 3, -70, 9000);
    ieq((long)t.n, 3, "three rows");

    /* At t=12000 with a 5 s TTL: #1 is 11 s old (gone), #2 is 7 s (gone),
     * #3 is 3 s (stays). */
    ieq((long)scan_dev_age(&t, 12000, 5000), 2, "two expired");
    ieq((long)t.n, 1, "one left");
    ieq(t.e[0].addr[5], 3, "and it is the freshest");

    /* Exactly at the TTL is still alive — the boundary must not be off by one
     * in the direction that makes rows blink out early. */
    scan_dev_reset(&t);
    obs(&t, 1, -50, 1000);
    ieq((long)scan_dev_age(&t, 6000, 5000), 0, "exactly TTL survives");
    ieq((long)scan_dev_age(&t, 6001, 5000), 1, "one ms past TTL does not");

    /* Ageing must compact, not leave holes: the rows that remain have to be
     * contiguous or every consumer reads freed entries. */
    scan_dev_reset(&t);
    for (uint8_t i = 1; i <= 5; i++) {
        obs(&t, i, (int8_t)(-50 - i), 1000 * i);
    }
    scan_dev_age(&t, 3500, 1000);          /* keeps only #3 (3000) */
    ieq((long)t.n, 1, "compacted to one");
    ieq(t.e[0].addr[5], 3, "and it is the right one");
}

static void test_clock_rollover(void)
{
    printf("Millisecond rollover\n");

    /* uint32 milliseconds wrap every 49.7 days. A table that compares raw
     * timestamps instead of unsigned differences expires everything exactly
     * once, months into an uptime nobody is watching. */
    scan_dev_table_t t;
    scan_dev_reset(&t);

    const uint32_t before = 0xFFFFF000u;    /* ~4 s before the wrap */
    obs(&t, 1, -50, before);

    const uint32_t after = 0x00000400u;     /* ~1 s after it */
    /* Real gap: (0x100000000 - 0xFFFFF000) + 0x400 = 0x1000 + 0x400 = 5120 ms */
    ieq((long)scan_dev_age(&t, after, 6000), 0, "survives the wrap within TTL");
    ieq((long)t.n, 1, "row still there");
    ieq((long)scan_dev_age(&t, after, 5000), 1, "and expires across it when due");

    /* Observing across the wrap must update, not duplicate. */
    scan_dev_reset(&t);
    obs(&t, 1, -50, before);
    obs(&t, 1, -55, after);
    ieq((long)t.n, 1, "no duplicate row across the wrap");
    ieq(t.e[0].last_seen_ms, after, "last seen moved to the wrapped value");
}

/* ------------------------------------------------------------ eviction */

static void test_eviction(void)
{
    printf("Eviction when full\n");

    scan_dev_table_t t;
    scan_dev_reset(&t);

    /* Fill it so that OLDEST and WEAKEST are deliberately different rows —
     * otherwise the two policies agree by accident and the test proves nothing.
     * Row 0 is the strongest signal AND the stalest; the last row is the
     * faintest AND the freshest. */
    obs(&t, 0, -30, 1000);                                   /* strong, stale */
    for (int i = 1; i < SCAN_DEV_MAX - 1; i++) {
        obs(&t, (uint8_t)i, (int8_t)-50, (uint32_t)(2000 + i * 10));
    }
    obs(&t, (uint8_t)(SCAN_DEV_MAX - 1), -95, 8000);         /* faint, fresh */
    ieq((long)t.n, SCAN_DEV_MAX, "table full");

    uint8_t nw[6];
    mk_addr(nw, 200);
    scan_dev_t *e = scan_dev_observe(&t, nw, SCAN_ADDR_PUBLIC, -60, true, NULL, 1.0f, 9000);
    CHECK(e != NULL, "the newcomer got a row");
    ieq((long)t.n, SCAN_DEV_MAX, "table still full, not grown");

    /* The stale-but-strong row goes. */
    uint8_t gone[6];
    mk_addr(gone, 0);
    CHECK(scan_dev_find(&t, gone) == NULL, "the oldest-seen row was evicted");
    /* ...and the faintest row survives, because it is HERE. Evicting by signal
     * would have thrown away a present device to keep one that left. */
    uint8_t faint[6];
    mk_addr(faint, SCAN_DEV_MAX - 1);
    CHECK(scan_dev_find(&t, faint) != NULL, "the weakest row survived: it is present");
    uint8_t kept[6];
    mk_addr(kept, 1);
    CHECK(scan_dev_find(&t, kept) != NULL, "the next-oldest was kept");

    /* When every row is exactly as fresh as the newcomer there is nothing
     * staler to sacrifice, so the sighting is dropped rather than churning a
     * live neighbour out. */
    scan_dev_reset(&t);
    for (int i = 0; i < SCAN_DEV_MAX; i++) {
        obs(&t, (uint8_t)i, -40, 5000);
    }
    uint8_t nw2[6];
    mk_addr(nw2, 201);
    CHECK(scan_dev_observe(&t, nw2, SCAN_ADDR_PUBLIC, -50, true, NULL, 1.0f, 5000) == NULL,
        "saturated table refuses rather than churns");
    ieq((long)t.dropped, 1, "and counts what it refused");

    /* A device already in the table is never refused, full or not. */
    uint8_t known[6];
    mk_addr(known, 3);
    CHECK(scan_dev_observe(&t, known, SCAN_ADDR_PUBLIC, -50, true, NULL, 1.0f, 5000) != NULL,
        "a known device updates even when full");
}

/* ---------------------------------------------------------------- sort */

static void test_sort_signal(void)
{
    printf("Sort by signal\n");

    scan_dev_table_t t;
    scan_dev_reset(&t);
    obs(&t, 1, -70, 1000);
    obs(&t, 2, -40, 1100);
    obs(&t, 3, -55, 1200);

    scan_dev_sort(&t, SCAN_SORT_SIGNAL);
    ieq(t.e[0].addr[5], 2, "strongest first");
    ieq(t.e[1].addr[5], 3, "then middle");
    ieq(t.e[2].addr[5], 1, "then weakest");

    /* The property that makes the list usable is stronger than stability, and
     * the distinction matters: insertion sort is stable on its own, so a
     * stability test would pass with no tiebreak at all. What the tiebreak buys
     * is DETERMINISM — the same devices must produce the same order no matter
     * what order they happen to sit in the array, because ageing compacts it
     * and eviction reuses slots, so array position stops tracking arrival.
     *
     * Two tables, identical devices at identical signal and identical time,
     * inserted in opposite orders. A merely-stable sort would faithfully
     * preserve both differing orders. */
    scan_dev_table_t fwd, rev;
    scan_dev_reset(&fwd);
    scan_dev_reset(&rev);
    for (uint8_t i = 5; i <= 9; i++) {
        obs(&fwd, i, -60, 1000);
    }
    for (uint8_t i = 9; i >= 5; i--) {
        obs(&rev, i, -60, 1000);
    }
    ieq((long)fwd.n, 5, "both tables hold five");
    ieq((long)rev.n, 5, "...");
    CHECK(fwd.e[0].addr[5] != rev.e[0].addr[5], "and really were built in opposite orders");

    scan_dev_sort(&fwd, SCAN_SORT_SIGNAL);
    scan_dev_sort(&rev, SCAN_SORT_SIGNAL);
    for (size_t i = 0; i < 5; i++) {
        ieq(fwd.e[i].addr[5], rev.e[i].addr[5], "same devices sort to the same order");
    }

    /* And sorting again cannot move anything. */
    for (int pass = 0; pass < 5; pass++) {
        scan_dev_sort(&fwd, SCAN_SORT_SIGNAL);
        ieq(fwd.e[0].addr[5], 5, "repeated sorts are idempotent");
        ieq(fwd.e[4].addr[5], 9, "...");
    }
}

static void test_sort_name(void)
{
    printf("Sort by name\n");

    scan_dev_table_t t;
    scan_dev_reset(&t);
    ble_adv_t n = {0};
    n.has_name = true;
    n.name_complete = true;

    uint8_t a[6];
    mk_addr(a, 1);
    strcpy(n.name, "zebra");
    scan_dev_observe(&t, a, SCAN_ADDR_PUBLIC, -50, true, &n, 1.0f, 1000);
    mk_addr(a, 2);
    strcpy(n.name, "AirPods");
    scan_dev_observe(&t, a, SCAN_ADDR_PUBLIC, -50, true, &n, 1.0f, 1100);
    obs(&t, 3, -30, 1200);                       /* no name, strongest signal */
    mk_addr(a, 4);
    strcpy(n.name, "airtag");
    scan_dev_observe(&t, a, SCAN_ADDR_PUBLIC, -50, true, &n, 1.0f, 1300);

    scan_dev_sort(&t, SCAN_SORT_NAME);
    /* Case-insensitive, or "AirPods" and "airtag" would sit in two distant
     * clumps with everything lowercase in between. */
    seq(t.e[0].name, "AirPods", "case-insensitive A-Z");
    seq(t.e[1].name, "airtag", "...so mixed case interleaves properly");
    seq(t.e[2].name, "zebra", "then the rest");
    /* The unnamed device goes last however strong it is — sorting it by
     * address string would scatter it into the alphabet. */
    ieq(t.e[3].addr[5], 3, "unnamed last, regardless of signal");
    CHECK(!t.e[3].has_name, "and it really is the unnamed one");
}

static void test_sort_last_seen(void)
{
    printf("Sort by last seen\n");

    scan_dev_table_t t;
    scan_dev_reset(&t);
    obs(&t, 1, -50, 1000);
    obs(&t, 2, -50, 3000);
    obs(&t, 3, -50, 2000);

    scan_dev_sort(&t, SCAN_SORT_LAST_SEEN);
    ieq(t.e[0].addr[5], 2, "most recent first");
    ieq(t.e[1].addr[5], 3, "then");
    ieq(t.e[2].addr[5], 1, "then the stalest");
}

/* --------------------------------------------------------- Wi-Fi tables */

static void net_obs(
    scan_net_table_t *t, uint8_t id, const char *ssid, uint8_t ch, scan_auth_t auth, int8_t rssi, uint32_t ms)
{
    uint8_t b[6];
    mk_addr(b, id);
    scan_net_observe(t, b, ssid, ch, SCAN_BAND_UNKNOWN, 0, SCAN_SEC_NONE, auth, SCAN_PHY_11N, rssi, 1.0f, ms);
}

static void test_networks(void)
{
    printf("Network table\n");

    scan_net_table_t t;
    scan_net_reset(&t);
    net_obs(&t, 1, "MOVISTAR_A4F2", 1, SCAN_AUTH_WPA2_PSK, -45, 1000);
    net_obs(&t, 2, NULL, 6, SCAN_AUTH_WPA3_PSK, -60, 1000);
    net_obs(&t, 3, "Cafe_Gratis", 11, SCAN_AUTH_OPEN, -70, 1000);

    ieq((long)t.n, 3, "three networks");
    CHECK(t.e[1].hidden, "empty SSID marks the network hidden");
    CHECK(!t.e[0].hidden, "a named one is not");
    seq(t.e[0].ssid, "MOVISTAR_A4F2", "SSID kept");

    /* PHY capabilities accumulate rather than replace: different beacons from
     * the same AP advertise different subsets. */
    uint8_t b[6];
    mk_addr(b, 1);
    scan_net_observe(&t, b, "MOVISTAR_A4F2", 1, SCAN_BAND_UNKNOWN, 0, SCAN_SEC_NONE, SCAN_AUTH_WPA2_PSK,
        SCAN_PHY_11AX, -45, 1.0f, 2000);
    ieq(t.e[0].phy, SCAN_PHY_11N | SCAN_PHY_11AX, "PHY bits accumulate");
    ieq((long)t.n, 3, "and no duplicate row");

    /* Control bytes in an SSID reach a screen and a log. */
    uint8_t c[6];
    mk_addr(c, 4);
    scan_net_observe(
        &t, c, "bad\x1b[2Jname", 1, SCAN_BAND_UNKNOWN, 0, SCAN_SEC_NONE, SCAN_AUTH_OPEN, 0, -50, 1.0f, 1000);
    CHECK(strchr(t.e[3].ssid, 0x1b) == NULL, "escape byte scrubbed from SSID");

    /* An SSID is 32 octets and need not be NUL-terminated on the air. */
    char long_ssid[64];
    memset(long_ssid, 'x', sizeof long_ssid - 1);
    long_ssid[sizeof long_ssid - 1] = '\0';
    uint8_t d[6];
    mk_addr(d, 5);
    scan_net_observe(
        &t, d, long_ssid, 1, SCAN_BAND_UNKNOWN, 0, SCAN_SEC_NONE, SCAN_AUTH_OPEN, 0, -50, 1.0f, 1000);
    ieq((long)strlen(t.e[4].ssid), SCAN_SSID_MAX - 1, "SSID clamped to 32 octets");
}

static void test_auth_labels(void)
{
    printf("Security classification\n");

    seq(scan_auth_name(SCAN_AUTH_OPEN), "Open", "open");
    seq(scan_auth_name(SCAN_AUTH_WEP), "WEP", "wep");
    seq(scan_auth_name(SCAN_AUTH_WPA2_WPA3_PSK), "WPA2/WPA3", "transitional");
    seq(scan_auth_name(SCAN_AUTH_OWE), "OWE", "owe");

    /* Every mode must have a label — a gap would print "Unknown" for a real
     * network the user is trying to judge. */
    for (int a = 0; a < SCAN_AUTH_COUNT; a++) {
        CHECK(strcmp(scan_auth_name((scan_auth_t)a), "Unknown") != 0, "every mode is named");
    }

    CHECK(scan_auth_is_open(SCAN_AUTH_OPEN), "open is open");
    /* OWE takes no password, so it looks open — but every client gets its own
     * encrypted link. Showing it as open would be the same wrong advice as
     * showing WEP as secure. */
    CHECK(!scan_auth_is_open(SCAN_AUTH_OWE), "OWE is not 'open'");
    CHECK(!scan_auth_is_open(SCAN_AUTH_WEP), "WEP is not open");
}

static void test_history(void)
{
    printf("Signal history ring\n");

    scan_net_table_t t;
    scan_net_reset(&t);
    int8_t out[SCAN_HIST_LEN + 8];

    /* Fewer samples than the ring holds. */
    for (int i = 0; i < 5; i++) {
        net_obs(&t, 1, "AP", 1, SCAN_AUTH_OPEN, (int8_t)(-50 - i), (uint32_t)(1000 + i * 100));
    }
    ieq((long)scan_net_history(&t.e[0], out, sizeof out), 5, "five samples");
    ieq(out[0], -50, "oldest first");
    ieq(out[4], -54, "newest last");

    /* Overflow the ring: it must keep the NEWEST window, in time order. */
    scan_net_reset(&t);
    for (int i = 0; i < SCAN_HIST_LEN + 10; i++) {
        net_obs(&t, 1, "AP", 1, SCAN_AUTH_OPEN, (int8_t)(-100 + i), (uint32_t)(1000 + i * 100));
    }
    size_t n = scan_net_history(&t.e[0], out, sizeof out);
    ieq((long)n, SCAN_HIST_LEN, "ring caps at its length");
    /* Samples were -100, -99, ... The last SCAN_HIST_LEN of 70 samples start at
     * index 10, i.e. value -90, and end at -100 + 69 = -31. */
    ieq(out[0], -90, "oldest kept sample is right");
    ieq(out[n - 1], -31, "newest is last");
    for (size_t i = 1; i < n; i++) {
        CHECK(out[i] == out[i - 1] + 1, "strictly in time order across the wrap");
    }

    /* A short output buffer takes the newest that fit, still in order. */
    int8_t small[3];
    ieq((long)scan_net_history(&t.e[0], small, 3), 3, "truncates to the buffer");
    ieq(small[2], -31, "and keeps the newest at the end");
    ieq(small[0], -33, "with the two before it");

    ieq((long)scan_net_history(NULL, out, 8), 0, "NULL entry");
    ieq((long)scan_net_history(&t.e[0], NULL, 8), 0, "NULL out");
    ieq((long)scan_net_history(&t.e[0], out, 0), 0, "zero length");
}

static void test_net_sort(void)
{
    printf("Network sort\n");

    scan_net_table_t t;
    scan_net_reset(&t);
    net_obs(&t, 1, "beta", 11, SCAN_AUTH_WPA2_PSK, -70, 1000);
    net_obs(&t, 2, "Alpha", 1, SCAN_AUTH_WPA2_PSK, -50, 1100);
    net_obs(&t, 3, NULL, 6, SCAN_AUTH_WPA2_PSK, -30, 1200);

    scan_net_sort(&t, SCAN_SORT_SIGNAL);
    CHECK(t.e[0].hidden, "strongest first, hidden or not");

    scan_net_sort(&t, SCAN_SORT_NAME);
    seq(t.e[0].ssid, "Alpha", "case-insensitive A-Z");
    seq(t.e[1].ssid, "beta", "...");
    CHECK(t.e[2].hidden, "hidden networks last");

    scan_net_sort(&t, SCAN_SORT_CHANNEL);
    ieq(t.e[0].channel, 1, "ascending channel");
    ieq(t.e[1].channel, 6, "...");
    ieq(t.e[2].channel, 11, "...");

    /* Two APs on one channel order by signal within it — which is what makes
     * the channel view readable. */
    scan_net_reset(&t);
    net_obs(&t, 1, "weak", 6, SCAN_AUTH_OPEN, -80, 1000);
    net_obs(&t, 2, "strong", 6, SCAN_AUTH_OPEN, -40, 1100);
    scan_net_sort(&t, SCAN_SORT_CHANNEL);
    seq(t.e[0].ssid, "strong", "same channel breaks on signal");
}

static void test_degenerate(void)
{
    printf("Degenerate inputs\n");

    scan_dev_table_t t;
    scan_dev_reset(&t);
    uint8_t a[6];
    mk_addr(a, 1);

    CHECK(scan_dev_observe(NULL, a, SCAN_ADDR_PUBLIC, -50, true, NULL, 1.0f, 0) == NULL, "NULL table");
    CHECK(scan_dev_observe(&t, NULL, SCAN_ADDR_PUBLIC, -50, true, NULL, 1.0f, 0) == NULL, "NULL address");
    CHECK(scan_dev_find(NULL, a) == NULL, "find on NULL table");
    ieq((long)scan_dev_age(NULL, 0, 0), 0, "age on NULL table");
    scan_dev_sort(NULL, SCAN_SORT_SIGNAL);          /* must not crash */
    scan_net_sort(NULL, SCAN_SORT_SIGNAL);

    /* An empty table sorts and ages without incident. */
    scan_dev_sort(&t, SCAN_SORT_NAME);
    ieq((long)scan_dev_age(&t, 99999, 1000), 0, "empty table ages to nothing");

    /* alpha 0 means "use the default", not "freeze the filter forever". */
    scan_dev_observe(&t, a, SCAN_ADDR_PUBLIC, -80, true, NULL, 0.0f, 100);
    scan_dev_observe(&t, a, SCAN_ADDR_PUBLIC, -40, true, NULL, 0.0f, 200);
    CHECK(t.e[0].rssi.value > -80.0f, "alpha 0 falls back to a working default");
}

/* The manufacturer's company id must survive into the table.
 *
 * It did not, for as long as this table existed: ble_adv parsed it and
 * scan_dev_observe dropped it, so the SIG lookup downstream had nothing to look
 * up and no screen could name a vendor. */
static void test_company_survives(void)
{
    printf("The company id reaches the table\n");
    scan_dev_table_t t = {0};
    const uint8_t addr[6] = {1, 2, 3, 4, 5, 6};

    ble_adv_t a;
    memset(&a, 0, sizeof a);
    a.has_mfg = true;
    a.company = 0x004C;                 /* Apple */
    scan_dev_t *e = scan_dev_observe(&t, addr, SCAN_ADDR_PUBLIC, -50, false, &a, 0, 1000);
    CHECK(e && e->has_company, "it was kept");
    ieq(e ? e->company : 0, 0x004C, "and it is the right one");

    /* A later advertisement with no manufacturer data must not erase it — the
     * same rule the name and the kind already follow. */
    memset(&a, 0, sizeof a);
    e = scan_dev_observe(&t, addr, SCAN_ADDR_PUBLIC, -51, false, &a, 0, 2000);
    CHECK(e && e->has_company, "an anonymous frame does not erase it");
    ieq(e ? e->company : 0, 0x004C, "and it is still the right one");

    /* A device that never said one has none, rather than a plausible zero. */
    const uint8_t b[6] = {9, 9, 9, 9, 9, 9};
    memset(&a, 0, sizeof a);
    e = scan_dev_observe(&t, b, SCAN_ADDR_PUBLIC, -60, false, &a, 0, 3000);
    CHECK(e && !e->has_company, "a device with no manufacturer data has no company");
}

/* --- bands ---------------------------------------------------------------- */

static void test_band(void)
{
    /* Inference, for a source that gives no band. The boundaries are the ones
     * the regulators drew, not ones we picked. */
    CHECK(scan_band_from_channel(1) == SCAN_BAND_2G4, "channel 1 is 2.4 GHz");
    CHECK(scan_band_from_channel(13) == SCAN_BAND_2G4, "channel 13 is 2.4 GHz");
    CHECK(scan_band_from_channel(14) == SCAN_BAND_2G4, "channel 14 is 2.4 GHz (Japan)");
    CHECK(scan_band_from_channel(36) == SCAN_BAND_5G, "channel 36 is 5 GHz");
    CHECK(scan_band_from_channel(165) == SCAN_BAND_5G, "channel 165 is 5 GHz");
    CHECK(scan_band_from_channel(20) == SCAN_BAND_UNKNOWN,
        "channel 20 belongs to no band and is not guessed at");

    scan_net_table_t t;
    scan_net_reset(&t);
    uint8_t a[6] = {1, 2, 3, 4, 5, 6}, b[6] = {1, 2, 3, 4, 5, 7};

    /* A source that says nothing gets the inference. */
    scan_net_observe(
        &t, a, "inferida", 36, SCAN_BAND_UNKNOWN, 0, SCAN_SEC_NONE, SCAN_AUTH_OPEN, 0, -50, 1.0f, 1000);
    CHECK(t.e[0].band == SCAN_BAND_5G, "an unstated band is inferred from the channel");

    /* A source that knows wins — which is the whole reason the field exists.
     * Channel 1 on 6 GHz would infer as 2.4, and the record must not. */
    scan_net_observe(
        &t, b, "declarada", 1, SCAN_BAND_6G, 0, SCAN_SEC_NONE, SCAN_AUTH_OPEN, 0, -50, 1.0f, 1000);
    CHECK(
        t.e[1].band == SCAN_BAND_6G, "a stated band beats the inference, which is what makes 6 GHz possible");

    CHECK(strcmp(scan_band_label(SCAN_BAND_2G4), "2,4 GHz") == 0, "2.4 reads back");
    CHECK(scan_band_label(SCAN_BAND_UNKNOWN) == NULL, "an unknown band has no label");
}

static void test_width_and_frequency(void)
{
    /* Channel numbers are 5 MHz in BOTH bands. That is why adjacent 20 MHz
     * channels are numbered 4 apart on 5 GHz and 1 apart on 2.4 — and getting
     * it backwards draws every 5 GHz network a quarter of its true width. */
    CHECK(scan_chan_freq_mhz(1, SCAN_BAND_2G4) == 2412, "channel 1 is 2412 MHz");
    CHECK(scan_chan_freq_mhz(6, SCAN_BAND_2G4) == 2437, "channel 6 is 2437 MHz");
    CHECK(scan_chan_freq_mhz(14, SCAN_BAND_2G4) == 2484,
        "channel 14 is 2484, not 2477 — it breaks the arithmetic");
    CHECK(scan_chan_freq_mhz(36, SCAN_BAND_5G) == 5180, "channel 36 is 5180 MHz");
    CHECK(scan_chan_freq_mhz(100, SCAN_BAND_5G) == 5500, "channel 100 is 5500 MHz");
    CHECK(scan_chan_freq_mhz(165, SCAN_BAND_5G) == 5825, "channel 165 is 5825 MHz");
    CHECK(scan_chan_freq_mhz(40, SCAN_BAND_5G) - scan_chan_freq_mhz(36, SCAN_BAND_5G) == 20,
        "36 to 40 is 20 MHz — four channel numbers, not one");

    /* A wide block is not centred on its primary. 802.11 fixes the blocks;
     * a 160 MHz network whose primary is 100 occupies 100-128, centre 114. */
    CHECK(scan_block_center_mhz(100, SCAN_BAND_5G, 160) == 5570,
        "160 MHz on primary 100 is centred at 5570 (channel 114), not 5500");
    CHECK(scan_block_center_mhz(36, SCAN_BAND_5G, 160) == 5250,
        "160 MHz on primary 36 is centred at 5250 (channel 50)");
    CHECK(scan_block_center_mhz(100, SCAN_BAND_5G, 80) == 5530,
        "80 MHz on primary 100 is centred at 5530 (channel 106)");
    CHECK(scan_block_center_mhz(149, SCAN_BAND_5G, 80) == 5775,
        "80 MHz on primary 149 is centred at 5775 (channel 155)");
    CHECK(scan_block_center_mhz(100, SCAN_BAND_5G, 20) == 5500, "a 20 MHz network is centred on itself");
    CHECK(scan_block_center_mhz(6, SCAN_BAND_2G4, 40) == 2437,
        "2.4 GHz keeps its own centre; `sec` says which side the other half is");

    /* The edges of the emission, against the 802.11 band plan rather than the
     * function's own arithmetic: channel 1 is 2412 +-10; HT40+ on 6 bonds
     * channel 10 (2457), so the pair spans 2427-2467; HT40- on 11 bonds 7
     * (2442), 2432-2472; channel 14 sits at 2484. */
    int lo = 0, hi = 0;
    CHECK(scan_net_edges_mhz(1, SCAN_BAND_2G4, SCAN_SEC_NONE, 20, &lo, &hi) && lo == 2402 && hi == 2422,
        "channel 1 at 20 MHz is 2402-2422");
    CHECK(scan_net_edges_mhz(6, SCAN_BAND_2G4, SCAN_SEC_ABOVE, 40, &lo, &hi) && lo == 2427 && hi == 2467,
        "HT40+ on 6 reaches up over channel 10");
    CHECK(scan_net_edges_mhz(11, SCAN_BAND_2G4, SCAN_SEC_BELOW, 40, &lo, &hi) && lo == 2432 && hi == 2472,
        "HT40- on 11 reaches down over channel 7");
    CHECK(scan_net_edges_mhz(6, SCAN_BAND_2G4, SCAN_SEC_NONE, 40, &lo, &hi) && lo == 2427 && hi == 2447,
        "40 MHz with no side drawn as its primary, not guessed");
    CHECK(scan_net_edges_mhz(14, SCAN_BAND_2G4, SCAN_SEC_NONE, 20, &lo, &hi) && lo == 2474 && hi == 2494,
        "channel 14 keeps its own centre");
    CHECK(scan_net_edges_mhz(36, SCAN_BAND_5G, SCAN_SEC_NONE, 80, &lo, &hi) && lo == 5170 && hi == 5250,
        "80 MHz on 36 is the 36-48 block, 5170-5250");
    CHECK(scan_net_edges_mhz(100, SCAN_BAND_5G, SCAN_SEC_NONE, 160, &lo, &hi) && lo == 5490 && hi == 5650,
        "160 MHz on 100 is the 100-128 block");
    CHECK(scan_net_edges_mhz(36, SCAN_BAND_5G, SCAN_SEC_ABOVE, 40, &lo, &hi) && lo == 5170 && hi == 5210,
        "40 MHz on 36 bonds 40 above it");
    CHECK(!scan_net_edges_mhz(15, SCAN_BAND_2G4, SCAN_SEC_NONE, 20, &lo, &hi),
        "a channel the band does not have has no edges");

    /* And the width reaches the record. */
    scan_net_table_t t;
    scan_net_reset(&t);
    uint8_t a[6] = {9, 9, 9, 0, 0, 1}, b[6] = {9, 9, 9, 0, 0, 2};
    scan_net_observe(
        &t, a, "ancha", 100, SCAN_BAND_5G, 160, SCAN_SEC_NONE, SCAN_AUTH_WPA2_PSK, 0, -48, 1.0f, 1000);
    CHECK(t.e[0].width_mhz == 160, "a measured width is stored as measured");
    scan_net_observe(&t, b, "muda", 36, SCAN_BAND_5G, 0, SCAN_SEC_NONE, SCAN_AUTH_OPEN, 0, -60, 1.0f, 1000);
    CHECK(t.e[1].width_mhz == 20, "no width and no secondary is 20 MHz, which is all `sec` can say");
}

static void test_advertisement_ownership(void)
{
    scan_dev_table_t table = {0};
    uint8_t addr[6] = {1, 2, 3, 4, 5, 6};
    uint8_t packet[] = {2, 1, 6};
    ble_adv_t adv = {.raw_ad = packet, .raw_ad_len = sizeof packet};
    scan_dev_observe(&table, addr, SCAN_ADDR_PUBLIC, -60, true, &adv, 1.0f, 100);
    packet[2] = 0;
    CHECK(table.e[0].raw_ad_len == 3 && table.e[0].raw_ad[2] == 6,
        "advertisement owns its bytes after the radio buffer is reused");
}

int main(void)
{
    test_advertisement_ownership();
    test_band();
    test_width_and_frequency();
    printf("scan_table host tests\n");
    test_dedup();
    test_smoothing_and_fields();
    test_eddystone_rotation();
    test_payload_kept();
    test_credentials();
    test_services();
    test_filters();
    test_tx_reference();
    test_ageing();
    test_clock_rollover();
    test_eviction();
    test_sort_signal();
    test_sort_name();
    test_sort_last_seen();
    test_networks();
    test_auth_labels();
    test_history();
    test_net_sort();
    test_degenerate();
    test_company_survives();

    if (fails) {
        printf("%d FAILED\n", fails);
        return 1;
    }
    printf("scan_table: all pass\n");
    return 0;
}
