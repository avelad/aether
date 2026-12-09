/* Host test for the GATT request/response parsing.
 *
 * The fixtures are not invented. gatt_iphone.txt is a byte-for-byte capture of
 * what the bridge produced walking a real iPhone from this machine — services,
 * properties and hex values exactly as they arrived. The expectations below are
 * decoded by hand from those bytes, so a parser that agrees with itself cannot
 * make them pass.
 *
 * Build+run with test/host/run.sh.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "scan_table.h"
#include "svc_gatt.h"

static int fails;

#define CHECK(c, m)                    \
    do {                               \
        if (!(c)) {                    \
            printf("  FAIL: %s\n", m); \
            fails++;                   \
        }                              \
    } while (0)

static void seq(const char *got, const char *want, const char *msg)
{
    if (strcmp(got, want)) {
        printf("  FAIL: %s -> \"%s\", want \"%s\"\n", msg, got, want);
        fails++;
    }
}
static void ieq(long got, long want, const char *msg)
{
    if (got != want) {
        printf("  FAIL: %s -> %ld, want %ld\n", msg, got, want);
        fails++;
    }
}

/* Point svc_gatt at a fixture instead of the live bridge. It derives both the
 * command and result paths from AETHER_SCAN_FEED, so a fixture at
 * <base>.gatt is all it takes. */
static void use_fixture(const char *name)
{
    static char base[512];
    snprintf(base, sizeof base, "/tmp/aether_gatt_fixture_%s", name);
    setenv("AETHER_SCAN_FEED", base, 1);

    char src[512], dst[sizeof base + 8];
    snprintf(src, sizeof src, "test/host/fixtures/%s.txt", name);
    snprintf(dst, sizeof dst, "%s.gatt", base);

    FILE *in = fopen(src, "rb");
    if (!in) {
        printf("  FAIL: fixture %s missing\n", src);
        fails++;
        return;
    }
    FILE *out = fopen(dst, "wb");
    if (!out) {
        fclose(in);
        printf("  FAIL: cannot write %s\n", dst);
        fails++;
        return;
    }

    /* Stamp the fixture with the sequence the NEXT request will carry. Answers
     * to an older request are ignored by design, so a fixture frozen at seq 1
     * is invisible to every walk after the first — which is the correlation
     * working, not a bug to route around. */
    char line[1024];
    while (fgets(line, sizeof line, in)) {
        char *ph = strstr(line, "%S%");
        if (ph) {
            *ph = '\0';
            fprintf(out, "%s%u%s", line, (unsigned)(svc_gatt_seq() + 1), ph + 3);
        } else {
            fputs(line, out);
        }
    }
    fclose(in);
    fclose(out);
}

/* ------------------------------------------------------- a real iPhone */

