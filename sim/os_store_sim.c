/* os_store for the simulator: the same API over a host directory.
 *
 * The device mounts LittleFS on its `storage` partition. There is no flash
 * here, so /store is redirected to sim/store/ by the same shim that redirects
 * /sdcard — which means the atomic write-then-rename below is the real one,
 * exercised on real files, and the services above cannot tell the difference.
 *
 * What this does NOT reproduce is the property the partition was chosen for:
 * power-fail safety. A host filesystem will not lose power mid-write, so
 * "survives a power cut" stays a hardware claim. See sim/README.md.
 */
#include "os_store.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static bool s_ready;
/* As on the device: the last write ran out of space. */
static bool s_no_space;

void os_store_init(void)
{
    if (s_ready) {
        return;
    }
    /* mkdir goes through the path shim, so this lands in sim/store/. */
    mkdir(OS_STORE_ROOT, 0755);
    struct stat st;
    s_ready = (stat(OS_STORE_ROOT, &st) == 0);
    printf("I sim: /store -> sim/store (%s)\n", s_ready ? "ready" : "FAILED");
}

bool os_store_ready(void)
{
    return s_ready;
}

void os_store_usage(size_t *total, size_t *used)
{
    /* Really walked, not reported as zero. A "nearly full" warning that can
     * never be true here is a warning nobody can check before it ships, and
     * this is the only place it can be checked at all. AETHER_SIM_STORE_TOTAL
     * shrinks the pretend partition so the path can be reached on purpose. */
    if (total) {
        const char *env = getenv("AETHER_SIM_STORE_TOTAL");
        *total = env ? (size_t)strtoul(env, NULL, 10) : 832U * 1024;
    }
    if (!used) {
        return;
    }
    *used = 0;
    DIR *d = opendir(OS_STORE_ROOT);
    if (!d) {
        return;
    }
    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.') {
            continue;
        }
        char p[512];
        snprintf(p, sizeof p, "%s/%s", OS_STORE_ROOT, e->d_name);
        struct stat st;
        if (stat(p, &st) == 0 && S_ISREG(st.st_mode)) {
            *used += (size_t)st.st_size;
        }
    }
    closedir(d);
}

bool os_store_write(const char *path, const void *data, size_t len)
{
    if (!s_ready || !path || (!data && len)) {
        return false;
    }
    char tmp[256];
    if (snprintf(tmp, sizeof(tmp), "%s.tmp", path) >= (int)sizeof(tmp)) {
        return false;
    }

    FILE *f = fopen(tmp, "wb");
    if (!f) {
        return false;
    }
    bool ok = (len == 0) || (fwrite(data, 1, len, f) == len);
    if (fflush(f) != 0) {
        ok = false;
    }
    int err = ok ? 0 : errno;
    /* LittleFS commits the file on close: a close that fails leaves a temp
     * file that must not be renamed over the good one. */
    if (fclose(f) != 0 && ok) {
        ok = false;
        err = errno;
    }
    s_no_space = !ok && err == ENOSPC;
    if (!ok) {
        remove(tmp);
        return false;
    }
    /* Straight over the top, for the reason the device version gives: removing
     * the target first leaves a window with no file at all under the name the
     * reader wants. */
    if (rename(tmp, path) != 0) {
        s_no_space = errno == ENOSPC;
        remove(tmp);
        return false;
    }
    return true;
}

size_t os_store_free(void)
{
    size_t total = 0, used = 0;
    os_store_usage(&total, &used);
    return total > used ? total - used : 0;
}

bool os_store_low(void)
{
    size_t total = 0, used = 0;
    os_store_usage(&total, &used);
    if (!total) {
        return false;
    }
    return s_no_space || (total - used) < total / 10;
}

bool os_store_remove(const char *path)
{
    if (!s_ready || !path) {
        return false;
    }
    if (remove(path) == 0) {
        return true;
    }
    struct stat st;
    return stat(path, &st) != 0;
}

int os_store_read(const char *path, void *out, size_t max)
{
    if (!s_ready || !path || !out) {
        return -1;
    }
    FILE *f = fopen(path, "rb");
    if (!f) {
        return -1;
    }
    struct stat st;
    if (stat(path, &st) != 0 || st.st_size < 0 || (size_t)st.st_size > max) {
        fclose(f);
        return -1;
    }
    size_t got = fread(out, 1, (size_t)st.st_size, f);
    fclose(f);
    return (got == (size_t)st.st_size) ? (int)got : -1;
}
