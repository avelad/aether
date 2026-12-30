/* Host test for os_save: replacing a file without losing it.
 *
 * Built by run.sh with POSIX rename() and with FatFs's, which refuses an
 * existing target (appdata_fat_rename.c). What a cut leaves after each step is
 * set up by hand from the steps in os_save.h, not by interrupting the code. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "os_save.h"

static int fails;
static char root[256];
static char s_path[512];

#define CHECK(c, m)                    \
    do {                               \
        if (!(c)) {                    \
            printf("  FAIL: %s\n", m); \
            fails++;                   \
        }                              \
    } while (0)

static const char *at(const char *name)
{
    static char p[4][512];
    static int k;
    k = (k + 1) % 4;
    snprintf(p[k], sizeof p[k], "%s/%s", root, name);
    return p[k];
}

static void put(const char *name, const char *text)
{
    FILE *f = fopen(at(name), "wb");
    if (f) {
        fputs(text, f);
        fclose(f);
    }
}

/* The file holds exactly `want`; NULL: there is no such file. */
static bool has(const char *name, const char *want)
{
    char buf[64] = "";
    FILE *f = fopen(at(name), "rb");
    if (!f) {
        return want == NULL;
    }
    const size_t n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    return want && n == strlen(want) && memcmp(buf, want, n) == 0;
}

static void clean(void)
{
    remove(at("n"));
    remove(at("n.tmp"));
    remove(at("n.bak"));
    remove(at("n.part"));
}

int main(void)
{
    snprintf(root, sizeof root, "/tmp/aether-save-XXXXXX");
    if (!mkdtemp(root)) {
        return 1;
    }
    snprintf(s_path, sizeof s_path, "%s", at("n"));

    CHECK(os_save_file(s_path, "one", 3) && has("n", "one"), "a new file");
    CHECK(os_save_file(s_path, "two", 3) && has("n", "two"), "a file replaced");
    CHECK(has("n.tmp", NULL) && has("n.bak", NULL), "nothing left beside it");
    CHECK(os_save_file(s_path, NULL, 0) && has("n", ""), "an empty file");

    /* A stale backup beside a good file is never what comes back. */
    clean();
    put("n", "good");
    put("n.bak", "stale");
    CHECK(os_save_recover(s_path) && has("n", "good"), "the file wins over its backup");
    CHECK(os_save_file(s_path, "new", 3) && has("n", "new") && has("n.bak", NULL), "a stale backup is replaced");

    /* Cut while writing: the old file and half of the new one. */
    clean();
    put("n", "old");
    put("n.tmp", "ne");
    CHECK(os_save_recover(s_path) && has("n", "old"), "cut while writing: the old one");
    CHECK(os_save_file(s_path, "new", 3) && has("n", "new") && has("n.tmp", NULL), "and the next save works");

    /* Cut between the two renames. */
    clean();
    put("n.bak", "old");
    put("n.tmp", "new");
    CHECK(os_save_recover(s_path) && has("n", "old") && has("n.bak", NULL), "cut between renames: the old one");

    /* The same, saved again before anybody reads: the backup serves until the
     * new file is in place, and goes then. */
    clean();
    put("n.bak", "old");
    CHECK(os_save_file(s_path, "new", 3) && has("n", "new") && has("n.bak", NULL), "a save over a lone backup");

    /* A writer that failed leaves what was there. */
    clean();
    put("n", "old");
    FILE *f = os_save_begin(s_path);
    CHECK(f && fputs("ha", f) >= 0 && !os_save_end(f, s_path, false), "a failed writer says so");
    CHECK(has("n", "old") && has("n.tmp", NULL), "and changes nothing");

    /* A download that is not there must not cost the file. */
    CHECK(!os_save_replace(at("n.part"), s_path) && has("n", "old") && has("n.bak", NULL), "no download, no change");
    put("n.part", "got");
    CHECK(os_save_replace(at("n.part"), s_path) && has("n", "got") && has("n.part", NULL), "a download in place");

    /* Deleted for good. */
    put("n.bak", "ghost");
    CHECK(os_save_remove(s_path) && !os_save_recover(s_path) && has("n.bak", NULL), "a deleted file stays deleted");
    CHECK(os_save_remove(s_path), "deleting what is not there");

    /* Never over a directory, nor without one. */
    CHECK(!os_save_file(root, "x", 1), "a directory is not replaced");
    char tmp[300];
    snprintf(tmp, sizeof tmp, "%s.tmp", root);
    CHECK(access(tmp, F_OK) != 0, "and nothing stays beside it");
    CHECK(!os_save_file(at("no/such/n"), "x", 1), "no directory");
    CHECK(!os_save_file("", "x", 1) && !os_save_file(NULL, "x", 1) && !os_save_file(s_path, NULL, 1), "bad arguments");
    char *longest = calloc(1, 600);
    memset(longest, 'a', 599);
    CHECK(!os_save_file(longest, "x", 1), "a path too long");
    free(longest);

    clean();
    rmdir(root);
    printf("os_save (%s rename): %d failures\n", SAVE_RENAME, fails);
    return fails ? 1 : 0;
}
