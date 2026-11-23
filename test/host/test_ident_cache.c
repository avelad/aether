/* Host test for the BLE identity cache: no radio, no filesystem.
 *
 * The cache is the one thing in the scanner that PERSISTS. Everything else is
 * gone at reboot on purpose, so a bug here is the only one that can follow
 * somebody around — a wrong serial number attached to the wrong address stays
 * wrong until they find the forget button.
 *
 * The interesting cases are all about not losing or inventing data: a second
 * walk that read less than the first, a battery reading that is old, a file
 * with a mangled line in it, and a table that is full.
 */
#include <stdio.h>
#include <string.h>

#include "ident_cache.h"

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

static const uint8_t A[6] = {0xC0, 0x1A, 0x2B, 0x3C, 0x4D, 0x5E};
static const uint8_t B[6] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66};

static void test_put_and_find(void)
{
    printf("put/find:\n");
    ident_cache_clear();
    ieq(ident_cache_count(), 0, "starts empty");
    CHECK(ident_cache_find(A) == NULL, "an unwalked device is not in the cache");

    ident_cache_put(A, 1000, "Nordic Semiconductor", "nRF52840-DK", "SN-0001", "1.2.3", "rev B", true, 87);
    ieq(ident_cache_count(), 1, "one entry after a walk");

    const ident_t *e = ident_cache_find(A);
    CHECK(e != NULL, "and it is findable by address");
    seq(e->manufacturer, "Nordic Semiconductor", "manufacturer");
    seq(e->model, "nRF52840-DK", "model");
    seq(e->serial, "SN-0001", "serial");
    ieq(e->battery, 87, "battery");
    ieq((long)e->walked_at_s, 1000, "walk time");

    /* Walking again updates in place rather than adding a second entry. */
    ident_cache_put(A, 2000, "Nordic Semiconductor", "nRF52840-DK", "SN-0001", "1.3.0", "rev B", true, 84);
    ieq(ident_cache_count(), 1, "a second walk does not duplicate the device");
    seq(ident_cache_find(A)->firmware, "1.3.0", "and the firmware moved on");
}

/* The rule that matters most: a walk that read LESS must not erase what an
 * earlier walk read. Retrying should never make the screen worse. */
static void test_partial_walk_keeps_data(void)
{
    printf("partial walks:\n");
    ident_cache_clear();
    ident_cache_put(A, 1000, "Nordic", "nRF52840", "SN-0001", "1.2.3", "rev B", true, 90);

    /* Second walk: the device refused everything except the model. */
    ident_cache_put(A, 2000, NULL, "nRF52840", "", NULL, "", false, 0);

    const ident_t *e = ident_cache_find(A);
    seq(e->manufacturer, "Nordic", "manufacturer survived a walk that missed it");
    seq(e->serial, "SN-0001", "so did the serial");
    seq(e->firmware, "1.2.3", "and the firmware");
    CHECK(e->has_battery, "the battery reading survived too");
    ieq(e->battery, 90, "at the value the first walk read");
    ieq((long)e->battery_at_s, 1000, "stamped when it was READ, not when it was re-walked");
}

/* The battery is the one field that changes, and a cached level is an
 * observation with a date, never a current value. */
static void test_battery_age(void)
{
    printf("battery age:\n");
    ident_cache_clear();
    ident_cache_put(A, 1000, "x", "y", "z", "f", "h", true, 50);
    const ident_t *e = ident_cache_find(A);

    ieq((long)ident_battery_age_s(e, 1000), 0, "just read");
    ieq((long)ident_battery_age_s(e, 4600), 3600, "an hour later");

    /* A clock that stepped backwards must not report 136 years. */
    ieq((long)ident_battery_age_s(e, 500), 0, "a clock that went backwards reports 0");

    ident_cache_put(B, 1000, "x", "y", "z", "f", "h", false, 0);
    CHECK(ident_battery_age_s(ident_cache_find(B), 2000) == UINT32_MAX, "no reading has no age");
}

static void test_touch_and_evict(void)
{
    printf("eviction:\n");
    ident_cache_clear();

    /* Fill it. Each device walked at a different time, oldest first. */
    for (int i = 0; i < IDENT_MAX; i++) {
        uint8_t a[6] = {0xAA, 0xBB, 0xCC, 0, 0, (uint8_t)i};
        ident_cache_put(a, (uint32_t)(1000 + i), "m", "model", "s", "f", "h", false, 0);
    }
    ieq(ident_cache_count(), IDENT_MAX, "full");

    /* The oldest one is still being heard every day. */
    uint8_t oldest[6] = {0xAA, 0xBB, 0xCC, 0, 0, 0};
    ident_cache_touch(oldest, 9000);

    /* One more device arrives. It must evict the least recently CONFIRMED,
     * which is now the second one, not the first. */
    uint8_t fresh[6] = {0xDE, 0xAD, 0, 0, 0, 1};
    ident_cache_put(fresh, 9100, "m", "new", "s", "f", "h", false, 0);
    ieq(ident_cache_count(), IDENT_MAX, "still full, not grown");
    CHECK(
        ident_cache_find(oldest) != NULL, "a device still being heard survived, though it was walked first");
    uint8_t second[6] = {0xAA, 0xBB, 0xCC, 0, 0, 1};
    CHECK(ident_cache_find(second) == NULL, "the least recently confirmed went");
    CHECK(ident_cache_find(fresh) != NULL, "and the new one is in");

    CHECK(ident_cache_forget(fresh), "forget removes it");
    CHECK(ident_cache_find(fresh) == NULL, "and it is gone");
    CHECK(!ident_cache_forget(fresh), "forgetting twice is not an error, just false");
    ieq(ident_cache_count(), IDENT_MAX - 1, "count went down by one");
}