static void test_iphone(void)
{
    printf("A real walk: iPhone over GATT\n");
    use_fixture("gatt_iphone");

    const uint8_t addr[6] = {0xae, 0x41, 0x7a, 0x40, 0x7b, 0xb6};
    svc_gatt_request(addr, SCAN_ADDR_RANDOM_STATIC);
    svc_gatt_poll(1000);

    const gatt_result_t *g = svc_gatt_result();
    ieq(g->state, GATT_DONE, "walk completed");
    CHECK(!svc_gatt_busy(), "and is no longer busy");

    /* Five services, in the order the device reported them. */
    ieq(g->svc_count, 5, "five services");
    seq(g->svc[0].uuid, "180A", "Device Information first");
    seq(g->svc[1].uuid, "180F", "then Battery");
    seq(g->svc[2].uuid, "1805", "then Current Time");
    CHECK(strlen(g->svc[3].uuid) == 36, "and two 128-bit vendor services");

    /* Decoded by hand from the hex in the fixture:
     *   4170706c6520496e632e -> "Apple Inc."
     *   6950686f6e6531382c31 -> "iPhone18,1"
     *   32                   -> 0x32 = 50 */
    seq(g->manufacturer, "Apple Inc.", "manufacturer decoded from UTF-8");
    seq(g->model, "iPhone18,1", "model decoded from UTF-8");
    CHECK(g->has_battery, "battery present");
    ieq(g->battery, 50, "battery is 0x32 read as a NUMBER, not as text");

    /* The trap this pins: battery is one byte and reading it as a string turns
     * 50 % into whatever character 0x32 happens to be — which is '2'. */
    CHECK(strcmp(g->model, "2") != 0, "battery decoding did not leak into a field");

    /* Nothing was offered that it then refused. */
    CHECK(!g->auth_refused, "no authentication refusals here");
    ieq(g->err, GATT_ERR_NONE, "no error");

    /* Properties come off the wire as letters and must survive as flags. */
    ieq(g->chr_count, 7, "seven characteristics");
    const gatt_chr_t *batt = NULL, *vendor = NULL;
    for (uint8_t i = 0; i < g->chr_count; i++) {
        if (!strcmp(g->chr[i].uuid, "2A19")) {
            batt = &g->chr[i];
        }
        if (strlen(g->chr[i].uuid) == 36 && (g->chr[i].props & GATT_PROP_WRITE)) {
            vendor = &g->chr[i];
        }
    }
    CHECK(batt != NULL, "battery characteristic found");
    if (batt) {
        CHECK(batt->props & GATT_PROP_READ, "2A19 is readable");
        CHECK(batt->props & GATT_PROP_NOTIFY, "2A19 also notifies");
        CHECK(!(batt->props & GATT_PROP_WRITE), "and is not writable");
    }
    CHECK(vendor != NULL, "a write/notify vendor characteristic found");
    if (vendor) {
        CHECK(vendor->props & GATT_PROP_NOTIFY, "it notifies too");
    }

    /* Characteristics are attributed to the service they were discovered
     * under, not to whichever came last. */
    if (batt) {
        seq(g->svc[batt->svc].uuid, "180F", "2A19 belongs to Battery");
    }

    /* The tree shows each characteristic's own value, and a single byte must
     * NOT be rendered as text: 50 % is 0x32, which is the ASCII '2'. */
    if (batt) {
        seq(batt->value, "32", "a one-byte value stays hex in the tree");
    }
    for (uint8_t i = 0; i < g->chr_count; i++) {
        if (!strcmp(g->chr[i].uuid, "2A29")) {
            seq(g->chr[i].value, "Apple Inc.", "...while a real string still decodes");
        }
    }
}

/* ------------------------------------------------- the common refusal */

static void test_bonding_refusal(void)
{
    printf("A device that wants pairing\n");
    use_fixture("gatt_bonding");

    const uint8_t addr[6] = {1, 2, 3, 4, 5, 6};
    svc_gatt_request(addr, SCAN_ADDR_RANDOM_STATIC);
    svc_gatt_poll(1000);

    const gatt_result_t *g = svc_gatt_result();
    ieq(g->state, GATT_FAILED, "it failed");

    /* The point of the test: "insufficient authentication" must win over the
     * generic "link lost" that followed it. One is actionable, the other is
     * noise, and the fixture deliberately has both. */
    ieq(g->err, GATT_ERR_AUTH, "reported as an authentication refusal");
    CHECK(g->auth_refused, "and the flag is set");

    /* Whatever it managed before refusing is kept rather than discarded. */
    ieq(g->svc_count, 1, "the discovered service survives the failure");
    ieq(g->chr_count, 2, "and its characteristics");
    CHECK(g->chr[0].read_failed, "the refused read is marked");
    CHECK(g->chr[1].read_failed, "both of them");
    CHECK(!g->chr[0].has_value, "and carries no value");
    seq(g->model, "", "no model was invented for it");
}

/* --------------------------------------------------- lifecycle guards */

