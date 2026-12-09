/* Host test for the microSD helper. Runs against a real temporary directory,
 * because the whole point of this component is what it does to a filesystem and
 * a mocked one would be testing the mock.
 *
 * The cases that matter are the ones the six hand-rolled copies got differently
 * from each other: a path that already exists, a path several levels deep, a
 * trailing slash, and a string literal being passed in — which the recursive
 * version must not write to, or it crashes on read-only memory.
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>
#include <time.h>

#include "os_storage.h"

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

static char ROOT[128];

static bool is_dir(const char *p)
{
    struct stat st;
    return stat(p, &st) == 0 && S_ISDIR(st.st_mode);
}

static void write_file(const char *path, size_t bytes)
{
    FILE *f = fopen(path, "wb");
    if (!f) {
        printf("  FAIL: could not write %s\n", path);
        fails++;
        return;
    }
    for (size_t i = 0; i < bytes; i++) {
        fputc('x', f);
    }
    fclose(f);
}

static void test_ensure(void)
{
    printf("ensure:\n");
    char p[256];

    snprintf(p, sizeof p, "%s/one", ROOT);
    CHECK(os_storage_ensure(p), "a single level is created");
    CHECK(is_dir(p), "and it really is a directory");

    /* Twice. Already existing is the common case and must not be a failure. */
    CHECK(os_storage_ensure(p), "creating it again succeeds");

    /* Several levels at once — the tile cache's case, and the reason svc_tiles
     * had grown its own private recursive copy. */
    snprintf(p, sizeof p, "%s/maps/14/8192", ROOT);
    CHECK(os_storage_ensure(p), "three missing levels are created");
    CHECK(is_dir(p), "the deepest one exists");
    snprintf(p, sizeof p, "%s/maps/14", ROOT);
    CHECK(is_dir(p), "and so does the one above it");

    /* A trailing slash must not produce an empty final component. */
    snprintf(p, sizeof p, "%s/trailing/", ROOT);
    CHECK(os_storage_ensure(p), "a trailing slash is tolerated");
    snprintf(p, sizeof p, "%s/trailing", ROOT);
    CHECK(is_dir(p), "and the directory is the one intended");

    /* A FILE sitting where the directory should be is a real failure, not a
     * success — the caller is about to write into it. */
    snprintf(p, sizeof p, "%s/afile", ROOT);
    write_file(p, 4);
    CHECK(!os_storage_ensure(p), "a file in the way is not a directory");

    CHECK(!os_storage_ensure(NULL), "NULL is refused");
    CHECK(!os_storage_ensure(""), "so is empty");
}

/* The recursive version overwrites separators as it walks. If it does that in
 * place it writes to the caller's string — and the callers pass string
 * literals, which live in read-only memory. This test passes a literal, so a
 * regression is a crash here rather than on the board. */
static void test_ensure_does_not_write_to_its_argument(void)
{
    printf("const-safety:\n");
    static const char *literal = "/tmp/aether_storage_literal/a/b";
    CHECK(os_storage_ensure(literal), "a string literal path works");
    seq(literal, "/tmp/aether_storage_literal/a/b", "and was not modified");
    CHECK(is_dir("/tmp/aether_storage_literal/a/b"), "the directory exists");
    CHECK(system("rm -rf /tmp/aether_storage_literal") == 0, "and is removed afterwards");
}

static void test_ensure_parent(void)
{
    printf("ensure_parent:\n");
    char p[256];
    snprintf(p, sizeof p, "%s/deep/er/still/file.txt", ROOT);
    CHECK(os_storage_ensure_parent(p), "the parent chain is created");
    snprintf(p, sizeof p, "%s/deep/er/still", ROOT);
    CHECK(is_dir(p), "up to the last directory");

    /* No directory component at all: nothing to make, and that is success —
     * not the failure a naive implementation returns. */
    CHECK(os_storage_ensure_parent("file.txt"), "a bare filename has nothing to create");
    CHECK(os_storage_ensure_parent("/file.txt"), "a file at the root likewise");
    CHECK(!os_storage_ensure_parent(NULL), "NULL is refused");
}

