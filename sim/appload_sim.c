/*
 * os_appload's loader backend for the simulator: the app is a host shared
 * object, app.so, built from the same source with the SDK's redirect header
 * force-included (tools/apps/gen-api-table.py --redirect), so its malloc and
 * lv_timer_create reach the same tracking wrappers as on the device.
 *
 * Each load opens a fresh copy of the file: dlopen() hands back the library
 * already loaded for a path, statics and all, where the device always starts
 * an app from scratch. Nothing is ever dlclose()d -- app tasks are threads
 * here and cannot be stopped from outside (appload_track.c), so their code
 * stays mapped; a simulator session leaks one small mapping per open.
 */
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "appload_private.h"
#include "sdpath.h"

const char APPLOAD_BINARY[] = "app.so";

/* "...symbol not found in flat namespace '_name'" (macOS) or
 * "...undefined symbol: name" (glibc): the name, without the leading '_'. */
static bool missing_name(const char *err, char *out, size_t cap)
{
    const char *p = strstr(err, "flat namespace '");
    if (p) {
        p += strlen("flat namespace '");
        if (*p == '_') {
            p++;
        }
        const char *e = strchr(p, '\'');
        if (e) {
            snprintf(out, cap, "%.*s", (int)(e - p), p);
            return true;
        }
    }
    p = strstr(err, "undefined symbol: ");
    if (p) {
        snprintf(out, cap, "%s", p + strlen("undefined symbol: "));
        out[strcspn(out, " ,\n")] = '\0';
        return true;
    }
    return false;
}

appload_err_t appload_backend_load(const char *path, uint32_t offset, uint32_t size, const aether_app_t **out,
    char *missing, size_t cap)
{
    *out = NULL;
    FILE *in = fopen(path, "rb"); /* sdpath.h maps /sdcard */
    if (!in || fseek(in, (long)offset, SEEK_SET) != 0) {
        if (in) {
            fclose(in);
        }
        return APPLOAD_E_BROKEN;
    }
    char copy[] = "/tmp/aether-app-XXXXXX";
    const int fd = mkstemp(copy);
    FILE *o = fd >= 0 ? fdopen(fd, "wb") : NULL;
    char buf[8192];
    size_t n;
    size_t left = size ? size : SIZE_MAX;
    while (o && left && (n = fread(buf, 1, left < sizeof buf ? left : sizeof buf, in)) > 0) {
        fwrite(buf, 1, n, o);
        left -= n;
    }
    fclose(in);
    if (!o) {
        return APPLOAD_E_MEMORY;
    }
    fclose(o);
    void *h = dlopen(copy, RTLD_NOW | RTLD_LOCAL);
    unlink(copy);
    if (!h) {
        const char *err = dlerror();
        fprintf(stderr, "W appload: %s\n", err ? err : "dlopen failed");
        return err && missing_name(err, missing, cap) ? APPLOAD_E_MISSING : APPLOAD_E_BROKEN;
    }
    int (*entry)(int, char **) = (int (*)(int, char **))dlsym(h, "aether_app_entry");
    const aether_app_t *desc = NULL;
    char *argv[1] = {(char *)&desc};
    if (!entry || entry(1, argv) != 0 || !desc) {
        return APPLOAD_E_BROKEN;
    }
    *out = desc;
    return APPLOAD_OK;
}

void appload_backend_unload(void)
{
}

/* esp_random, for apps: the shim inlines it everywhere else (esp_random.h),
 * so the executable has no symbol for an app's import to resolve to. */
uint32_t esp_random(void)
{
    uint32_t v;
    arc4random_buf(&v, sizeof v);
    return v;
}
