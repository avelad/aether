/* Host test for an app's data files (components/os_appload/appload_data.c).
 *
 * Against a real temporary directory, built twice by run.sh: with POSIX
 * rename(), which replaces its target, and with FatFs's, which refuses one
 * (appdata_fat_rename.c) -- the card's. The expectations are the contract in
 * os_appdata.h, not this code's output: what a read returns after a power cut
 * at each step of a replace is set up by hand, file by file, rather than
 * produced by interrupting the writer.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "appload_data.h"

static int fails;

#define CHECK(c, m)                    \
    do {                               \
        if (!(c)) {                    \
            printf("  FAIL: %s\n", m); \
            fails++;                   \
        }                              \
    } while (0)

static char root[256];

static void put(const char *name, const char *text)
{
    char p[512];
    snprintf(p, sizeof p, "%s/%s", root, name);
    FILE *f = fopen(p, "wb");
    if (!f) {
        printf("  FAIL: cannot create %s\n", p);
        fails++;
        return;
    }
    fputs(text, f);
    fclose(f);
}

static bool there(const char *name)
{
    char p[512];
    struct stat st;
    snprintf(p, sizeof p, "%s/%s", root, name);
    return stat(p, &st) == 0;
}

static void reads(const char *name, const char *want, const char *msg)
{
    char p[512];
    char buf[64] = {0};
    snprintf(p, sizeof p, "%s/%s", root, name);
    const int n = appload_data_read_file(p, buf, sizeof buf - 1);
    if (!want) {
        if (n != -1) {
            printf("  FAIL: %s -> %d bytes \"%s\", want none\n", msg, n, buf);
            fails++;
        }
        return;
    }
    if (n != (int)strlen(want) || strcmp(buf, want) != 0) {
        printf("  FAIL: %s -> %d \"%s\", want \"%s\"\n", msg, n, buf, want);
        fails++;
    }
}

static void clean(void)
{
    static const char *const F[] = {"s", "s.tmp", "s.bak"};
    for (size_t i = 0; i < sizeof F / sizeof *F; i++) {
        char p[512];
        snprintf(p, sizeof p, "%s/%s", root, F[i]);
        remove(p);
    }
}

static void test_names(void)
{
    static const char *const GOOD[] = {"best", "game.v1", "save_2", "a-b", "slots/1", "x"};
    static const char *const BAD[] = {"", "Best", "../x", "a/../b", ".hidden", "slots/.x", "/abs", "dir/",
        "a/b/c", "a//b", "s.tmp", "s.bak", "a:b", "a b", "ñ"};
    for (size_t i = 0; i < sizeof GOOD / sizeof *GOOD; i++) {
        if (!appload_data_name_ok(GOOD[i])) {
            printf("  FAIL: \"%s\" refused\n", GOOD[i]);
            fails++;
        }
    }
    for (size_t i = 0; i < sizeof BAD / sizeof *BAD; i++) {
        if (appload_data_name_ok(BAD[i])) {
            printf("  FAIL: \"%s\" accepted\n", BAD[i]);
            fails++;
        }
    }
    char n63[64];
    char n64[65];
    memset(n63, 'a', 63);
    n63[63] = '\0';
    memset(n64, 'a', 64);
    n64[64] = '\0';
    CHECK(appload_data_name_ok(n63), "63 characters accepted");
    CHECK(!appload_data_name_ok(n64), "64 characters refused");
    CHECK(!appload_data_name_ok(NULL), "NULL refused");
}

static void test_paths(void)
{
    char out[APPLOAD_DATA_PATH_MAX];
    CHECK(appload_data_dir("2048", out, sizeof out) && strcmp(out, "/sdcard/appdata/2048") == 0, "dir of 2048");
    CHECK(!appload_data_dir(NULL, out, sizeof out), "no app, no dir");
    CHECK(!appload_data_dir("", out, sizeof out), "empty id");
    CHECK(!appload_data_dir("../x", out, sizeof out), "id with a path");
    CHECK(appload_data_join("/d", "best", out, sizeof out) == 7 && strcmp(out, "/d/best") == 0, "join");
    CHECK(appload_data_join("/d", "Best", out, sizeof out) == -1, "join refuses a bad name");
    /* "/d/best" is 7 characters; with ".tmp" and the NUL it needs 12. */
    CHECK(appload_data_join("/d", "best", out, 12) == 7, "join fits exactly");
    CHECK(appload_data_join("/d", "best", out, 11) == -1, "join leaves no room for the suffix");
}

