#include "os_storage.h"
#include "svc_tiles.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "board.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "svc_net.h"

#define TAG        "tiles"
#define MAPS_ROOT  "/sdcard/maps"
#define QUEUE_MAX  64
#define CHUNK      2048
#define TILE_MAX   (512 * 1024)
#define POLITE_MS  250        /* between requests: be a good citizen */

typedef struct { int z, x, y; } job_t;

static job_t             s_queue[QUEUE_MAX];
static int               s_head, s_tail, s_len;
static SemaphoreHandle_t s_lock;
static TaskHandle_t      s_task;
static tiles_stats_t     s_stats;
static volatile uint32_t s_generation;

static bool s_enabled = true;
static char s_url[TILES_URL_MAX] = TILES_DEFAULT_URL;
static char s_key[TILES_KEY_MAX];
static char s_source[TILES_SRC_MAX] = TILES_DEFAULT_SOURCE;
static uint8_t s_buf[CHUNK];

static void lock(void)   { if (s_lock) xSemaphoreTake(s_lock, portMAX_DELAY); }
static void unlock(void) { if (s_lock) xSemaphoreGive(s_lock); }

/* --- preferences --- */

static void save(void)
{
    nvs_handle_t h;
    if (nvs_open("tiles", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_i32(h, "defaults", 1);
        nvs_set_i32(h, "en", s_enabled ? 1 : 0);
        nvs_set_str(h, "url", s_url);
        nvs_set_str(h, "key", s_key);
        nvs_set_str(h, "src", s_source);
        nvs_commit(h);
        nvs_close(h);
    }
}

static void load(void)
{
    nvs_handle_t h;
    int32_t defaults_version = 0;
    bool configured_url = false;
    if (nvs_open("tiles", NVS_READONLY, &h) == ESP_OK) {
        int32_t v = 0;
        if (nvs_get_i32(h, "en", &v) == ESP_OK) s_enabled = v != 0;
        size_t n = sizeof(s_url);
        configured_url = nvs_get_str(h, "url", s_url, &n) == ESP_OK && s_url[0];
        n = sizeof(s_key);
        nvs_get_str(h, "key", s_key, &n);
        n = sizeof(s_source);
        nvs_get_str(h, "src", s_source, &n);
        nvs_get_i32(h, "defaults", &defaults_version);
        nvs_close(h);
    }
    /* Upgrade the former unconfigured/off default once. Preserve configured
     * providers and their download preference, and later intentional blanks. */
    if (defaults_version < 1) {
        if (!configured_url) {
            strlcpy(s_url, TILES_DEFAULT_URL, sizeof s_url);
            s_enabled = true;
        }
        save();
    }
}

bool svc_tiles_enabled(void) { return s_enabled; }
void svc_tiles_set_enabled(bool on) { s_enabled = on; save(); }
const char *svc_tiles_url(void) { return s_url; }
const char *svc_tiles_apikey(void) { return s_key; }
const char *svc_tiles_source(void) { return s_source; }

void svc_tiles_set_url(const char *tmpl)
{
    strlcpy(s_url, tmpl ? tmpl : "", sizeof(s_url));
    save();
}
void svc_tiles_set_apikey(const char *key)
{
    strlcpy(s_key, key ? key : "", sizeof(s_key));
    save();
}
void svc_tiles_set_source(const char *name)
{
    if (name && *name) { strlcpy(s_source, name, sizeof(s_source)); save(); }
}

bool svc_tiles_online(void)
{
    if (!s_enabled || s_url[0] == '\0') return false;
    if (!board_sd_mounted()) return false;      /* nowhere to cache it */
    net_status_t st;
    svc_net_get(&st);
    return st.connected;
}

/* --- queue --- */

static bool tile_on_card(int z, int x, int y)
{
    char p[320];
    struct stat st;
    snprintf(p, sizeof(p), "%s/%s/%d/%d/%d.jpg", MAPS_ROOT, s_source, z, x, y);
    if (stat(p, &st) == 0 && st.st_size > 0) return true;
    /* A PNG the user put there themselves counts as having the tile. Maps will
     * draw it (in software, slowly), and re-fetching ground someone already
     * covers is exactly the kind of traffic the download policy exists to
     * avoid — better a slow tile than a redundant download. */
    snprintf(p, sizeof(p), "%s/%s/%d/%d/%d.png", MAPS_ROOT, s_source, z, x, y);
    return stat(p, &st) == 0 && st.st_size > 0;
}

static bool queued(int z, int x, int y)
{
    for (int i = 0; i < s_len; i++) {
        const job_t *j = &s_queue[(s_head + i) % QUEUE_MAX];
        if (j->z == z && j->x == x && j->y == y) return true;
    }
    return false;
}

void svc_tiles_request(int z, int x, int y)
{
    if (!svc_tiles_online()) return;
    if (tile_on_card(z, x, y)) return;

    lock();
    if (s_len < QUEUE_MAX && !queued(z, x, y)) {
        s_queue[s_tail] = (job_t){z, x, y};
        s_tail = (s_tail + 1) % QUEUE_MAX;
        s_len++;
        s_stats.pending = s_len;
    }
    unlock();
}

int svc_tiles_prefetch(int z, int x0, int y0, int x1, int y1)
{
    int n = 0;
    for (int x = x0; x <= x1; x++) {
        for (int y = y0; y <= y1; y++) {
            int before = s_len;
            svc_tiles_request(z, x, y);
            if (s_len != before) n++;
        }
    }
    return n;
}

int svc_tiles_retain_zoom(int z_lo, int z_hi)
{
    if (z_lo > z_hi) return 0;
    lock();
    /* Compacted in place: walk the ring, keep what is wanted, and rewrite the
     * queue from the head. Cheaper and simpler than shuffling on each removal,
     * and the order of what survives is preserved. */
    job_t keep[QUEUE_MAX];
    int n = 0;
    for (int i = 0; i < s_len; i++) {
        const job_t *j = &s_queue[(s_head + i) % QUEUE_MAX];
        if (j->z >= z_lo && j->z <= z_hi) keep[n++] = *j;
    }
    int dropped = s_len - n;
    for (int i = 0; i < n; i++) s_queue[i] = keep[i];
    s_head = 0;
    s_tail = n % QUEUE_MAX;
    s_len = n;
    s_stats.pending = s_len;
    unlock();
    return dropped;
}

/* --- fetching --- */


/* Substitute {z} {x} {y} {apikey} into the template. */
static void build_url(const job_t *j, char *out, size_t cap)
{
    size_t o = 0;
    for (size_t i = 0; s_url[i] && o + 1 < cap; ) {
        if (s_url[i] == '{') {
            const char *end = strchr(&s_url[i], '}');
            if (end) {
                size_t nlen = (size_t)(end - &s_url[i]) - 1;
                char name[12] = {0};
                if (nlen < sizeof(name)) memcpy(name, &s_url[i + 1], nlen);
                char val[TILES_KEY_MAX];
                if (!strcmp(name, "z"))      snprintf(val, sizeof(val), "%d", j->z);
                else if (!strcmp(name, "x")) snprintf(val, sizeof(val), "%d", j->x);
                else if (!strcmp(name, "y")) snprintf(val, sizeof(val), "%d", j->y);
                else if (!strcmp(name, "apikey")) strlcpy(val, s_key, sizeof(val));
                else val[0] = '\0';
                for (size_t k = 0; val[k] && o + 1 < cap; k++) out[o++] = val[k];
                i = (size_t)(end - s_url) + 1;
                continue;
            }
        }
        out[o++] = s_url[i++];
    }
    out[o] = '\0';
}

static bool fetch(const job_t *j)
{
    char url[TILES_URL_MAX + TILES_KEY_MAX + 32];
    build_url(j, url, sizeof(url));
    if (!url[0]) return false;

    esp_http_client_config_t cfg = {
        .url = url,
        .timeout_ms = 15000,
        .crt_bundle_attach = esp_crt_bundle_attach,
        /* Tile policies require an identifying agent; anonymous bulk clients
         * are exactly what gets blocked. */
        .user_agent = "Aether/1.0 (+https://github.com/; embedded map client)",
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) return false;

    bool ok = false;
    char path[320], tmp[336];
    snprintf(path, sizeof(path), "%s/%s/%d/%d/%d.jpg", MAPS_ROOT, s_source, j->z, j->x, j->y);
    snprintf(tmp, sizeof(tmp), "%s.part", path);

    if (esp_http_client_open(c, 0) == ESP_OK) {
        esp_http_client_fetch_headers(c);
        int status = esp_http_client_get_status_code(c);
        if (status == 200) {
            os_storage_ensure(path);
            FILE *f = fopen(tmp, "wb");
            if (f) {
                int total = 0;
                bool checked = false, is_jpeg = false;
                int n;
                while ((n = esp_http_client_read(c, (char *)s_buf, sizeof(s_buf))) > 0) {
                    if (!checked) {
                        /* The renderer decodes JPEG in hardware; a PNG here
                         * would be silently undecodable, so reject it loudly
                         * rather than cache a tile that never draws. */
                        is_jpeg = (n >= 2 && s_buf[0] == 0xFF && s_buf[1] == 0xD8);
                        checked = true;
                        if (!is_jpeg) break;
                    }
                    if (fwrite(s_buf, 1, (size_t)n, f) != (size_t)n) break;
                    total += n;
                    if (total > TILE_MAX) break;
                }
                fclose(f);
                if (is_jpeg && total > 0 && total <= TILE_MAX) {
                    remove(path);
                    ok = (rename(tmp, path) == 0);   /* publish atomically */
                } else {
                    remove(tmp);
                    if (checked && !is_jpeg) s_stats.rejected++;
                }
            }
        } else {
            ESP_LOGW(TAG, "tile %d/%d/%d -> HTTP %d", j->z, j->x, j->y, status);
        }
        esp_http_client_close(c);
    }
    esp_http_client_cleanup(c);
    return ok;
}

static void worker(void *arg)
{
    (void)arg;
    for (;;) {
        job_t j;
        bool have = false;

        lock();
        if (s_len > 0) {
            j = s_queue[s_head];
            s_head = (s_head + 1) % QUEUE_MAX;
            s_len--;
            s_stats.pending = s_len;
            have = true;
        }
        unlock();

        if (!have) { vTaskDelay(pdMS_TO_TICKS(500)); continue; }
        if (!svc_tiles_online()) { vTaskDelay(pdMS_TO_TICKS(1000)); continue; }

        if (fetch(&j)) { s_stats.done++; s_generation++; }
        else            s_stats.failed++;

        vTaskDelay(pdMS_TO_TICKS(POLITE_MS));
    }
}

void svc_tiles_init(void)
{
    if (s_task) return;
    load();
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    xTaskCreatePinnedToCore(worker, "tiles", 6144, NULL, 2, &s_task, 1);
}

void svc_tiles_stats(tiles_stats_t *out)
{
    if (!out) return;
    lock();
    *out = s_stats;
    out->pending = s_len;
    unlock();
}

uint32_t svc_tiles_generation(void) { return s_generation; }