static void test_lifecycle(void)
{
    printf("Lifecycle\n");

    use_fixture("gatt_iphone");
    const uint8_t addr[6] = {0xae, 0x41, 0x7a, 0x40, 0x7b, 0xb6};

    /* A fresh request must not show the previous device's answers. */
    svc_gatt_request(addr, SCAN_ADDR_RANDOM_STATIC);
    svc_gatt_poll(1000);
    CHECK(svc_gatt_result()->manufacturer[0] != '\0', "first walk has data");

    const uint8_t other[6] = {9, 9, 9, 9, 9, 9};
    svc_gatt_request(other, SCAN_ADDR_RANDOM_STATIC);
    const gatt_result_t *g = svc_gatt_result();
    seq(g->manufacturer, "", "a new request clears the last one's fields");
    ieq(g->svc_count, 0, "and its services");
    ieq(g->state, GATT_CONNECTING, "and starts connecting");
    CHECK(memcmp(g->addr, other, 6) == 0, "and is about the new device");

    /* The sequence number moves, so the stale file is no longer 'ours' and its
     * contents must not be adopted. Without this a second walk would silently
     * inherit the first device's model number. */
    svc_gatt_poll(2000);
    seq(svc_gatt_result()->manufacturer, "", "a stale answer is not adopted");

    /* Cancel is safe at any time, including from idle. */
    svc_gatt_cancel();
    CHECK(!svc_gatt_busy(), "cancel clears busy");
    svc_gatt_cancel();
    svc_gatt_poll(3000);
    CHECK(!svc_gatt_busy(), "and is idempotent");

    /* A request with no address does nothing rather than reading six bytes
     * from wherever NULL points. */
    svc_gatt_request(NULL, SCAN_ADDR_PUBLIC);
    CHECK(!svc_gatt_busy(), "NULL address refused");
}

static void test_missing_source(void)
{
    printf("No answer at all\n");
    setenv("AETHER_SCAN_FEED", "/tmp/aether_gatt_fixture_nonexistent", 1);
    remove("/tmp/aether_gatt_fixture_nonexistent.gatt");

    const uint8_t addr[6] = {1, 1, 1, 1, 1, 1};
    svc_gatt_request(addr, SCAN_ADDR_RANDOM_STATIC);
    svc_gatt_poll(1000);

    /* It stays connecting rather than inventing a result or a failure — the
     * bridge simply has not answered yet, and the UI shows progress. */
    ieq(svc_gatt_result()->state, GATT_CONNECTING, "still waiting");
    CHECK(svc_gatt_busy(), "and still busy");
    uint32_t old_seq = svc_gatt_seq();
    svc_gatt_poll(27000);
    ieq(svc_gatt_result()->state, GATT_FAILED, "silent bridge times out");
    CHECK(!svc_gatt_busy(), "timeout releases busy");
    CHECK(svc_gatt_seq() != old_seq, "timeout invalidates late answers");
    svc_gatt_discard();
    ieq(svc_gatt_result()->state, GATT_IDLE, "leaving erases the result");
    ieq(svc_gatt_result()->svc_count, 0, "no services retained after leaving");
    seq(svc_gatt_result()->err_text, "", "no error retained after leaving");
    use_fixture("gatt_iphone");
    svc_gatt_request(addr, SCAN_ADDR_PUBLIC);
    svc_gatt_cancel();
    svc_gatt_poll(28000);
    ieq(svc_gatt_result()->state, GATT_CANCELLED, "late answer cannot revive cancellation");
    ieq(svc_gatt_result()->svc_count, 0, "late services are ignored");
    svc_gatt_discard();
}

int main(void)
{
    setenv("AETHER_GATT_SEQUENCE_BASE", "0", 1);
    printf("svc_gatt host tests\n");
    test_iphone();
    test_bonding_refusal();
    test_lifecycle();
    test_missing_source();

    if (fails) {
        printf("%d FAILED\n", fails);
        return 1;
    }
    printf("svc_gatt: all pass\n");
    return 0;
}
