/* Host test for the saved Wi-Fi networks. No filesystem: the table and the file
 * format are what is under test, and both are pure.
 *
 * The passwords in here are stored in PLAIN TEXT, by decision — see
 * net_creds.h. That makes the format's edge cases matter more, not less: a
 * password that survives a round trip wrong is one somebody retypes for ever
 * without knowing why.
 */
#include <stdio.h>
#include <string.h>

#include "net_creds.h"

static int fails;
#define CHECK(c, m)                    \
    do {                               \
        if (!(c)) {                    \
            printf("  FAIL: %s\n", m); \
            fails++;                   \
        }                              \
    } while (0)
static void ieq(long g, long w, const char *m)
{
    if (g != w) {
        printf("  FAIL: %s -> %ld, want %ld\n", m, g, w);
        fails++;
    }
}
static void seq(const char *g, const char *w, const char *m)
{
    if (strcmp(g, w) != 0) {
        printf("  FAIL: %s -> \"%s\", want \"%s\"\n", m, g, w);
        fails++;
    }
}

static void test_put_find(void)
{
    printf("put/find:\n");
    net_creds_clear();
    CHECK(net_creds_find("casa") == NULL, "an unknown network is not found");

    net_creds_put("casa", "una clave con espacios", "", "", 100);
    ieq(net_creds_count(), 1, "one saved");
    const net_cred_t *e = net_creds_find("casa");
    CHECK(e != NULL, "and found by SSID");
    seq(e->password, "una clave con espacios", "spaces in a password survive");

    /* The same network with a new password replaces, never duplicates: a
     * password that changed is the same network, and two rows would mean the
     * old one is tried for ever. */
    net_creds_put("casa", "otra", "", "", 200);
    ieq(net_creds_count(), 1, "the same SSID does not add a second row");
    seq(net_creds_find("casa")->password, "otra", "and the password moved on");

    net_creds_put("trabajo", "x", "alvaro@ejemplo.es", "alvaro", 300);
    e = net_creds_find("trabajo");
    seq(e->identity, "alvaro@ejemplo.es", "enterprise identity");
    seq(e->username, "alvaro", "enterprise username");
    seq(net_creds_find("casa")->identity, "", "a PSK network has no identity");

    CHECK(net_creds_forget("casa"), "forget removes it");
    CHECK(net_creds_find("casa") == NULL, "and it is gone");
    CHECK(!net_creds_forget("casa"), "forgetting twice is false, not a crash");
    CHECK(net_creds_find("trabajo") != NULL, "the other one is untouched");
}

static void test_eviction(void)
{
    printf("eviction:\n");
    net_creds_clear();
    for (int i = 0; i < NET_CREDS_MAX; i++) {
        char s[32];
        snprintf(s, sizeof s, "red%d", i);
        net_creds_put(s, "k", "", "", (uint32_t)(1000 + i));
    }
    ieq(net_creds_count(), NET_CREDS_MAX, "full");
    net_creds_put("nueva", "k", "", "", 9000);
    ieq(net_creds_count(), NET_CREDS_MAX, "still full, not grown");
    CHECK(net_creds_find("red0") == NULL, "the oldest went");
    CHECK(net_creds_find("nueva") != NULL, "the new one is in");
    CHECK(net_creds_find("red1") != NULL, "and the next-oldest stayed");
}

static void test_format(void)
{
    printf("file format:\n");
    net_creds_clear();
    net_creds_put("MOVISTAR_2EE0", "clave con espacios", "", "", 1000);
    net_creds_put("Eduroam", "secreto", "a@b.es", "a", 2000);

    static char text[65536];
    CHECK(net_creds_format(text, sizeof text) > 0, "formatted");

    int bad = 0;
    ieq(net_creds_parse(text, &bad), 2, "both came back");
    ieq(bad, 0, "nothing rejected");
    seq(net_creds_find("MOVISTAR_2EE0")->password, "clave con espacios",
        "a password with spaces round-trips");
    seq(net_creds_find("Eduroam")->identity, "a@b.es", "identity round-trips");
    seq(net_creds_find("MOVISTAR_2EE0")->identity, "", "an empty field stays empty");

    /* A tab inside a password would split the line and silently move the rest
     * of it into the wrong fields. Stripped on the way out rather than trusted. */
    net_creds_clear();
    net_creds_put("raro", "con\ttab", "", "", 1);
    net_creds_format(text, sizeof text);
    ieq(net_creds_parse(text, &bad), 1, "one network, not two");
    seq(net_creds_find("raro")->password, "con tab", "the tab became a space");
}

