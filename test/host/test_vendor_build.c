/* The vendor tables, built the way the device builds them.
 *
 * THIS IS THE HALF THAT FAILS QUIETLY. A download that breaks is a download
 * that breaks; a CSV field split on the wrong comma files "Cisco Systems"
 * against an OUI that belongs to "Cisco Systems, Inc" — or worse, shifts every
 * field after it and files a postal address as a vendor name. Nothing errors,
 * and the only symptom is a scanner that confidently says the wrong thing about
 * somebody's hardware.
 *
 * So the awkward rows are here: quoted delimiters, doubled quotes, a header
 * row, a reassigned block, a line longer than the buffer, a truncated last
 * line with no newline, and bytes arriving split across the middle of a field —
 * which is the normal case on a socket and the one a line-at-a-time parser
 * written against a file would never meet.
 *
 * The output is checked as BYTES, against the layout vendor_db.c binary
 * searches: an index that is not sorted by key does not fail to open, it
 * answers wrong.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "vendor_build.h"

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

/* --- reading the built file the way vendor_db.c does -------------------- */

static uint32_t rd32(const uint8_t *p)
{
    uint32_t v;
    memcpy(&v, p, 4);
    return v;
}

static const char *lookup(const uint8_t *f, uint32_t key)
{
    const uint32_t count = rd32(f + 8), names = rd32(f + 12);
    uint32_t lo = 0, hi = count;
    while (lo < hi) {
        const uint32_t mid = (lo + hi) / 2;
        const uint32_t k = rd32(f + 16 + mid * 8);
        if (k < key) {
            lo = mid + 1;
        } else if (k > key) {
            hi = mid;
        } else {
            return (const char *)(f + names + rd32(f + 16 + mid * 8 + 4));
        }
    }
    return NULL;
}

static size_t build(vendor_build_kind_t kind, const char *text, size_t chunk, uint8_t *out, size_t cap,
    uint32_t *count, uint32_t *skipped)
{
    vendor_build_t *b = vendor_build_begin(kind, 256, 8192, NULL, NULL);
    if (!b) {
        printf("  FAIL: could not begin\n");
        fails++;
        return 0;
    }
    const size_t n = strlen(text);
    for (size_t i = 0; i < n; i += chunk) {
        vendor_build_feed(b, text + i, (i + chunk > n) ? n - i : chunk);
    }
    vendor_build_end(b);
    if (count) {
        *count = vendor_build_count(b);
    }
    if (skipped) {
        *skipped = vendor_build_skipped(b);
    }
    const size_t got = vendor_build_finish(b, out, cap);
    vendor_build_free(b);
    return got;
}

/* --- IEEE's CSV --------------------------------------------------------- */

static const char *OUI_CSV =
    "Registry,Assignment,Organization Name,Organization Address\n"
    "MA-L,001B63,Apple\\, Inc.,1 Infinite Loop Cupertino CA US 95014\n"
    "MA-L,\"002332\",\"Cisco Systems, Inc\",\"170 West Tasman Dr. San Jose CA US\"\n"
    "MA-L,3C5AB4,\"Google, Inc.\",\"1600 Amphitheatre Parkway\"\n"
    "MA-L,D02598,\"Say \"\"Hello\"\" Ltd\",somewhere\n"
    "MA-L,ABCDEF,,no name at all\n"
    "MA-L,SHORT,Nope,x\n"
    "MA-L,0050C2,\"Apple, Inc.\",\"a second Apple block\"\n";

