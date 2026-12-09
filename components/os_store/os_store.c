#include "os_store.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "esp_err.h"
#include "esp_littlefs.h"
#include "esp_log.h"

static const char *TAG = "os_store";
static bool s_ready;
/* The last write ran out of space. A write larger than the free space fails
 * long before the partition is "nearly full", and the caller's message must
 * still say why. */
static bool s_no_space;

void os_store_init(void)
{
    if (s_ready) {
        return;
    }

    esp_vfs_littlefs_conf_t conf = {
        .base_path = OS_STORE_ROOT,
        .partition_label = "storage",
        /* First boot has no image, and a corrupt one is worth losing: the only
         * thing in here is OS state we can rebuild by asking again. Refusing to
         * mount would take the alarms app down with it for no gain. */
        .format_if_mount_failed = true,
        .dont_mount = false,
    };

    esp_err_t err = esp_vfs_littlefs_register(&conf);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "mount failed: %s — persistence is off this boot", esp_err_to_name(err));
        return;
    }

    size_t total = 0;
    size_t used = 0;
    if (esp_littlefs_info(conf.partition_label, &total, &used) == ESP_OK) {
        ESP_LOGI(TAG, "mounted at %s: %u KB used of %u KB", OS_STORE_ROOT, (unsigned)(used / 1024),
            (unsigned)(total / 1024));
    }
    s_ready = true;
}

bool os_store_ready(void)
{
    return s_ready;
}

void os_store_usage(size_t *total, size_t *used)
{
    if (total) {
        *total = 0;
    }
    if (used) {
        *used = 0;
    }
    if (!s_ready) {
        return;
    }
    size_t t = 0;
    size_t u = 0;
    if (esp_littlefs_info("storage", &t, &u) != ESP_OK) {
        return;
    }
    if (total) {
        *total = t;
    }
    if (used) {
        *used = u;
    }
}

bool os_store_write(const char *path, const void *data, size_t len)
{
    if (!s_ready || !path || (!data && len)) {
        return false;
    }

    /* Write beside the target, then rename over it. LittleFS makes the rename
     * atomic, so a power cut during this leaves the previous contents intact
     * rather than a truncated file — which for an alarm store is the difference
     * between "yesterday's alarms" and "no alarms". */
    char tmp[128];
    if (snprintf(tmp, sizeof(tmp), "%s.tmp", path) >= (int)sizeof(tmp)) {
        return false;
    }

    FILE *f = fopen(tmp, "wb");
    if (!f) {
        ESP_LOGE(TAG, "cannot open %s for writing", tmp);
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
    /* Straight over the top. Removing the target first would open a window in
     * which NEITHER file exists under the name the reader looks for, which is
     * the very failure the temp-and-rename dance is here to prevent — a power
     * cut in that gap loses the whole file. LittleFS's rename replaces
     * atomically, as POSIX's does, and this partition is only ever LittleFS.
     * (FatFs is the one that will not clobber, and the card is not this.) */
    if (rename(tmp, path) != 0) {
        s_no_space = errno == ENOSPC;
        ESP_LOGE(TAG, "cannot publish %s", path);
        remove(tmp);
        return false;
    }
    return true;
}

size_t os_store_free(void)
{
    size_t total = 0;
    size_t used = 0;
    os_store_usage(&total, &used);
    return total > used ? total - used : 0;
}

bool os_store_low(void)
{
    size_t total = 0;
    size_t used = 0;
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
    return stat(path, &st) != 0;      /* already absent is the wanted state */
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