static void test_format_roundtrip(void)
{
    printf("file format:\n");
    ident_cache_clear();
    ident_cache_put(
        A, 1000, "Nordic Semiconductor ASA", "nRF52840-DK", "SN-0001", "1.2.3", "rev B", true, 87);
    ident_cache_put(B, 2000, "Espressif", "ESP32-C3", "", "4.0", "", false, 0);

    static char text[65536];
    const size_t n = ident_cache_format(text, sizeof text);
    CHECK(n > 0, "formatted");

    int bad = 0;
    ieq(ident_cache_parse(text, &bad), 2, "both devices came back");
    ieq(bad, 0, "with nothing rejected");

    const ident_t *e = ident_cache_find(A);
    CHECK(e != NULL, "the first is there");
    /* Spaces in a manufacturer name are the reason the format is tab-separated
     * — this is the assertion that would fail if somebody "simplified" it. */
    seq(e->manufacturer, "Nordic Semiconductor ASA", "a name with spaces survived");
    seq(e->model, "nRF52840-DK", "model");
    ieq(e->battery, 87, "battery");
    ieq((long)e->battery_at_s, 1000, "battery timestamp");

    const ident_t *f = ident_cache_find(B);
    CHECK(f != NULL, "the second is there");
    CHECK(!f->has_battery, "a device with no battery reading does not gain one");
    seq(f->serial, "", "an empty field stays empty");

    /* A tab inside a value would split the line. It is stripped on the way out
     * rather than trusted, so a hostile or eccentric device cannot forge a
     * field. */
    ident_cache_clear();
    ident_cache_put(A, 1, "Bad\tCo", "Mo\ndel", "s", "f", "h", false, 0);
    ident_cache_format(text, sizeof text);
    ieq(ident_cache_parse(text, &bad), 1, "one device, not two");
    seq(ident_cache_find(A)->manufacturer, "Bad Co", "the tab became a space");
    seq(ident_cache_find(A)->model, "Mo del", "and so did the newline");
}

static void test_parse_refusals(void)
{
    printf("file (refusals):\n");
    int bad = 0;

    ieq(ident_cache_parse("", &bad), 0, "empty text is an empty cache");
    ieq(bad, 0, "and not an error");
    ieq(ident_cache_parse(NULL, &bad), 0, "NULL likewise");

    /* Comments and blank lines are skipped without being counted as damage. */
    ieq(ident_cache_parse("# a comment\n\n# another\n", &bad), 0, "comments only");
    ieq(bad, 0, "not counted as bad");

    /* A line whose address is not an address. */
    ieq(ident_cache_parse("zzzz\t1\t1\t-1\t0\tm\tmo\ts\tf\th\n", &bad), 0, "a mangled address is refused");
    ieq(bad, 1, "and counted");

    /* A battery outside 0..100 is a corrupt line, not something to clamp:
     * clamping would invent a level nobody measured. */
    ieq(ident_cache_parse("aabbccddeeff\t1\t1\t200\t0\tm\tmo\ts\tf\th\n", &bad), 0,
        "an impossible battery level is refused");
    ieq(bad, 1, "and counted");

    /* One bad line must not take the good ones with it. */
    const char *mixed =
        "aabbccddeeff\t10\t10\t-1\t0\tAcme\tThing\tS1\tF1\tH1\n"
        "not-an-address\n"
        "112233445566\t20\t20\t55\t20\tOther\tGadget\tS2\tF2\tH2\n";
    ieq(ident_cache_parse(mixed, &bad), 2, "the two good lines loaded");
    ieq(bad, 1, "and the bad one was counted, not fatal");

    /* A short line: fields simply run out. Nothing should read past the end,
     * which is what ASan is here to confirm. */
    ieq(ident_cache_parse("aabbccddeeff\t5\n", &bad), 1, "a truncated line still yields a device");
    seq(ident_cache_find((const uint8_t[]){0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff})->model, "",
        "with empty fields rather than rubbish");
}

int main(void)
{
    test_put_and_find();
    test_partial_walk_keeps_data();
    test_battery_age();
    test_touch_and_evict();
    test_format_roundtrip();
    test_parse_refusals();

    if (fails) {
        printf("%d FAILED\n", fails);
        return 1;
    }
    printf("ident_cache: all pass\n");
    return 0;
}