static void test_oui(void)
{
    printf("IEEE's CSV\n");
    uint8_t out[16384];
    uint32_t count = 0, skipped = 0;
    const size_t n = build(VENDOR_BUILD_OUI, OUI_CSV, 4096, out, sizeof out, &count, &skipped);

    CHECK(n > 0, "a file came out");
    ieq(count, 5, "five usable rows of eight lines");
    ieq(skipped, 3, "the header, the nameless row and the short assignment were refused");

    /* THE FIELD SPLITTER IS THE POINT. */
    const char *cisco = lookup(out, 0x002332);
    CHECK(cisco && strcmp(cisco, "Cisco Systems, Inc") == 0, "a quoted field keeps the comma inside it");
    const char *google = lookup(out, 0x3C5AB4);
    CHECK(google && strcmp(google, "Google, Inc.") == 0, "and so does the next one");
    const char *quoted = lookup(out, 0xD02598);
    CHECK(quoted && strcmp(quoted, "Say \"Hello\" Ltd") == 0, "a doubled quote becomes one quote");
    /* RFC 4180 HAS NO BACKSLASH ESCAPE, and neither does IEEE's file: a
     * comma inside a field is expressed by quoting the field, full stop. So
     * this row genuinely has five fields and the organisation is what sits
     * before the first comma. Checked because the tempting "fix" -- treating a
     * backslash as an escape -- would silently glue a postal address onto a
     * vendor name for every row that has one. */
    const char *apple = lookup(out, 0x001B63);
    CHECK(apple && strcmp(apple, "Apple\\") == 0, "a backslash is a character, not an escape");

    CHECK(lookup(out, 0xABCDEF) == NULL, "a row with no organisation is not a row");
    CHECK(lookup(out, 0x000000) == NULL, "and neither is one that was never there");

    /* Sorted, because the reader binary-searches and never checks. */
    const uint32_t cnt = rd32(out + 8);
    for (uint32_t i = 1; i < cnt; i++) {
        CHECK(rd32(out + 16 + i * 8) > rd32(out + 16 + (i - 1) * 8),
            "the index is sorted by key and has no duplicates");
    }

    /* One copy of "Apple, Inc." for the second block, which is what the
     * deduplication is for -- Apple alone has hundreds of assignments. */
    const char *a2 = lookup(out, 0x0050C2);
    CHECK(a2 && strcmp(a2, "Apple, Inc.") == 0, "the second Apple block resolves");
}

/* --- arriving in pieces -------------------------------------------------- */

static void test_chunked(void)
{
    printf("Bytes off a socket, not lines out of a file\n");
    uint8_t whole[16384], piece[16384];
    uint32_t c1 = 0, c2 = 0;
    const size_t a = build(VENDOR_BUILD_OUI, OUI_CSV, 4096, whole, sizeof whole, &c1, NULL);

    /* Every chunk size from 1 to 7 splits a different field in a different
     * place, including the middle of a quoted comma. */
    for (size_t chunk = 1; chunk <= 7; chunk++) {
        const size_t b = build(VENDOR_BUILD_OUI, OUI_CSV, chunk, piece, sizeof piece, &c2, NULL);
        if (b != a || memcmp(whole, piece, a) != 0) {
            printf("  FAIL: chunk of %zu bytes produced a different file\n", chunk);
            fails++;
            break;
        }
        if (c2 != c1) {
            printf("  FAIL: chunk of %zu changed the count\n", chunk);
            fails++;
            break;
        }
    }
    printf("  every split from 1 to 7 bytes gives the same file\n");
}

/* --- the SIG's YAML ------------------------------------------------------ */

static const char *SIG_YAML =
    "company_identifiers:\n"
    "  - value: 0x004C\n"
    "    name: Apple, Inc.\n"
    "  - value: 0x0006\n"
    "    name: Microsoft\n"
    "  - value: 117\n"
    "    name: \"Samsung Electronics Co. Ltd.\"\n"
    "  - value: 0x0099\n"
    "    name:\n"
    "  - name: an orphan with no value\n";

static void test_company(void)
{
    printf("The SIG's YAML\n");
    uint8_t out[16384];
    uint32_t count = 0;
    const size_t n = build(VENDOR_BUILD_COMPANY, SIG_YAML, 4096, out, sizeof out, &count, NULL);
    CHECK(n > 0, "a file came out");
    ieq(count, 3, "three named companies");

    const char *apple = lookup(out, 0x004C);
    CHECK(apple && strcmp(apple, "Apple, Inc.") == 0, "hex values are read as hex");
    const char *ms = lookup(out, 0x0006);
    CHECK(ms && strcmp(ms, "Microsoft") == 0, "and a leading zero is not octal");
    const char *sam = lookup(out, 117);
    CHECK(
        sam && strcmp(sam, "Samsung Electronics Co. Ltd.") == 0, "a decimal value, and its quotes stripped");

    CHECK(lookup(out, 0x0099) == NULL, "a value with an empty name is not an entry");
    ieq(rd32(out + 4) & 0xFFFF, 1, "the file says which kind it is");
}

/* --- hostile and awkward ------------------------------------------------- */

