/*
 * The device's loader backend: elf_loader, streaming app.elf from the card.
 *
 * Every import resolves through the export table generated from
 * sdk/api_symbols.csv and nothing else -- elf_loader's own libc and ESP-IDF
 * tables are switched off (sdkconfig.defaults) -- so an app can call only what
 * the API promises, and an app that wants more fails to load with the name.
 *
 * Runs on the LVGL task: elf_loader's cache flush disables the caches, so the
 * loading task's stack must be in internal RAM, which LVGL's is (os_ui.c).
 */
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "esp_elf.h"
#include "esp_log.h"
#include "private/elf_symbol.h"

#include "appload_private.h"

static const char *TAG = "appload";

const char APPLOAD_BINARY[] = "app.elf";

static esp_elf_t s_elf;
static bool s_loaded;
static char s_missing[48];

static uintptr_t resolve(const char *name)
{
    const void *addr = appload_api_find(name);
    if (!addr && !s_missing[0]) {
        strlcpy(s_missing, name, sizeof s_missing);
    }
    return (uintptr_t)addr;
}

typedef struct {
    FILE *f;
    size_t base; /* where the ELF starts in the file: a package entry's offset */
    size_t size;
} file_src_t;

static size_t src_size(void *ctx)
{
    return ((file_src_t *)ctx)->size;
}

static int src_read(void *ctx, size_t off, void *buf, size_t len)
{
    file_src_t *s = ctx;
    if (off > s->size || len > s->size - off || fseek(s->f, (long)s->base + (long)off, SEEK_SET) != 0 ||
        fread(buf, 1, len, s->f) != len) {
        return -EIO;
    }
    return 0;
}

static void src_close(void *ctx)
{
    file_src_t *s = ctx;
    fclose(s->f);
    s->f = NULL;
}

appload_err_t appload_backend_load(const char *path, uint32_t offset, uint32_t size, const aether_app_t **out,
    char *missing, size_t cap)
{
    *out = NULL;
    if (s_loaded) {
        appload_backend_unload();
    }
    const char *dir = path; /* for the log */
    file_src_t fs = {.f = fopen(path, "rb"), .base = offset};
    if (!fs.f) {
        return APPLOAD_E_BROKEN;
    }
    /* The card is slow to seek: a large buffer makes the loader's many small
     * reads of headers and relocations cheap. */
    setvbuf(fs.f, NULL, _IOFBF, 4096);
    if (fseek(fs.f, 0, SEEK_END) != 0) {
        fclose(fs.f);
        return APPLOAD_E_BROKEN;
    }
    const long total = ftell(fs.f);
    if (total <= 0 || (size_t)total < (size_t)offset + size) {
        fclose(fs.f);
        return APPLOAD_E_BROKEN;
    }
    fs.size = size ? size : (size_t)total - offset;
    const elf_source_t src = {.size = src_size, .read = src_read, .close = src_close, .ctx = &fs};

    elf_set_symbol_resolver(resolve);
    s_missing[0] = '\0';
    if (esp_elf_init(&s_elf) != 0) {
        src_close(&fs);
        return APPLOAD_E_MEMORY;
    }
    const int64_t t0 = esp_log_timestamp();
    const int ret = esp_elf_relocate_source(&s_elf, &src); /* closes the file */
    if (ret != 0) {
        esp_elf_deinit(&s_elf);
        if (s_missing[0]) {
            strlcpy(missing, s_missing, cap);
            ESP_LOGW(TAG, "%s imports %s, which API %u.%u does not have", dir, s_missing,
                appload_api_version >> 16, appload_api_version & 0xffff);
            return APPLOAD_E_MISSING;
        }
        ESP_LOGW(TAG, "%s: relocation failed (%d)", dir, ret);
        return ret == -ENOMEM ? APPLOAD_E_MEMORY : APPLOAD_E_BROKEN;
    }
    s_loaded = true;
    const aether_app_t *desc = NULL;
    char *argv[1] = {(char *)&desc};
    if (esp_elf_request(&s_elf, 0, 1, argv) != 0 || !desc) {
        appload_backend_unload();
        return APPLOAD_E_BROKEN;
    }
    ESP_LOGI(TAG, "%s loaded at %p in %lu ms", dir, (void *)esp_elf_runtime_base(&s_elf),
        (unsigned long)(esp_log_timestamp() - t0));
    *out = desc;
    return APPLOAD_OK;
}

void appload_backend_unload(void)
{
    if (s_loaded) {
        esp_elf_deinit(&s_elf);
        s_loaded = false;
    }
}
