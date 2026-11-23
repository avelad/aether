#include "os_dirwalk.h"
#include "os_text.h"

#include <dirent.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

/* One entry, held just long enough to sort it. The name is strdup'ed rather
 * than kept in a fixed 256-byte slot: a folder of a thousand files would cost a
 * quarter of a megabyte that way, and almost every name is short. */
typedef struct {
    char *name;
    bool isdir;
    long size;
    time_t mtime;
} walk_ent_t;

static int walk_cmp(const void *a, const void *b)
{
    const walk_ent_t *x = a;
    const walk_ent_t *y = b;
    if (x->isdir != y->isdir) {
        return x->isdir ? -1 : 1;   /* folders first */
    }
    int c = strcasecmp(x->name, y->name);
    /* Two names differing only in case still need a stable order, or qsort is
     * free to swap them between one listing and the next. */
    return c != 0 ? c : strcmp(x->name, y->name);
}

int os_dirwalk(const char *dir, os_dir_cb cb, void *user)
{
    if (dir == NULL || cb == NULL) {
        return -1;
    }

    DIR *d = opendir(dir);
    if (d == NULL) {
        return -1;      /* NOT the same as empty — see the header */
    }

    /* COLLECT, SORT, THEN REPORT.
     *
     * The filesystem's own order is, on FAT, creation order, so an album
     * copied to the card would come out 04, 05, 02, 12 -- in Files, Gallery and
     * Music alike, because all three walk through here.
     *
     * A sort needs the whole directory in memory before anything can be shown,
     * but every caller builds exactly that array before it draws a single row
     * anyway, so the memory is spent either way. */
    walk_ent_t *ents = NULL;
    int n = 0;
    int cap = 0;

    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') {
            continue;   /* . .. and hidden, together */
        }

        char full[OS_DIR_PATH_MAX];
        /* THE GUARD. snprintf returns what it WOULD have written, so a return
         * at or past the buffer size means the join was truncated — and a
         * truncated path names a different file, which stat() will happily
         * answer about. */
        int len = snprintf(full, sizeof full, "%s/%s", dir, e->d_name);
        if (len < 0 || len >= (int)sizeof full) {
            continue;
        }

        struct stat st;
        if (stat(full, &st) != 0) {
            continue;
        }

        if (n == cap) {
            int ncap = cap ? cap * 2 : 64;
            walk_ent_t *grown = realloc(ents, (size_t)ncap * sizeof *ents);
            if (grown == NULL) {
                break;        /* report what we have, not nothing */
            }
            ents = grown;
            cap = ncap;
        }
        char *copy = strdup(e->d_name);
        if (copy == NULL) {
            break;
        }
        ents[n].name = copy;
        ents[n].isdir = S_ISDIR(st.st_mode);
        ents[n].size = ents[n].isdir ? 0 : (long)st.st_size;
        ents[n].mtime = st.st_mtime;
        n++;
    }
    closedir(d);

    if (n > 1) {
        qsort(ents, (size_t)n, sizeof *ents, walk_cmp);
    }

    for (int i = 0; i < n; i++) {
        char full[OS_DIR_PATH_MAX];
        int len = snprintf(full, sizeof full, "%s/%s", dir, ents[i].name);
        if (len < 0 || len >= (int)sizeof full) {
            continue;
        }

        /* COMPOSED FOR READING, NEVER FOR OPENING. macOS writes filenames
         * decomposed, so "Pócimas" arrives as o + combining acute and drew as
         * "Po□cimas" -- no font has a glyph for an accent standing alone. The
         * label is what a person reads; `name` and `path` stay exactly the
         * bytes the filesystem holds, because composing those would build a
         * path to a file that is not there. */
        char label[OS_DIR_NAME_MAX];
        os_text_label(ents[i].name, label, sizeof label);

        os_dir_entry_t ent = {
            .name = ents[i].name,
            .label = label,
            .path = full,
            .isdir = ents[i].isdir,
            .size = ents[i].size,
            .mtime = ents[i].mtime,
        };
        cb(&ent, user);
    }

    for (int i = 0; i < n; i++) {
        free(ents[i].name);
    }
    free(ents);
    return n;
}

bool os_dirwalk_ext_is(const char *name, const char *ext)
{
    if (name == NULL || ext == NULL) {
        return false;
    }
    const char *dot = strrchr(name, '.');
    return dot != NULL && strcasecmp(dot, ext) == 0;
}

void os_dirwalk_size_text(long bytes, char *out, size_t max)
{
    if (out == NULL || max == 0) {
        return;
    }
    if (bytes < 1024) {
        snprintf(out, max, "%ld B", bytes);
    } else if (bytes < 1024 * 1024) {
        snprintf(out, max, "%.1f KB", bytes / 1024.0);
    } else {
        snprintf(out, max, "%.1f MB", bytes / (1024.0 * 1024.0));
    }
}
