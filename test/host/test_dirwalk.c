/* os_dirwalk against a real directory tree, including the case its whole
 * existence is justified by: a name long enough to overflow the path join. */
#include "os_dirwalk.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int s_fail;
static void ok(const char *what, int cond)
{
    printf("%s %s\n", cond ? "  ok  " : "  FAIL", what);
    if (!cond) {
        s_fail = 1;
    }
}

typedef struct {
    int dirs, files;
    int dir_before_file;   /* 1 while no file has been seen yet */
    int order_ok;
    long total;
    char last_dir[256];
    int path_joined_ok;
} tally_t;

static void count(const os_dir_entry_t *e, void *user)
{
    tally_t *t = user;
    if (e->isdir) {
        t->dirs++;
        if (!t->dir_before_file) {
            t->order_ok = 0;   /* a folder after a file */
        }
        snprintf(t->last_dir, sizeof t->last_dir, "%s", e->name);
    } else {
        t->dir_before_file = 0;
        t->files++;
        t->total += e->size;
        /* The path must be the join, not the bare name. */
        if (strstr(e->path, e->name) == NULL || e->path[0] != '/') {
            t->path_joined_ok = 0;
        }
    }
}

/* Records the order entries arrive in, so the sort can be checked rather than
 * assumed. */
typedef struct {
    char names[32][OS_DIR_NAME_MAX];
    int n;
} order_t;

static void record(const os_dir_entry_t *e, void *user)
{
    order_t *o = user;
    if (o->n < 32) {
        snprintf(o->names[o->n++], OS_DIR_NAME_MAX, "%s", e->name);
    }
}

static void touch(const char *path, size_t bytes)
{
    FILE *f = fopen(path, "wb");
    assert(f);
    for (size_t i = 0; i < bytes; i++) {
        fputc('x', f);
    }
    fclose(f);
}

