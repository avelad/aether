/* os_store for the simulator: the same API over a host directory.
 *
 * The device mounts LittleFS on its `storage` partition. There is no flash
 * here, so /store is redirected to sim/store/ by the same shim that redirects
 * /sdcard — which means the atomic write-then-rename below is the real one,
 * exercised on real files, and the services above cannot tell the difference.
 *
 * What this does NOT reproduce is the property the partition was chosen for:
 * power-fail safety. A host filesystem will not lose power mid-write, so
 * "survives a power cut" stays a hardware claim. See docs/SIMULATOR.md.
 */
#include "os_store.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

static bool s_ready;

void os_store_init(void)
{
    if (s_ready) return;
    /* mkdir goes through the path shim, so this lands in sim/store/. */
    mkdir(OS_STORE_ROOT, 0755);
    struct stat st;
    s_ready = (stat(OS_STORE_ROOT, &st) == 0);
    printf("I sim: /store -> sim/store (%s)\n", s_ready ? "ready" : "FAILED");
}

bool os_store_ready(void) { return s_ready; }

void os_store_usage(size_t *total, size_t *used)
{
    if (total) *total = 5U * 1024 * 1024;   /* the partition's rough size */
    if (used) *used = 0;
}

bool os_store_write(const char *path, const void *data, size_t len)
{
    if (!s_ready || !path || (!data && len)) return false;
    char tmp[256];
    if (snprintf(tmp, sizeof(tmp), "%s.tmp", path) >= (int)sizeof(tmp)) return false;

    FILE *f = fopen(tmp, "wb");
    if (!f) return false;
    bool ok = (len == 0) || (fwrite(data, 1, len, f) == len);
    if (fflush(f) != 0) ok = false;
    fclose(f);
    if (!ok) { remove(tmp); return false; }
    /* Straight over the top, for the reason the device version gives: removing
     * the target first leaves a window with no file at all under the name the
     * reader wants. */
    if (rename(tmp, path) != 0) { remove(tmp); return false; }
    return true;
}

bool os_store_remove(const char *path)
{
    if (!s_ready || !path) return false;
    if (remove(path) == 0) return true;
    struct stat st;
    return stat(path, &st) != 0;
}

int os_store_read(const char *path, void *out, size_t max)
{
    if (!s_ready || !path || !out) return -1;
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    struct stat st;
    if (stat(path, &st) != 0 || st.st_size < 0 || (size_t)st.st_size > max) {
        fclose(f);
        return -1;
    }
    size_t got = fread(out, 1, (size_t)st.st_size, f);
    fclose(f);
    return (got == (size_t)st.st_size) ? (int)got : -1;
}