static void test_dir_bytes(void)
{
    printf("usage:\n");
    char p[256], q[256];

    snprintf(p, sizeof p, "%s/usage", ROOT);
    os_storage_ensure(p);
    snprintf(q, sizeof q, "%s/usage/a.bin", ROOT);
    write_file(q, 1000);
    snprintf(q, sizeof q, "%s/usage/b.bin", ROOT);
    write_file(q, 24);

    int files = 0;
    ieq((long)os_storage_dir_bytes(p, &files), 1024, "two files add up");
    ieq(files, 2, "and are counted");

    /* Subdirectories count too — a tile cache is nothing but subdirectories,
     * and a total that stopped at the top level would read as almost empty. */
    snprintf(q, sizeof q, "%s/usage/sub/deeper", ROOT);
    os_storage_ensure(q);
    snprintf(q, sizeof q, "%s/usage/sub/deeper/c.bin", ROOT);
    write_file(q, 512);
    ieq((long)os_storage_dir_bytes(p, &files), 1536, "a nested file is included");
    ieq(files, 3, "and counted");

    /* A directory that is not there is 0, not an error: it is what "no card"
     * and "this app has never written anything" both look like. */
    snprintf(q, sizeof q, "%s/never", ROOT);
    ieq((long)os_storage_dir_bytes(q, &files), 0, "an absent directory is zero");
    ieq(files, 0, "with no files");
    ieq((long)os_storage_dir_bytes(NULL, NULL), 0, "NULL is zero, not a crash");
}

static void test_format(void)
{
    printf("format:\n");
    char b[32];
    os_storage_format_bytes(0, b, sizeof b);
    seq(b, "0 B", "zero");
    os_storage_format_bytes(512, b, sizeof b);
    seq(b, "512 B", "bytes");
    os_storage_format_bytes(1024, b, sizeof b);
    seq(b, "1 kB", "one kB");
    os_storage_format_bytes(18 * 1024, b, sizeof b);
    seq(b, "18 kB", "no decimal below a MB");
    os_storage_format_bytes(1024 * 1024, b, sizeof b);
    seq(b, "1,0 MB", "one MB");
    os_storage_format_bytes(1536 * 1024, b, sizeof b);
    seq(b, "1,5 MB", "a decimal from a MB up");
    os_storage_format_bytes(1024u * 1024u * 1024u, b, sizeof b);
    seq(b, "1,0 GB", "one GB");
    /* 2.8 GB — the size a real tile cache reaches, and the number the storage
     * screen exists to show. */
    os_storage_format_bytes((size_t)(2.8 * 1024 * 1024 * 1024), b, sizeof b);
    seq(b, "2,8 GB", "a full tile cache");
    /* The carry rounding creates. Truncating gives "1,9"; rounding gives ten
     * tenths, which must become 2,0 and not "1,10". */
    os_storage_format_bytes((size_t)(1.97 * 1024 * 1024 * 1024), b, sizeof b);
    seq(b, "2,0 GB", "ten tenths carries into the whole");
}

static void test_export(void)
{
    /* path holds dir, '/', name and ".tmp": sized from them, never truncated. */
    char dir[200], name[128], again[128], path[sizeof dir + sizeof name + 8];
    snprintf(dir, sizeof dir, "%s/exp", ROOT);
    CHECK(os_storage_ensure(dir), "export dir");

    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    char want[64];
    snprintf(want, sizeof want, "book-%04d-%02d-%02d.vcf", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday);

    CHECK(os_storage_export_file(dir, "book", "vcf", "ABC", 3, name, sizeof name), "an export writes");
    seq(name, want, "the name carries the stem, today's date and the extension");
    snprintf(path, sizeof path, "%s/%s", dir, name);
    struct stat st;
    CHECK(stat(path, &st) == 0 && st.st_size == 3, "the file holds exactly the data");

    CHECK(os_storage_export_file(dir, "book", "vcf", "DEFG", 4, again, sizeof again),
        "a second export the same day writes");
    CHECK(strcmp(again, name) != 0, "…under another name");
    CHECK(strstr(again, "-2.vcf") != NULL, "…the same name with -2");
    CHECK(stat(path, &st) == 0 && st.st_size == 3, "…and the first one is untouched");

    snprintf(path, sizeof path, "%s/%s.tmp", dir, name);
    CHECK(stat(path, &st) != 0, "no temporary file is left behind");

    CHECK(!os_storage_export_file("/nonexistent/aether", "book", "vcf", "A", 1, name, sizeof name),
        "a missing card is a failure, not a created directory");
    CHECK(
        !os_storage_export_file(NULL, "book", "vcf", "A", 1, name, sizeof name), "no directory is a failure");
}

int main(void)
{
    snprintf(ROOT, sizeof ROOT, "/tmp/aether_storage_test_%d", (int)getpid());
    char cmd[2 * sizeof ROOT + 32];
    snprintf(cmd, sizeof cmd, "rm -rf %s && mkdir -p %s", ROOT, ROOT);
    if (system(cmd) != 0) {
        printf("could not make %s\n", ROOT);
        return 1;
    }

    test_ensure();
    test_ensure_does_not_write_to_its_argument();
    test_ensure_parent();
    test_dir_bytes();
    test_format();
    test_export();

    snprintf(cmd, sizeof cmd, "rm -rf %s", ROOT);
    if (system(cmd) != 0) {
        printf("  (could not clean up %s)\n", ROOT);
    }

    if (fails) {
        printf("%d FAILED\n", fails);
        return 1;
    }
    printf("os_storage: all pass\n");
    return 0;
}