int main(void)
{
    printf("dirwalk\n");

    char root[] = "/tmp/aether_dirwalk_XXXXXX";
    assert(mkdtemp(root));

    char p[512];
    snprintf(p, sizeof p, "%s/sub", root);
    mkdir(p, 0755);
    snprintf(p, sizeof p, "%s/other", root);
    mkdir(p, 0755);
    snprintf(p, sizeof p, "%s/a.txt", root);
    touch(p, 10);
    snprintf(p, sizeof p, "%s/b.JPG", root);
    touch(p, 2048);
    /* A dotfile, which every caller skipped and none of them tested. */
    snprintf(p, sizeof p, "%s/.hidden", root);
    touch(p, 5);

    /* ALPHABETICAL, AND THE FIXTURE IS BUILT OUT OF ORDER ON PURPOSE.
     *
     * Created 04, 05, 02, 12, 07 -- the same shape as the album that exposed
     * this, where FAT handed back creation order and all three browsers showed
     * it. If the sort were removed this would fail rather than quietly pass on
     * a filesystem that happens to answer in order. */
    {
        char sp[] = "/tmp/aether_dirsort_XXXXXX";
        assert(mkdtemp(sp));
        const char *made[] = {
            "04_Medley.mp3", "05_Ben.mp3", "02_Never.mp3", "12_Workin.mp3", "07_Beat_It.mp3"};
        for (int i = 0; i < 5; i++) {
            char f[600];
            snprintf(f, sizeof f, "%s/%s", sp, made[i]);
            touch(f, 1);
        }
        /* Two folders, also out of order, to pin "folders first, then sorted". */
        char d[600];
        snprintf(d, sizeof d, "%s/zz_disc2", sp);
        mkdir(d, 0755);
        snprintf(d, sizeof d, "%s/aa_disc1", sp);
        mkdir(d, 0755);

        order_t o = {0};
        int sn = os_dirwalk(sp, record, &o);
        assert(sn == 7);
        assert(strcmp(o.names[0], "aa_disc1") == 0);
        assert(strcmp(o.names[1], "zz_disc2") == 0);
        assert(strcmp(o.names[2], "02_Never.mp3") == 0);
        assert(strcmp(o.names[3], "04_Medley.mp3") == 0);
        assert(strcmp(o.names[4], "05_Ben.mp3") == 0);
        assert(strcmp(o.names[5], "07_Beat_It.mp3") == 0);
        assert(strcmp(o.names[6], "12_Workin.mp3") == 0);
        printf("  ok   folders then files, each alphabetically\n");

        /* Case must not split the list into two blocks. */
        char c1[600], c2[600], c3[600];
        snprintf(c1, sizeof c1, "%s/Beta.txt", sp);
        touch(c1, 1);
        snprintf(c2, sizeof c2, "%s/alpha.txt", sp);
        touch(c2, 1);
        snprintf(c3, sizeof c3, "%s/Gamma.txt", sp);
        touch(c3, 1);
        order_t o2 = {0};
        os_dirwalk(sp, record, &o2);
        int ia = -1, ib = -1, ig = -1;
        for (int i = 0; i < o2.n; i++) {
            if (!strcmp(o2.names[i], "alpha.txt")) {
                ia = i;
            }
            if (!strcmp(o2.names[i], "Beta.txt")) {
                ib = i;
            }
            if (!strcmp(o2.names[i], "Gamma.txt")) {
                ig = i;
            }
        }
        assert(ia >= 0 && ib > ia && ig > ib);
        printf("  ok   ...case-insensitively\n");
    }

    tally_t t = {.dir_before_file = 1, .order_ok = 1, .path_joined_ok = 1};
    int n = os_dirwalk(root, count, &t);

    ok("visits every entry", n == 4);
    ok("...skipping dotfiles", t.files == 2);
    ok("...both folders", t.dirs == 2);
    ok("folders come before files", t.order_ok);
    ok("sizes are the real ones", t.total == 10 + 2048);
    ok("path is the join, absolute", t.path_joined_ok);

    /* A directory that is not there is NOT an empty directory: the two want
     * different screens, so they must not return the same thing. */
    ok("a missing directory returns -1", os_dirwalk("/nonexistent/xyz", count, &t) == -1);

    /* And an empty one returns 0, not -1. */
    snprintf(p, sizeof p, "%s/sub", root);
    tally_t e = {.dir_before_file = 1, .order_ok = 1, .path_joined_ok = 1};
    ok("an empty directory returns 0", os_dirwalk(p, count, &e) == 0);

    /* THE CASE THIS COMPONENT EXISTS FOR, with a negative control that bites.
     *
     * A join that would overflow must be SKIPPED. Checking only that the long
     * entry does not appear PASSES with the guard deleted, because a truncated
     * path usually does not exist and stat() fails anyway.
     *
     * The dangerous case is a truncated path that DOES exist, and it is
     * arranged here: nest until the directory is 506 bytes, so the join keeps
     * only four characters of the name, and put a real directory called "aaaa"
     * beside a file called "aaaa...". Without the guard the file is stat()ed as
     * that directory and reported as a FOLDER with the file's name. */
    {
        char deep[1024];
        int off = snprintf(deep, sizeof deep, "%s", root);
        const int WANT = OS_DIR_PATH_MAX - 6;          /* leaves room for "/aaaa" */
        while (off + 21 <= WANT) {
            int add = snprintf(deep + off, sizeof deep - (size_t)off, "/dddddddddddddddddddd");
            if (add <= 0 || mkdir(deep, 0755) != 0) {
                deep[off] = '\0';
                break;
            }
            off += add;
        }
        /* One last component of exactly the right length to hit WANT. */
        int need = WANT - off - 1;
        if (need > 0 && need < 200) {
            char tail[256];
            tail[0] = '/';
            for (int i = 0; i < need; i++) {
                tail[1 + i] = 'p';
            }
            tail[1 + need] = '\0';
            if (snprintf(deep + off, sizeof deep - (size_t)off, "%s", tail) > 0 && mkdir(deep, 0755) == 0) {
                off += need + 1;
            }
        }
        ok("the fixture is exactly at the ceiling", off == WANT);

        /* deep and the longest suffix below: the fixture itself must not truncate. */
        char sib[sizeof deep + 16], big[sizeof deep + 16];
        snprintf(sib, sizeof sib, "%s/aaaa", deep);
        snprintf(big, sizeof big, "%s/aaaaZZZZZZZZZZ", deep);
        int made_dir = mkdir(sib, 0755) == 0;
        FILE *f = fopen(big, "wb");
        ok("...with a real directory the truncation would land on", made_dir);
        ok("...and a file whose join overflows", f != NULL);
        if (f) {
            fputc('x', f);
            fclose(f);
        }

        /* What the guard must produce: the sibling directory, and nothing else.
         * Without it, os_dirwalk reports TWO directories — the second being the
         * file, stat()ed through a truncated path. */
        tally_t d = {.dir_before_file = 1, .order_ok = 1, .path_joined_ok = 1};
        int m = os_dirwalk(deep, count, &d);
        ok("an over-long join is skipped, not truncated onto another file",
            m == 1 && d.dirs == 1 && d.files == 0 && !strcmp(d.last_dir, "aaaa"));

        unlink(big);
        rmdir(sib);
    }

    ok("ext_is is case-insensitive", os_dirwalk_ext_is("A.JPG", ".jpg"));
    ok("...and anchored at the last dot", !os_dirwalk_ext_is("a.jpg.txt", ".jpg"));
    ok("...and false with no dot", !os_dirwalk_ext_is("README", ".md"));

    char sz[32];
    os_dirwalk_size_text(673, sz, sizeof sz);
    ok("673 B", !strcmp(sz, "673 B"));
    os_dirwalk_size_text(26522, sz, sizeof sz);
    ok("25.9 KB", !strcmp(sz, "25.9 KB"));
    os_dirwalk_size_text(1468006, sz, sizeof sz);
    ok("1.4 MB", !strcmp(sz, "1.4 MB"));

    printf("dirwalk: %s\n", s_fail ? "FAILED" : "all checks passed");
    return s_fail;
}
