/* vendor_db — a binary search over a file, and every way the file can be wrong.
 *
 * The fixtures here are written by this test, not fetched: the repository ships
 * no vendor data, and a test that needed a megabyte download would not run.
 *
 * What matters is the refusals. A wrong vendor name is worse than none, because
 * nothing about it looks wrong — so a file from another version, another kind,
 * or another program must read as absent rather than be reinterpreted.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "vendor_db.h"

static int fails;
#define CHECK(c, m)                    \
    do {                               \
        if (!(c)) {                    \
            printf("  FAIL: %s\n", m); \
            fails++;                   \
        }                              \
    } while (0)
static void seq(const char *got, const char *want, const char *m)
{
    if (!got || strcmp(got, want) != 0) {
        printf("  FAIL: %s -> \"%s\", want \"%s\"\n", m, got ? got : "(null)", want);
        fails++;
    }
}

#define OUI_F "/tmp/aether_test_oui.vdb"
#define CO_F  "/tmp/aether_test_company.vdb"

/* The format vendor_db reads: header, index sorted by key, NUL-joined names. */
static void write_vdb(const char *path, uint32_t magic, uint16_t version, uint16_t kind, const uint32_t *keys,
    const char **names, uint32_t n)
{
    FILE *f = fopen(path, "wb");
    uint32_t hdr = 16, index = n * 8;
    uint32_t names_off = hdr + index;
    fwrite(&magic, 4, 1, f);
    fwrite(&version, 2, 1, f);
    fwrite(&kind, 2, 1, f);
    fwrite(&n, 4, 1, f);
    fwrite(&names_off, 4, 1, f);
    uint32_t off = 0;
    for (uint32_t i = 0; i < n; i++) {
        fwrite(&keys[i], 4, 1, f);
        fwrite(&off, 4, 1, f);
        off += (uint32_t)strlen(names[i]) + 1;
    }
    for (uint32_t i = 0; i < n; i++) {
        fwrite(names[i], strlen(names[i]) + 1, 1, f);
    }
    fclose(f);
}

static const uint32_t OUI_KEYS[] = {0x000001, 0x0050C2, 0x00A0C6, 0x0C4DE9, 0xA4CAA0, 0xFCFBFB};
static const char *OUI_NAMES[] = {"XEROX CORPORATION", "IEEE Registration Authority", "Qualcomm Inc",
    "Apple, Inc.", "Sagemcom Broadband SAS", "Cisco Systems"};
static const uint32_t CO_KEYS[] = {0x0006, 0x004C, 0x0075, 0x07D0};
static const char *CO_NAMES[] = {"Microsoft", "Apple, Inc.", "Samsung Electronics", "Tuya Smart"};

static void fixtures(void)
{
    write_vdb(OUI_F, 0x44564541u, 1, 0, OUI_KEYS, OUI_NAMES, 6);
    write_vdb(CO_F, 0x44564541u, 1, 1, CO_KEYS, CO_NAMES, 4);
    vendor_db_set_paths(OUI_F, CO_F);
    vendor_db_init();
}

static void test_lookup(void)
{
    printf("An address finds its owner\n");
    fixtures();
    CHECK(vendor_db_available(), "the tables are there");

    char buf[64];
    /* The whole address goes in; vendor_db takes the top three bytes, because
     * every caller has an address and none of them has an OUI. */
    const uint8_t apple[6] = {0x0C, 0x4D, 0xE9, 0x11, 0x22, 0x33};
    const uint8_t sagem[6] = {0xA4, 0xCA, 0xA0, 0x1B, 0x86, 0x19};
    const uint8_t first[6] = {0x00, 0x00, 0x01, 0, 0, 0};
    const uint8_t last[6] = {0xFC, 0xFB, 0xFB, 0, 0, 0};
    seq(vendor_db_oui(apple, buf, sizeof buf), "Apple, Inc.", "a device in the middle");
    seq(vendor_db_oui(sagem, buf, sizeof buf), "Sagemcom Broadband SAS", "another");
    /* The ends of the index are where a binary search goes wrong. */
    seq(vendor_db_oui(first, buf, sizeof buf), "XEROX CORPORATION", "the first entry");
    seq(vendor_db_oui(last, buf, sizeof buf), "Cisco Systems", "the last entry");

    seq(vendor_db_company(0x004C, buf, sizeof buf), "Apple, Inc.", "a company id");
    seq(vendor_db_company(0x07D0, buf, sizeof buf), "Tuya Smart", "the last company");
}

static void test_unknown(void)
{
    printf("An unknown vendor is nothing, not a wrong guess\n");
    fixtures();
    char buf[64];
    const uint8_t nobody[6] = {0xDE, 0xAD, 0xBE, 0xEF, 0, 0};
    CHECK(vendor_db_oui(nobody, buf, sizeof buf) == NULL, "an unlisted OUI finds nothing");
    CHECK(buf[0] == '\0', "...and leaves the buffer empty, not stale");
    CHECK(vendor_db_company(0xFFFE, buf, sizeof buf) == NULL, "an unlisted company too");
    /* Below the first key and above the last: the two off-by-one ends. */
    const uint8_t below[6] = {0x00, 0x00, 0x00, 0, 0, 0};
    const uint8_t above[6] = {0xFF, 0xFF, 0xFF, 0, 0, 0};
    CHECK(vendor_db_oui(below, buf, sizeof buf) == NULL, "below the first entry");
    CHECK(vendor_db_oui(above, buf, sizeof buf) == NULL, "above the last entry");
}