static void test_refusals(void)
{
    printf("refusals:\n");
    int bad = 0;
    ieq(net_creds_parse("", &bad), 0, "empty text");
    ieq(net_creds_parse(NULL, &bad), 0, "NULL");
    ieq(net_creds_parse("# only a comment\n", &bad), 0, "comments only");
    ieq(bad, 0, "and not counted as damage");

    /* A line with no SSID is not a network. */
    ieq(net_creds_parse("\t100\tclave\t\t\n", &bad), 0, "a line with no SSID is refused");
    ieq(bad, 1, "and counted");

    /* One bad line must not take the good one with it. */
    ieq(net_creds_parse("\t1\tx\t\t\ncasa\t2\tclave\t\t\n", &bad), 1, "the good line loaded");
    ieq(bad, 1, "the bad one was counted, not fatal");

    CHECK(!net_creds_put(NULL, "x", "", "", 1), "a NULL SSID is refused");
    CHECK(!net_creds_put("", "x", "", "", 1), "so is an empty one");
    CHECK(net_creds_at(-1) == NULL && net_creds_at(999) == NULL, "index bounds hold");
}

/* AUTOCONNECT IS A SEPARATE PROMISE FROM THE PASSWORD, and the whole of this
 * test is about the ways it could quietly stop being one: a re-save unticking
 * it, an old record being read as ticked, a round trip losing it. */
static void test_autoconnect(void)
{
    puts("rejoining is per-network, opt-in, and survives a re-save");
    net_creds_clear();

    net_creds_put("home", "secret", "", "", 100);
    CHECK(!net_creds_auto("home"), "a newly saved network does NOT rejoin by itself");

    CHECK(net_creds_set_auto("home", true), "the box can be ticked");
    CHECK(net_creds_auto("home"), "and it stays ticked");
    CHECK(!net_creds_set_auto("nowhere", true), "ticking an unknown network fails");

    /* The join screen re-saves on every attempt, right or wrong. */
    net_creds_put("home", "a-different-password", "", "", 200);
    CHECK(net_creds_auto("home"), "re-saving the password does not untick it");

    net_creds_put("cafe", "beans", "", "", 300);
    CHECK(!net_creds_auto("cafe"), "and the setting does not leak to other networks");

    /* Round trip. */
    static char text[8192];
    CHECK(net_creds_format(text, sizeof text) > 0, "it formats");
    int bad = 0;
    CHECK(net_creds_parse(text, &bad) == 2 && bad == 0, "and parses back");
    CHECK(net_creds_auto("home"), "the ticked one comes back ticked");
    CHECK(!net_creds_auto("cafe"), "the unticked one comes back unticked");

    /* A FILE WRITTEN BEFORE THIS FIELD EXISTED. Five columns, no sixth. It must
     * read as off -- a device that upgrades and starts silently rejoining
     * networks is the exact surprise this is designed not to be. */
    net_creds_clear();
    CHECK(net_creds_parse("old\t42\tpass\t\t\n", &bad) == 1, "an old record still parses");
    CHECK(!net_creds_auto("old"), "and it does not rejoin by itself");

    /* Forgetting takes the setting with it, rather than leaving it for whatever
     * network lands in the slot next. */
    net_creds_clear();
    net_creds_put("home", "secret", "", "", 100);
    net_creds_set_auto("home", true);
    net_creds_forget("home");
    net_creds_put("home", "secret", "", "", 400);
    CHECK(!net_creds_auto("home"), "forgetting and re-adding starts from off");
}

int main(void)
{
    test_put_find();
    test_autoconnect();
    test_eviction();
    test_format();
    test_refusals();
    if (fails) {
        printf("%d FAILED\n", fails);
        return 1;
    }
    printf("net_creds: all pass\n");
    return 0;
}
