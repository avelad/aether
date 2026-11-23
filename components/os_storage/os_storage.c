#include "os_storage.h"

#include "esp_timer.h"

#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

bool os_storage_ensure(const char *dir)
{
    if (dir == NULL || dir[0] == '\0') {
        return false;
    }

    struct stat st;
    if (stat(dir, &st) == 0) {
        return S_ISDIR(st.st_mode);
    }

    /* Walk the path creating each level. A copy, because the separators are
     * temporarily overwritten and the caller's string is very often a literal
     * in read-only memory — writing to that is a crash, not a bug you find
     * later. */
    char tmp[256];
    const size_t n = strlen(dir);
    if (n == 0 || n >= sizeof tmp) {
        return false;
    }
    memcpy(tmp, dir, n + 1);

    /* A trailing slash would make the last mkdir() target an empty name. */
    size_t end = n;
    while (end > 1 && tmp[end - 1] == '/') {
        tmp[--end] = '\0';
    }

    for (char *p = tmp + 1; *p; p++) {
        if (*p != '/') {
            continue;
        }
        *p = '\0';
        /* Ignoring the result: it fails when the level already exists, which is
         * the normal case. The final stat is what actually decides. */
        mkdir(tmp, 0777);
        *p = '/';
    }
    mkdir(tmp, 0777);

    return stat(tmp, &st) == 0 && S_ISDIR(st.st_mode);
}

bool os_storage_ensure_parent(const char *file_path)
{
    if (file_path == NULL) {
        return false;
    }
    const char *slash = strrchr(file_path, '/');
    /* No slash means a bare filename with no directory to make, and a leading
     * slash at position 0 means the root, which always exists. Both are "the
     * parent is there", not a failure. */
    if (slash == NULL || slash == file_path) {
        return true;
    }

    char dir[256];
    const size_t n = (size_t)(slash - file_path);
    if (n >= sizeof dir) {
        return false;
    }
    memcpy(dir, file_path, n);
    dir[n] = '\0';
    return os_storage_ensure(dir);
}

/* Shared body. `deadline_us` of 0 means no limit. Returns false when it gave
 * up, which propagates up through every level of the recursion. */
static bool dir_bytes_walk(const char *dir, int64_t deadline_us, size_t *total, int *files)
{
    DIR *d = opendir(dir);
    if (d == NULL) {
        return true;       /* absent or no card: nothing here */
    }

    bool complete = true;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (deadline_us != 0 && esp_timer_get_time() > deadline_us) {
            complete = false;
            break;
        }
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) {
            continue;
        }

        char path[512];
        const int n = snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
        if (n < 0 || (size_t)n >= sizeof path) {
            continue;   /* too deep to reach */
        }

        struct stat st;
        if (stat(path, &st) != 0) {
            continue;
        }
        if (S_ISDIR(st.st_mode)) {
            if (!dir_bytes_walk(path, deadline_us, total, files)) {
                complete = false;
                break;
            }
        } else {
            *total += (size_t)st.st_size;
            (*files)++;
        }
    }
    closedir(d);
    return complete;
}

size_t os_storage_dir_bytes_within(const char *dir, uint32_t budget_ms, int *files_out, bool *complete_out)
{
    if (files_out) {
        *files_out = 0;
    }
    if (complete_out) {
        *complete_out = true;
    }
    if (dir == NULL) {
        return 0;
    }

    size_t total = 0;
    int files = 0;
    const int64_t deadline = budget_ms ? esp_timer_get_time() + (int64_t)budget_ms * 1000 : 0;
    const bool complete = dir_bytes_walk(dir, deadline, &total, &files);
    if (files_out) {
        *files_out = files;
    }
    if (complete_out) {
        *complete_out = complete;
    }
    return total;
}

size_t os_storage_dir_bytes(const char *dir, int *files_out)
{
    if (files_out) {
        *files_out = 0;
    }
    if (dir == NULL) {
        return 0;
    }

    DIR *d = opendir(dir);
    if (d == NULL) {
        return 0;          /* absent or no card: nothing here */
    }

    size_t total = 0;
    int files = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) {
            continue;
        }

        char path[512];
        const int n = snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
        if (n < 0 || (size_t)n >= sizeof path) {
            continue;   /* too deep to reach */
        }

        struct stat st;
        if (stat(path, &st) != 0) {
            continue;
        }
        if (S_ISDIR(st.st_mode)) {
            int sub = 0;
            total += os_storage_dir_bytes(path, &sub);
            files += sub;
        } else {
            total += (size_t)st.st_size;
            files++;
        }
    }
    closedir(d);
    if (files_out) {
        *files_out = files;
    }
    return total;
}

void os_storage_format_bytes(size_t bytes, char *out, size_t cap)
{
    if (out == NULL || cap == 0) {
        return;
    }
    /* One decimal from a megabyte up, none below: "1,4 MB" is a useful number
     * and "18,3 kB" is noise. Integer arithmetic — the tenth is computed
     * separately rather than trusting a float to round a size that can be
     * several gigabytes. */
    if (bytes >= 1024u * 1024u) {
        const size_t unit = (bytes >= 1024u * 1024u * 1024u) ? 1024u * 1024u * 1024u : 1024u * 1024u;
        const char *suffix = (unit == 1024u * 1024u) ? "MB" : "GB";
        size_t whole = bytes / unit;
        /* Rounded to nearest, not truncated. Truncation always understates —
         * 2.7999 GB of tiles would read "2,7 GB", which is a tenth of a
         * gigabyte the person cannot account for. */
        size_t tenth = ((bytes % unit) * 10u + unit / 2u) / unit;
        /* And the carry that rounding creates: 1.97 GB rounds to ten tenths,
         * which must become 2,0 rather than "1,10". */
        if (tenth >= 10u) {
            whole++;
            tenth = 0;
        }
        snprintf(out, cap, "%zu,%zu %s", whole, tenth, suffix);
    } else if (bytes >= 1024u) {
        snprintf(out, cap, "%zu kB", bytes / 1024u);
    } else {
        snprintf(out, cap, "%zu B", bytes);
    }
}

bool os_storage_export_file(const char *dir, const char *stem, const char *ext, const void *data, size_t len,
    char *name_out, size_t cap)
{
    if (!dir || !stem || !ext || (!data && len) || !name_out || cap < 8) {
        return false;
    }
    struct stat st;
    if (stat(dir, &st) != 0 || !S_ISDIR(st.st_mode)) {
        return false;
    }

    char date[40] = "";   /* sized for GCC's worst case of each %d, not for real dates */
    time_t now = time(NULL);
    struct tm tm;
    if (localtime_r(&now, &tm) && tm.tm_year + 1900 >= 2024) {
        snprintf(date, sizeof date, "-%04d-%02d-%02d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday);
    }

    char name[128];
    char path[320];
    bool free_name = false;
    for (int k = 1; k < 100 && !free_name; k++) {
        if (k == 1) {
            snprintf(name, sizeof name, "%s%s.%s", stem, date, ext);
        } else {
            snprintf(name, sizeof name, "%s%s-%d.%s", stem, date, k, ext);
        }
        snprintf(path, sizeof path, "%s/%s", dir, name);
        free_name = stat(path, &st) != 0;
    }
    if (!free_name) {
        return false;
    }

    char tmp[330];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) {
        return false;
    }
    bool ok = fwrite(data, 1, len, f) == len;
    ok = (fclose(f) == 0) && ok;
    if (ok) {
        ok = rename(tmp, path) == 0;
    }
    if (!ok) {
        remove(tmp);
        return false;
    }
    snprintf(name_out, cap, "%s", name);
    return true;
}
