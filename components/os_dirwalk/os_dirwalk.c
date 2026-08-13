#include "os_dirwalk.h"

#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

int os_dirwalk(const char *dir, os_dir_cb cb, void *user)
{
    if (dir == NULL || cb == NULL) return -1;

    DIR *d = opendir(dir);
    if (d == NULL) return -1;      /* NOT the same as empty — see the header */

    int seen = 0;
    /* Two passes so folders come out first. rewinddir rather than sorting: the
     * lists are read once and drawn once, and a sort would need the whole
     * directory in memory before anything could be shown. */
    for (int pass = 0; pass < 2; pass++) {
        rewinddir(d);
        struct dirent *e;
        while ((e = readdir(d)) != NULL) {
            if (e->d_name[0] == '.') continue;   /* . .. and hidden, together */

            char full[OS_DIR_PATH_MAX];
            /* THE GUARD. snprintf returns what it WOULD have written, so a
             * return at or past the buffer size means the join was truncated —
             * and a truncated path names a different file, which stat() will
             * happily answer about. */
            int n = snprintf(full, sizeof full, "%s/%s", dir, e->d_name);
            if (n < 0 || n >= (int)sizeof full) continue;

            struct stat st;
            if (stat(full, &st) != 0) continue;

            bool isdir = S_ISDIR(st.st_mode);
            if ((pass == 0) != isdir) continue;

            os_dir_entry_t ent = {
                .name  = e->d_name,
                .path  = full,
                .isdir = isdir,
                .size  = isdir ? 0 : (long)st.st_size,
            };
            cb(&ent, user);
            seen++;
        }
    }
    closedir(d);
    return seen;
}

bool os_dirwalk_ext_is(const char *name, const char *ext)
{
    if (name == NULL || ext == NULL) return false;
    const char *dot = strrchr(name, '.');
    return dot != NULL && strcasecmp(dot, ext) == 0;
}

void os_dirwalk_size_text(long bytes, char *out, size_t max)
{
    if (out == NULL || max == 0) return;
    if (bytes < 1024)                 snprintf(out, max, "%ld B", bytes);
    else if (bytes < 1024 * 1024)     snprintf(out, max, "%.1f KB", bytes / 1024.0);
    else                              snprintf(out, max, "%.1f MB", bytes / (1024.0 * 1024.0));
}
