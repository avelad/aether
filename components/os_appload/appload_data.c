/*
 * The files under an app's data directory (os_appdata.h): name checks and the
 * atomic whole-file replace. Pure POSIX, with no idea which app is running --
 * os_appload.c supplies the directory -- so host tests run it against a real
 * temporary directory.
 *
 * THE REPLACE, ON A FILESYSTEM WHOSE RENAME REFUSES AN EXISTING TARGET.
 * FatFs's f_rename returns FR_EXIST when the destination is there, so
 * "write <f>.tmp, rename it over <f>" fails on the card. The old file is moved
 * aside first:
 *
 *   1. write <f>.tmp, flush, fsync, close
 *   2. if <f> exists: remove <f>.bak, rename <f> -> <f>.bak
 *   3. rename <f>.tmp -> <f>
 *   4. remove <f>.bak
 *
 * A cut after any step leaves a state appload_data_read_file() resolves:
 * during 1, <f> is the old file (the partial .tmp is ignored); after 2,
 * only <f>.bak and <f>.tmp exist, and the read takes <f>.bak, the old file;
 * after 3, <f> is the new file. The next write tidies whatever was left.
 */
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "appload_data.h"
#include "os_storage.h"

#define SUFFIX_MAX sizeof ".tmp"

static bool ends_with(const char *s, size_t n, const char *suffix)
{
    const size_t k = strlen(suffix);
    return n >= k && memcmp(s + n - k, suffix, k) == 0;
}

bool appload_data_name_ok(const char *name)
{
    if (!name) {
        return false;
    }
    const size_t n = strlen(name);
    if (n == 0 || n >= APPLOAD_DATA_NAME_MAX) {
        return false;
    }
    int slashes = 0;
    for (size_t i = 0; i < n; i++) {
        const char c = name[i];
        if (c == '/') {
            /* One level of subdirectory, and neither part empty. */
            if (++slashes > 1 || i == 0 || i == n - 1) {
                return false;
            }
            continue;
        }
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-')) {
            return false;
        }
        /* No hidden part, which also rules out "." and "..". */
        if (c == '.' && (i == 0 || name[i - 1] == '/')) {
            return false;
        }
    }
    return !strstr(name, "..") && !ends_with(name, n, ".tmp") && !ends_with(name, n, ".bak");
}

int appload_data_join(const char *dir, const char *name, char *out, size_t cap)
{
    if (!dir || !out || cap == 0 || !appload_data_name_ok(name)) {
        return -1;
    }
    const int n = snprintf(out, cap, "%s/%s", dir, name);
    /* Room for the ".tmp" and ".bak" beside it, so the write never truncates. */
    if (n < 0 || (size_t)n + SUFFIX_MAX > cap) {
        out[0] = '\0';
        return -1;
    }
    return n;
}

static bool exists(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0;
}

bool appload_data_write_file(const char *path, const void *data, size_t len)
{
    if (!path || (!data && len)) {
        return false;
    }
    char tmp[APPLOAD_DATA_PATH_MAX];
    char bak[APPLOAD_DATA_PATH_MAX];
    if ((size_t)snprintf(tmp, sizeof tmp, "%s.tmp", path) >= sizeof tmp ||
        (size_t)snprintf(bak, sizeof bak, "%s.bak", path) >= sizeof bak) {
        return false;
    }
    if (!os_storage_ensure_parent(path)) {
        return false;
    }

    FILE *f = fopen(tmp, "wb");
    if (!f) {
        return false;
    }
    bool ok = len == 0 || fwrite(data, 1, len, f) == len;
    ok = fflush(f) == 0 && ok;
    ok = fsync(fileno(f)) == 0 && ok;
    ok = fclose(f) == 0 && ok;
    if (!ok) {
        remove(tmp);
        return false;
    }

    /* Step 2. Without <f>, a .bak is the last good copy: keep it until the
     * new file is in place. */
    if (exists(path)) {
        remove(bak);
        if (rename(path, bak) != 0) {
            remove(tmp);
            return false;
        }
    }
    if (rename(tmp, path) != 0) {
        /* Put the old one back, so a read finds it under its own name. */
        if (!exists(path)) {
            rename(bak, path);
        }
        remove(tmp);
        return false;
    }
    remove(bak);
    return true;
}

static int read_whole(const char *path, void *out, size_t max)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        return -1;
    }
    struct stat st;
    int n = -1;
    if (fstat(fileno(f), &st) == 0 && st.st_size >= 0 && (size_t)st.st_size <= max && st.st_size <= 0x7fffffff) {
        const size_t want = (size_t)st.st_size;
        if (want == 0 || (out && fread(out, 1, want, f) == want)) {
            n = (int)want;
        }
    }
    fclose(f);
    return n;
}

int appload_data_read_file(const char *path, void *out, size_t max)
{
    if (!path) {
        return -1;
    }
    if (exists(path)) {
        return read_whole(path, out, max);
    }
    char bak[APPLOAD_DATA_PATH_MAX];
    if ((size_t)snprintf(bak, sizeof bak, "%s.bak", path) >= sizeof bak) {
        return -1;
    }
    return read_whole(bak, out, max);
}

bool appload_data_remove_file(const char *path)
{
    if (!path) {
        return false;
    }
    char side[APPLOAD_DATA_PATH_MAX];
    static const char *const SIDES[] = {".tmp", ".bak"};
    for (size_t i = 0; i < sizeof SIDES / sizeof *SIDES; i++) {
        if ((size_t)snprintf(side, sizeof side, "%s%s", path, SIDES[i]) < sizeof side) {
            remove(side);
        }
    }
    remove(path);
    return !exists(path);
}

/* Depth-first, bounded: an app's tree is its names (one level) plus whatever
 * someone copied in with Files, and a loop through a corrupted directory must
 * not run the stack out. */
static bool remove_tree(const char *dir, int depth)
{
    if (depth > 8) {
        return false;
    }
    DIR *d = opendir(dir);
    if (!d) {
        return !exists(dir);
    }
    bool ok = true;
    char path[APPLOAD_DATA_PATH_MAX];
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) {
            continue;
        }
        if ((size_t)snprintf(path, sizeof path, "%s/%s", dir, e->d_name) >= sizeof path) {
            ok = false;
            continue;
        }
        struct stat st;
        if (stat(path, &st) == 0 && S_ISDIR(st.st_mode)) {
            ok = remove_tree(path, depth + 1) && ok;
        } else if (remove(path) != 0) {
            ok = false;
        }
    }
    closedir(d);
    return rmdir(dir) == 0 && ok;
}

bool appload_data_remove_tree(const char *dir)
{
    return dir && dir[0] && remove_tree(dir, 0);
}

bool appload_data_dir(const char *id, char *out, size_t cap)
{
    if (!id || !id[0] || strchr(id, '/') || strchr(id, '.') || !out) {
        return false;
    }
    const int n = snprintf(out, cap, "%s/%s", OS_APPDATA_DIR, id);
    return n > 0 && (size_t)n < cap;
}