static void test_write_read(void)
{
    char p[512];
    snprintf(p, sizeof p, "%s/s", root);
    clean();
    reads("s", NULL, "nothing written");
    CHECK(appload_data_write_file(p, "one", 3), "first write");
    reads("s", "one", "first write reads back");
    CHECK(appload_data_write_file(p, "second", 6), "replace");
    reads("s", "second", "replace reads back");
    CHECK(!there("s.tmp") && !there("s.bak"), "a replace leaves no side files");
    CHECK(appload_data_write_file(p, NULL, 0), "empty write");
    reads("s", "", "empty file reads as 0 bytes");

    char big[8];
    CHECK(appload_data_write_file(p, "123456789", 9), "nine bytes");
    CHECK(appload_data_read_file(p, big, sizeof big) == -1, "longer than max is refused");

    char sub[512];
    snprintf(sub, sizeof sub, "%s/slots/1", root);
    CHECK(appload_data_write_file(sub, "slot", 4), "write creates the subdirectory");
    reads("slots/1", "slot", "subdirectory reads back");
}

/* Each state a power cut can leave, built by hand. */
static void test_interrupted(void)
{
    char p[512];
    snprintf(p, sizeof p, "%s/s", root);

    clean();
    put("s", "old");
    put("s.tmp", "ne");
    reads("s", "old", "cut while writing .tmp");

    clean();
    put("s.bak", "old");
    put("s.tmp", "new");
    reads("s", "old", "cut after moving the old file aside");

    clean();
    put("s", "new");
    put("s.bak", "old");
    reads("s", "new", "cut before removing .bak");

    clean();
    put("s.tmp", "new");
    reads("s", NULL, "cut during the first write");

    /* The next write from each leftover state completes and tidies. */
    clean();
    put("s.bak", "old");
    put("s.tmp", "stale");
    CHECK(appload_data_write_file(p, "next", 4), "write after a cut between renames");
    reads("s", "next", "it reads the new file");
    CHECK(!there("s.tmp") && !there("s.bak"), "and leaves no side files");

    clean();
    put("s", "new");
    put("s.bak", "old");
    CHECK(appload_data_write_file(p, "next", 4), "write over a stale .bak");
    reads("s", "next", "it reads the new file");
    CHECK(!there("s.bak"), "and the .bak is gone");
}

static void test_remove(void)
{
    char p[512];
    snprintf(p, sizeof p, "%s/s", root);
    clean();
    put("s", "a");
    put("s.bak", "b");
    put("s.tmp", "c");
    CHECK(appload_data_remove_file(p), "remove");
    CHECK(!there("s") && !there("s.bak") && !there("s.tmp"), "remove takes the side files");
    reads("s", NULL, "removed file does not come back from .bak");
    CHECK(appload_data_remove_file(p), "removing nothing is success");

    char tree[512];
    snprintf(tree, sizeof tree, "%s/tree", root);
    char f[600];
    snprintf(f, sizeof f, "%s/a/b", tree);
    CHECK(appload_data_write_file(f, "x", 1), "nested file");
    snprintf(f, sizeof f, "%s/top", tree);
    CHECK(appload_data_write_file(f, "y", 1), "top file");
    CHECK(appload_data_remove_tree(tree), "remove tree");
    CHECK(!there("tree"), "tree gone");
    CHECK(appload_data_remove_tree(tree), "removing a missing tree is success");
}

int main(void)
{
    snprintf(root, sizeof root, "/tmp/aether-appdata-XXXXXX");
    if (!mkdtemp(root)) {
        perror("mkdtemp");
        return 1;
    }
    test_names();
    test_paths();
    test_write_read();
    test_interrupted();
    test_remove();

    char sub[512];
    snprintf(sub, sizeof sub, "%s/slots", root);
    appload_data_remove_tree(sub);
    clean();
    rmdir(root);
    printf("appdata (%s): %s\n", APPDATA_RENAME, fails ? "FAILED" : "ok");
    return fails ? 1 : 0;
}