/* The cache exists because the UI asks the same question over and over: a list
 * rebuilt every two seconds was doing one fopen and sixteen seeks per row, per
 * tick, against the SD card and on the task drawing the screen.
 *
 * Proved by taking the file away. A second lookup that still answers can only
 * have answered from memory -- and the same call for a key nobody asked about
 * yet must now fail, which is what separates a cache from a leftover buffer. */
static void test_cache(void)
{
    printf("The same question is not asked of the card twice\n");
    fixtures();

    char buf[64];
    const uint8_t apple[6] = {0x0C, 0x4D, 0xE9, 0x11, 0x22, 0x33};
    const uint8_t nobody[6] = {0xDE, 0xAD, 0xBE, 0xEF, 0, 0};
    const uint8_t cisco[6] = {0xFC, 0xFB, 0xFB, 0, 0, 0};

    seq(vendor_db_oui(apple, buf, sizeof buf), "Apple, Inc.", "read from the file");
    CHECK(vendor_db_oui(nobody, buf, sizeof buf) == NULL, "and a miss is a miss");

    unlink(OUI_F);
    seq(vendor_db_oui(apple, buf, sizeof buf), "Apple, Inc.", "answered with no file at all");
    /* A MISS IS CACHED TOO. An unlisted block costs exactly the same search as
     * a listed one, and an unknown vendor is asked about just as often. */
    CHECK(vendor_db_oui(nobody, buf, sizeof buf) == NULL, "the miss is remembered as a miss");
    CHECK(vendor_db_oui(cisco, buf, sizeof buf) == NULL, "a key nobody asked for is gone with the file");

    /* Truncation belongs to the caller's buffer, not to whoever asked first. */
    fixtures();
    char small[8];
    seq(vendor_db_oui(apple, small, sizeof small), "Apple, ", "a short buffer truncates");
    seq(vendor_db_oui(apple, buf, sizeof buf), "Apple, Inc.",
        "and the next caller still gets the whole name");

    /* New files mean the cached answers are wrong, so pointing somewhere else has
     * to forget them -- the one moment a cache like this can go stale. */
    write_vdb(OUI_F, 0x44564541u, 1, 0, OUI_KEYS, OUI_NAMES, 6);
    vendor_db_set_paths(OUI_F, CO_F);
    vendor_db_init();
    seq(vendor_db_oui(apple, buf, sizeof buf), "Apple, Inc.", "and reads them again");
}

static void test_missing_file(void)
{
    printf("No file is a degraded state, not an error\n");
    unlink(OUI_F);
    unlink(CO_F);
    vendor_db_set_paths(OUI_F, CO_F);
    vendor_db_init();
    CHECK(!vendor_db_available(), "nothing is available");
    char buf[64];
    const uint8_t a[6] = {0x0C, 0x4D, 0xE9, 0, 0, 0};
    CHECK(vendor_db_oui(a, buf, sizeof buf) == NULL, "and a lookup simply finds nothing");
    CHECK(buf[0] == '\0', "with an empty buffer, so the caller shows the address");
}

static void test_refuses_wrong_files(void)
{
    printf("A file this build must not trust is absent, not reinterpreted\n");
    char buf[64];
    const uint8_t apple[6] = {0x0C, 0x4D, 0xE9, 0, 0, 0};

    /* Another program's file that happens to be at that path. */
    write_vdb(OUI_F, 0xDEADBEEFu, 1, 0, OUI_KEYS, OUI_NAMES, 6);
    write_vdb(CO_F, 0x44564541u, 1, 1, CO_KEYS, CO_NAMES, 4);
    vendor_db_set_paths(OUI_F, CO_F);
    vendor_db_init();
    CHECK(vendor_db_oui(apple, buf, sizeof buf) == NULL, "a foreign magic yields nothing");
    CHECK(vendor_db_company(0x004C, buf, sizeof buf) != NULL, "...and the other table still works");

    /* A newer format we cannot read. */
    write_vdb(OUI_F, 0x44564541u, 99, 0, OUI_KEYS, OUI_NAMES, 6);
    vendor_db_init();
    CHECK(vendor_db_oui(apple, buf, sizeof buf) == NULL, "a future version yields nothing");

    /* The two tables swapped — same format, wrong contents. Without the kind
     * field this would return a company name for an address block. */
    write_vdb(OUI_F, 0x44564541u, 1, 1, CO_KEYS, CO_NAMES, 4);
    vendor_db_init();
    CHECK(vendor_db_oui(apple, buf, sizeof buf) == NULL,
        "the company table in the OUI slot is refused, not read");
}

static void test_truncated(void)
{
    printf("A half-written file does not read off the end\n");
    fixtures();
    FILE *f = fopen(OUI_F, "rb");
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fclose(f);
    CHECK(truncate(OUI_F, len / 2) == 0, "the table can be cut in half");
    vendor_db_init();
    char buf[64];
    const uint8_t apple[6] = {0x0C, 0x4D, 0xE9, 0, 0, 0};
    /* Whatever it answers, it must not crash and must not invent. */
    const char *got = vendor_db_oui(apple, buf, sizeof buf);
    CHECK(got == NULL || strlen(got) < sizeof buf, "a truncated file is survivable");
}

int main(void)
{
    printf("vendor_db host tests\n");
    test_lookup();
    test_unknown();
    test_cache();
    test_missing_file();
    test_refuses_wrong_files();
    test_truncated();
    unlink(OUI_F);
    unlink(CO_F);
    if (fails) {
        printf("%d FAILED\n", fails);
        return 1;
    }
    printf("vendor_db: all pass\n");
    return 0;
}