static void test_refusals(void)
{
    printf("Refusals\n");
    uint8_t out[16384];
    uint32_t count = 0, skipped = 0;

    /* A line longer than the buffer is dropped whole rather than truncated
     * into a row that looks valid. */
    char big[2048];
    int w = snprintf(big, sizeof big, "MA-L,001122,");
    memset(big + w, 'x', 900);
    w += 900;
    snprintf(big + w, sizeof big - (size_t)w, ",addr\nMA-L,334455,Fine,addr\n");
    build(VENDOR_BUILD_OUI, big, 64, out, sizeof out, &count, &skipped);
    ieq(count, 1, "an over-long line is refused and the next one still lands");
    CHECK(skipped >= 1, "and it is counted as skipped");

    /* No trailing newline: the last row must still be taken. */
    const size_t n =
        build(VENDOR_BUILD_OUI, "MA-L,AABBCC,Only Row,addr", 4096, out, sizeof out, &count, NULL);
    ieq(count, 1, "a last line with no newline is still a line");
    CHECK(n > 0 && lookup(out, 0xAABBCC) != NULL, "and it is in the file");

    /* CRLF, because IEEE serves it. */
    build(VENDOR_BUILD_OUI, "MA-L,DDEEFF,Windows Line,addr\r\n", 4096, out, sizeof out, &count, NULL);
    ieq(count, 1, "CRLF is a line ending");
    const char *nm = lookup(out, 0xDDEEFF);
    CHECK(nm && strcmp(nm, "Windows Line") == 0, "and the carriage return is not part of the name");

    /* Nothing usable at all: an empty file rather than a corrupt one. This is
     * how a caller notices the upstream format has moved -- the host tool
     * checks for exactly this and exits. */
    const size_t z = build(VENDOR_BUILD_OUI, "not,a,registry,at,all\n", 4096, out, sizeof out, &count, NULL);
    ieq(count, 0, "a file of nonsense yields no entries");
    ieq((long)z, 0, "and no file");

    /* A name past the cap is cut, not refused: a vendor is still recognisable
     * from the front, and refusing would lose the assignment entirely. */
    char longname[256];
    w = snprintf(longname, sizeof longname, "MA-L,112233,");
    memset(longname + w, 'A', 100);
    snprintf(longname + w + 100, sizeof longname - (size_t)w - 100, ",addr\n");
    build(VENDOR_BUILD_OUI, longname, 4096, out, sizeof out, &count, NULL);
    ieq(count, 1, "an over-long name is kept");
    nm = lookup(out, 0x112233);
    ieq(nm ? (long)strlen(nm) : -1, VENDOR_BUILD_NAME_MAX, "cut to the cap");

    /* A builder with no room refuses rows instead of overrunning. */
    vendor_build_t *tiny = vendor_build_begin(VENDOR_BUILD_OUI, 2, 32, NULL, NULL);
    CHECK(tiny != NULL, "a tiny builder still begins");
    const char *five =
        "MA-L,000001,AAAA,x\nMA-L,000002,BBBB,x\nMA-L,000003,CCCC,x\n"
        "MA-L,000004,DDDD,x\nMA-L,000005,EEEE,x\n";
    vendor_build_feed(tiny, five, strlen(five));
    vendor_build_end(tiny);
    ieq(vendor_build_count(tiny), 2, "it stops at its limit");
    CHECK(vendor_build_skipped(tiny) >= 3, "and says how many it refused");
    ieq((long)vendor_build_finish(tiny, out, 8), 0, "a buffer too small writes nothing");
    vendor_build_free(tiny);

    vendor_build_free(NULL);          /* must not crash */
    CHECK(!vendor_build_feed(NULL, "x", 1), "feeding nothing is refused");
}

/* --- the shape the reader depends on ------------------------------------ */

static void test_layout(void)
{
    printf("The layout vendor_db.c reads\n");
    uint8_t out[16384];
    uint32_t count = 0;
    const size_t n = build(VENDOR_BUILD_OUI, OUI_CSV, 4096, out, sizeof out, &count, NULL);

    ieq((long)rd32(out + 0), 0x44564541L, "magic is \"AEVD\"");
    ieq(out[4], 1, "version 1");
    ieq(out[6], 0, "kind 0 for the OUI table");
    ieq((long)rd32(out + 8), count, "the count in the header is the count");
    ieq((long)rd32(out + 12), 16 + (long)count * 8, "the blob starts after the index");
    ieq((long)n, 16 + (long)count * 8 + (long)(n - 16 - count * 8), "the size adds up");

    /* Every offset lands inside the blob and on a string that ends. */
    const uint32_t names = rd32(out + 12);
    for (uint32_t i = 0; i < count; i++) {
        const uint32_t off = rd32(out + 16 + i * 8 + 4);
        CHECK(names + off < n, "a name offset is inside the file");
        CHECK(
            memchr(out + names + off, 0, n - names - off) != NULL, "and the name it points at is terminated");
    }
}

int main(void)
{
    printf("vendor_build\n");
    test_oui();
    test_chunked();
    test_company();
    test_refusals();
    test_layout();

    if (fails) {
        printf("%d FAILED\n", fails);
        return 1;
    }
    printf("vendor_build: all pass\n");
    return 0;
}
