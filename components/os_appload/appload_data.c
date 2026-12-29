/*
 * The files under an app's data directory (os_appdata.h): name checks, and
 * whole files replaced through os_save.h, whose .tmp and .bak no name may
 * carry. Pure POSIX, with no idea which app is running -- os_appload.c supplies
 * the directory -- so host tests run it against a real temporary directory.
 */
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "appload_data.h"
#include "os_save.h"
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
    return os_storage_ensure_parent(path) && os_save_file(path, data, len);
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
    return os_save_remove(path);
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
