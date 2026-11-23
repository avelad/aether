#include "os_storage.h"
#include "svc_tiles.h"

#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "board.h"
#include "esp_attr.h"      /* EXT_RAM_BSS_ATTR: one read buffer per worker */
#include "esp_crt_bundle.h"
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#endif
#include "esp_timer.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "svc_net.h"

#define TAG       "tiles"
#define MAPS_ROOT "/sdcard/maps"
#define QUEUE_MAX 128
#define CHUNK     2048
#define TILE_MAX  (512 * 1024)
/* Spacing between request STARTS, shared by every worker. */
#define POLITE_MS 50
#define IDLE_MS   1000       /* how long a worker waits before re-checking */

typedef struct {
    int z, x, y;
    bool background;
} job_t;

EXT_RAM_BSS_ATTR static job_t s_queue[QUEUE_MAX];
static int s_head, s_len;
static job_t s_active[TILES_WORKERS];   /* in flight right now */
static bool s_busy[TILES_WORKERS];
static SemaphoreHandle_t s_lock;
/* One give per queued tile, TILES_WORKERS takers. Not a poll: a worker
 * sleeping in half-second blocks would leave the first tile of a new view
 * waiting up to half a second before anybody so much as looks at it — dead
 * time on the one request the user is actually watching for. Pruning the queue can leave the count ahead of the queue; a worker that
 * wakes to find nothing simply waits again, which is why the take has a
 * timeout and the pop is re-checked under the lock. */
static SemaphoreHandle_t s_work;
static TaskHandle_t s_task[TILES_WORKERS];
static tiles_stats_t s_stats;
/* The view retain_view() last kept, as twice its centre in tile units, so a
 * worker can take the visible job nearest the middle of the screen. */
static struct {
    bool valid;
    int z, x2, y2;
} s_view;

/* Earliest moment the next request may START, shared by every worker so the
 * spacing is a property of the SERVICE: four workers each sleeping POLITE_MS
 * would be four times the request rate the constant promises. */
static int64_t s_next_ms;

/* Decoded downloads waiting for the map (svc_tiles.h), oldest at s_ready_head. */
#define READY_MAX 8
typedef struct {
    tiles_key_t key;
    uint8_t *pixels;
    size_t bytes;
} ready_t;
static ready_t s_ready[READY_MAX];
static int s_ready_head, s_ready_len;
static volatile bool s_handoff;

/* The landed-tile log: a ring indexed by a running count (svc_tiles.h). */
#define LANDED_MAX 32
static tiles_key_t s_landed[LANDED_MAX];
static uint32_t s_landed_count;

static bool s_enabled = true;
static bool s_extended;
/* Only schedule a margin when its bounds change, not on every map redraw.
 * Missing cached tiles are checked by a worker, keeping SD walks off LVGL. */
static struct {
    bool valid;
    int z, x0, y0, x1, y1;
} s_margin;
static char s_url[TILES_URL_MAX] = TILES_DEFAULT_URL;
static char s_key[TILES_KEY_MAX];
static char s_source[TILES_SRC_MAX] = TILES_DEFAULT_SOURCE;
/* EACH WORKER RECEIVES A TILE IN MEMORY, then writes it in one go.
 *
 * The card mount has five file descriptors for the whole system. A worker
 * that streamed into its .part file held one for the whole network transfer,
 * and four of them with the map's card reader left nothing for anybody else:
 * eight workers logged "no free file descriptors" 85 times in one session
 * (V1), failing the map's own reads. Now a descriptor is held for the length
 * of one write. The buffer grows to what tiles need, in PSRAM, and is kept
 * for the next tile. */
static uint8_t *s_body[TILES_WORKERS];
static size_t s_body_cap[TILES_WORKERS];

static bool body_room(int w, size_t need)
{
    if (need <= s_body_cap[w]) {
        return true;
    }
    size_t cap = s_body_cap[w] ? s_body_cap[w] : 32 * 1024;
    while (cap < need) {
        cap *= 2;
    }
    if (cap > TILE_MAX) {
        cap = TILE_MAX;
    }
    if (cap < need) {
        return false;
    }
#ifdef ESP_PLATFORM
    void *p = heap_caps_realloc(s_body[w], cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
    void *p = realloc(s_body[w], cap);
#endif
    if (!p) {
        return false;
    }
    s_body[w] = p;
    s_body_cap[w] = cap;
    return true;
}
/* ONE KEPT-ALIVE CONNECTION PER WORKER.
 *
 * A tile is 5-20 KB; a fresh connection per tile paid a TCP handshake (and,
 * for an https source, a full TLS handshake with certificate verification)
 * for every one of them. The handle stays open between tiles and the next
 * request reuses its socket; esp_http_client_set_url() closes it by itself
 * when the host changes. A request that leaves the body unread, or a server
 * that drops the socket, closes it and the next tile reconnects. DNS is
 * lwIP's cache (4 names, the record's TTL). */
static esp_http_client_handle_t s_client[TILES_WORKERS];

/* AN IDLE CONNECTION IS CLOSED BEFORE THE STACK CAN ABORT IT.
 * keep_alive_enable also turns on TCP keepalive: probes after 5 s idle, every
 * 5 s, three of them (esp_http_client's defaults). A link that answers none
 * of them for ~20 s -- the station roaming, the co-processor busy -- has lwIP
 * abort every idle socket at once, and each one's next use failed with
 * "Software caused connection abort" (errno 113) before its retry; the
 * default tile server itself keeps an idle connection 300 s (it had closed
 * it by 400 s, measured from a desktop client). A connection is reused
 * only within CONN_REST_MS of its last request, inside that horizon, and is
 * closed when it has rested longer, which also returns the socket (lwIP has
 * ten) while nothing downloads. */
#define CONN_REST_MS 15000
static bool s_open[TILES_WORKERS];        /* the socket may be reused */
static int64_t s_used_ms[TILES_WORKERS];     /* when it last carried a request */

static void client_rest(int w, int64_t now_ms)
{
    if (!s_client[w] || !s_open[w] || now_ms - s_used_ms[w] < CONN_REST_MS) {
        return;
    }
    esp_http_client_close(s_client[w]);
    s_open[w] = false;
}

static void lock(void)
{
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
}
static void unlock(void)
{
    if (s_lock) {
        xSemaphoreGive(s_lock);
    }
}

/* --- preferences --- */

static void save(void)
{
    nvs_handle_t h;
    if (nvs_open("tiles", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_i32(h, "defaults", 1);
        nvs_set_i32(h, "en", s_enabled ? 1 : 0);
        nvs_set_i32(h, "extended", s_extended ? 1 : 0);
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
        if (nvs_get_i32(h, "en", &v) == ESP_OK) {
            s_enabled = v != 0;
        }
        if (nvs_get_i32(h, "extended", &v) == ESP_OK) {
            s_extended = v != 0;
        }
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

bool svc_tiles_enabled(void)
{
    return s_enabled;
}
void svc_tiles_set_enabled(bool on)
{
    s_enabled = on;
    s_margin.valid = false;
    save();
}
bool svc_tiles_extended(void)
{
    return s_extended;
}
void svc_tiles_set_extended(bool on)
{
    s_extended = on;
    s_margin.valid = false;
    save();
}
const char *svc_tiles_url(void)
{
    return s_url;
}
const char *svc_tiles_apikey(void)
{
    return s_key;
}
const char *svc_tiles_source(void)
{
    return s_source;
}

bool svc_tiles_set_provider(const char *url, const char *key)
{
    if (!url || !key || strlen(url) >= sizeof s_url || strlen(key) >= sizeof s_key) {
        return false;
    }
    nvs_handle_t h;
    if (nvs_open("tiles", NVS_READWRITE, &h) != ESP_OK) {
        return false;
    }
    esp_err_t err = nvs_set_str(h, "url", url);
    if (err == ESP_OK) {
        err = nvs_set_str(h, "key", key);
    }
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    if (err != ESP_OK) {
        return false;
    }
    strlcpy(s_url, url, sizeof s_url);
    strlcpy(s_key, key, sizeof s_key);
    s_margin.valid = false;
    return true;
}

void svc_tiles_set_url(const char *tmpl)
{
    s_margin.valid = false;
    strlcpy(s_url, tmpl ? tmpl : "", sizeof(s_url));
    save();
}
void svc_tiles_set_apikey(const char *key)
{
    s_margin.valid = false;
    strlcpy(s_key, key ? key : "", sizeof(s_key));
    save();
}
void svc_tiles_set_source(const char *name)
{
    if (name && *name) {
        s_margin.valid = false;
        strlcpy(s_source, name, sizeof(s_source));
        save();
    }
}

bool svc_tiles_online(void)
{
    if (!s_enabled || s_url[0] == '\0') {
        return false;
    }
    if (!board_sd_mounted()) {
        return false;      /* nowhere to cache it */
    }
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
    if (stat(p, &st) == 0 && st.st_size > 0) {
        return true;
    }
    /* A PNG the user put there themselves counts as having the tile. Maps will
     * draw it (in software, slowly), and re-fetching ground someone already
     * covers is exactly the kind of traffic the download policy exists to
     * avoid — better a slow tile than a redundant download. */
    snprintf(p, sizeof(p), "%s/%s/%d/%d/%d.png", MAPS_ROOT, s_source, z, x, y);
    return stat(p, &st) == 0 && st.st_size > 0;
}

/* Queued, or already being fetched. The in-flight half matters: the map
 * re-requests every missing tile on EVERY redraw, and a redraw happens while a
 * download is in progress, so without this the same tile is queued again behind
 * the worker that is already fetching it — and with two workers, fetched twice
 * at once into the same .part file. Caller holds the lock. */
static bool queued(int z, int x, int y)
{
    for (int i = 0; i < s_len; i++) {
        const job_t *j = &s_queue[(s_head + i) % QUEUE_MAX];
        if (j->z == z && j->x == x && j->y == y) {
            return true;
        }
    }
    for (int i = 0; i < TILES_WORKERS; i++) {
        if (s_busy[i] && s_active[i].z == z && s_active[i].x == x && s_active[i].y == y) {
            return true;
        }
    }
    return false;
}

/* Newest first: the caller is the viewport, so the most recent request is the
 * one on screen. When the queue is full the OLDEST goes, for the same reason —
 * dropping the arriving request instead would let a long pan fill 64 slots
 * with abandoned tiles and then refuse everything the map can actually see.
 * Caller holds the lock. */
static bool push_front(const job_t *j)
{
    bool evicted = false;
    if (s_len == QUEUE_MAX) {
        s_len--;
        evicted = true;
    }
    s_head = (s_head - 1 + QUEUE_MAX) % QUEUE_MAX;
    s_queue[s_head] = *j;
    s_len++;
    s_stats.pending = s_len;
    /* The semaphore counts queued work, and an eviction added and removed one.
     * Only a net arrival is a new wake-up. */
    return !evicted;
}

void svc_tiles_request(int z, int x, int y)
{
    if (!svc_tiles_online()) {
        return;
    }
    /* The worker checks the card before fetching. FAT lookups must not block
     * the UI thread that queues a new zoom or pan viewport. */

    bool wake = false;
    lock();
    if (!queued(z, x, y)) {
        wake = push_front(&(job_t){z, x, y, false});
    } else {
        /* A margin job entering the screen must not wait behind background work. */
        for (int i = 0; i < s_len; ++i) {
            int pos = (s_head + i) % QUEUE_MAX;
            job_t j = s_queue[pos];
            if (j.z != z || j.x != x || j.y != y || !j.background) {
                continue;
            }
            for (int k = i; k > 0; --k) {
                s_queue[(s_head + k) % QUEUE_MAX] = s_queue[(s_head + k - 1) % QUEUE_MAX];
            }
            j.background = false;
            s_queue[s_head] = j;
            break;
        }
    }
    unlock();
    if (wake && s_work) {
        xSemaphoreGive(s_work);
    }
}

/* Does tile column `x` fall in [x0,x1] once the globe's wrap is allowed for?
 * The caller's range is unwrapped (it comes straight off the viewport
 * arithmetic) while the queued job's x has been wrapped into [0, 2^z), so the
 * two only line up either side of the antimeridian if we say so here. */
static bool x_in_range(int x, int x0, int x1, int z)
{
    const int n = 1 << z;
    for (int k = -1; k <= 1; k++) {
        const int xx = x + k * n;
        if (xx >= x0 && xx <= x1) {
            return true;
        }
    }
    return false;
}

int svc_tiles_retain_view(int z, int x0, int y0, int x1, int y1)
{
    lock();
    /* Compacted in place: walk the ring, keep what is wanted, and rewrite the
     * queue from the head. Cheaper and simpler than shuffling on each removal,
     * and the order of what survives is preserved. */
    job_t keep[QUEUE_MAX];
    int n = 0;
    int margin = s_extended ? 2 : 0;
    /* Stable partition: visible jobs, nearest ring, then outer ring. */
    for (int pass = 0; pass < 3; ++pass) {
        for (int i = 0; i < s_len; i++) {
            job_t j = s_queue[(s_head + i) % QUEUE_MAX];
            bool wanted = j.z == z && j.y >= y0 - margin && j.y <= y1 + margin &&
                          x_in_range(j.x, x0 - margin, x1 + margin, z);
            if (!wanted) {
                continue;
            }
            j.background = !(j.y >= y0 && j.y <= y1 && x_in_range(j.x, x0, x1, z));
            int priority = 0;
            if (j.background) {
                bool near = j.y >= y0 - 1 && j.y <= y1 + 1 && x_in_range(j.x, x0 - 1, x1 + 1, z);
                priority = near ? 1 : 2;
            }
            if (priority == pass) {
                keep[n++] = j;
            }
        }
    }
    s_view.valid = true;
    s_view.z = z;
    s_view.x2 = x0 + x1 + 1;
    s_view.y2 = y0 + y1 + 1;
    int dropped = s_len - n;
    for (int i = 0; i < n; i++) {
        s_queue[i] = keep[i];
    }
    s_head = 0;
    s_len = n;
    s_stats.pending = s_len;
    unlock();
    return dropped;
}

void svc_tiles_request_margin(int z, int x0, int y0, int x1, int y1)
{
    if (!s_extended || !svc_tiles_online()) {
        s_margin.valid = false;
        return;
    }
    if (s_margin.valid && s_margin.z == z && s_margin.x0 == x0 && s_margin.y0 == y0 && s_margin.x1 == x1 &&
        s_margin.y1 == y1) {
        return;
    }

    bool full = false, added = false;
    const int world = 1 << z;
    /* Complete the nearest ring before the outer ring. Jobs already on the
     * card are skipped by the worker, without HTTP or JPEG decoding. */
    for (int ring = 1; ring <= 2; ++ring) {
        for (int y = y0 - ring; y <= y1 + ring; ++y) {
            if (y < 0 || y >= world) {
                continue;
            }
            for (int x = x0 - ring; x <= x1 + ring; ++x) {
                if (y > y0 - ring && y < y1 + ring && x > x0 - ring && x < x1 + ring) {
                    continue;
                }
                int tx = ((x % world) + world) % world;
                /* At low zoom, wrapping a border can land inside the view. */
                if (y >= y0 && y <= y1 && x_in_range(tx, x0, x1, z)) {
                    continue;
                }
                bool wake = false;
                lock();
                if (!queued(z, tx, y)) {
                    if (s_len < QUEUE_MAX) {
                        s_queue[(s_head + s_len) % QUEUE_MAX] = (job_t){z, tx, y, true};
                        s_stats.pending = ++s_len;
                        wake = true;
                        added = true;
                    } else {
                        full = true;
                    }
                }
                unlock();
                if (wake && s_work) {
                    xSemaphoreGive(s_work);
                }
            }
        }
    }
    s_margin.z = z;
    s_margin.x0 = x0;
    s_margin.y0 = y0;
    s_margin.x1 = x1;
    s_margin.y1 = y1;
    s_margin.valid = !full;
    /* Newly queued inner-ring jobs precede old outer-ring jobs after a pan. */
    if (added) {
        svc_tiles_retain_view(z, x0, y0, x1, y1);
    }
}

/* --- fetching --- */

/* Substitute {z} {x} {y} {apikey} into the template. */
static void build_url(const job_t *j, char *out, size_t cap)
{
    size_t o = 0;
    for (size_t i = 0; s_url[i] && o + 1 < cap;) {
        if (s_url[i] == '{') {
            const char *end = strchr(&s_url[i], '}');
            if (end) {
                size_t nlen = (size_t)(end - &s_url[i]) - 1;
                char name[12] = {0};
                if (nlen < sizeof(name)) {
                    memcpy(name, &s_url[i + 1], nlen);
                }
                char val[TILES_KEY_MAX];
                if (!strcmp(name, "z")) {
                    snprintf(val, sizeof(val), "%d", j->z);
                } else if (!strcmp(name, "x")) {
                    snprintf(val, sizeof(val), "%d", j->x);
                } else if (!strcmp(name, "y")) {
                    snprintf(val, sizeof(val), "%d", j->y);
                } else if (!strcmp(name, "apikey")) {
                    strlcpy(val, s_key, sizeof(val));
                } else {
                    val[0] = '\0';
                }
                for (size_t k = 0; val[k] && o + 1 < cap; k++) {
                    out[o++] = val[k];
                }
                i = (size_t)(end - s_url) + 1;
                continue;
            }
        }
        out[o++] = s_url[i++];
    }
    out[o] = '\0';
}

static esp_http_client_handle_t client_for(int w, const char *url)
{
    if (s_client[w]) {
        if (esp_http_client_set_url(s_client[w], url) == ESP_OK) {
            return s_client[w];
        }
        esp_http_client_cleanup(s_client[w]);
        s_client[w] = NULL;
    }
    esp_http_client_config_t cfg = {
        .url = url,
        .timeout_ms = 15000,
        .crt_bundle_attach = esp_crt_bundle_attach,
        /* Tile policies require an identifying agent; anonymous bulk clients
         * are exactly what gets blocked. */
        .user_agent = "Aether/1.0 (+https://github.com/; embedded map client)",
        .keep_alive_enable = true,
    };
    s_client[w] = esp_http_client_init(&cfg);
    return s_client[w];
}

/* Drop the worker's connection; the next tile opens a new one. */
static void client_drop(int w)
{
    if (!s_client[w]) {
        return;
    }
    esp_http_client_close(s_client[w]);
    s_open[w] = false;
}

/* Decode a saved tile for the map, if it wants them. Not under the lock:
 * the decoder has its own. */
static void hand_over(const job_t *j, const uint8_t *jpeg, size_t len)
{
    if (!s_handoff) {
        return;
    }
    uint8_t *px = NULL;
    size_t bytes = 0;
    uint32_t pw = 0;
    uint32_t ph = 0;
    if (!board_jpeg_decode_rgb565(jpeg, len, &px, &bytes, &pw, &ph)) {
        return;
    }
    if (pw != 256 || ph != 256) {
        free(px);
        return;
    }
    uint8_t *dropped = NULL;
    lock();
    if (!s_handoff) {
        dropped = px;
    } else {
        if (s_ready_len == READY_MAX) {
            dropped = s_ready[s_ready_head].pixels;
            s_ready_head = (s_ready_head + 1) % READY_MAX;
            s_ready_len--;
        }
        s_ready[(s_ready_head + s_ready_len) % READY_MAX] = (ready_t){{j->z, j->x, j->y}, px, bytes};
        s_ready_len++;
    }
    unlock();
    free(dropped);
}

void svc_tiles_set_handoff(bool on)
{
    lock();
    s_handoff = on;
    ready_t drop[READY_MAX];
    int n = 0;
    if (!on) {
        while (s_ready_len > 0) {
            drop[n++] = s_ready[s_ready_head];
            s_ready_head = (s_ready_head + 1) % READY_MAX;
            s_ready_len--;
        }
    }
    unlock();
    for (int i = 0; i < n; i++) {
        free(drop[i].pixels);
    }
}

bool svc_tiles_take_decoded(tiles_key_t *key, uint8_t **pixels, size_t *bytes)
{
    if (!key || !pixels || !bytes) {
        return false;
    }
    lock();
    const bool have = s_ready_len > 0;
    if (have) {
        const ready_t *r = &s_ready[s_ready_head];
        *key = r->key;
        *pixels = r->pixels;
        *bytes = r->bytes;
        s_ready_head = (s_ready_head + 1) % READY_MAX;
        s_ready_len--;
    }
    unlock();
    return have;
}

typedef struct {
    size_t total;
    bool checked;
    bool is_jpeg;
    bool fits;
    int last; /* the last read: 0 at the end of the body */
} body_t;
/* The body into worker w's buffer, up to TILE_MAX. */
static void body_read(esp_http_client_handle_t c, int w, body_t *b)
{
    *b = (body_t){.fits = true, .last = -1};
    for (;;) {
        const size_t want = b->total + CHUNK < TILE_MAX ? b->total + CHUNK : TILE_MAX;
        if (!body_room(w, want) || b->total == s_body_cap[w]) {
            b->fits = false;
            return;
        }
        const size_t room = s_body_cap[w] - b->total;
        b->last = esp_http_client_read(c, (char *)s_body[w] + b->total, room < CHUNK ? (int)room : CHUNK);
        if (b->last <= 0) {
            return;
        }
        b->total += (size_t)b->last;
        if (!b->checked && b->total >= 2) {
            /* The renderer decodes JPEG in hardware; a PNG here would be
             * silently undecodable, so reject it loudly rather than cache a
             * tile that never draws. */
            b->is_jpeg = s_body[w][0] == 0xFF && s_body[w][1] == 0xD8;
            b->checked = true;
            if (!b->is_jpeg) {
                return;
            }
        }
    }
}
/* Write the tile beside its place and move it in: a reader never sees half
 * a file. */
static bool tile_store(const char *path, const char *tmp, const uint8_t *data, size_t total)
{
    os_storage_ensure(path);
    FILE *f = fopen(tmp, "wb");
    if (!f) {
        return false;
    }
    bool ok = false;
    const bool written = fwrite(data, 1, total, f) == total;
    if (fclose(f) == 0 && written) {
        remove(path);
        ok = (rename(tmp, path) == 0); /* publish atomically */
    }
    if (!ok) {
        remove(tmp);
    }
    return ok;
}
/* A kept-alive socket the server has since closed fails at the open, or at
 * the headers: one retry on a fresh connection, then it is a real failure. */
static int tile_status(esp_http_client_handle_t c, int w)
{
    int status = -1;
    for (int attempt = 0; attempt < 2 && status < 0; attempt++) {
        if (esp_http_client_open(c, 0) == ESP_OK && esp_http_client_fetch_headers(c) >= 0) {
            status = esp_http_client_get_status_code(c);
        } else {
            client_drop(w);
        }
    }
    return status;
}
/* A 200: the tile, stored and handed over. *rejected when it was not a JPEG. */
static bool tile_body(const job_t *j, esp_http_client_handle_t c, int w, bool *reusable, bool *rejected)
{
    char path[320];
    char tmp[336];
    snprintf(path, sizeof(path), "%s/%s/%d/%d/%d.jpg", MAPS_ROOT, s_source, j->z, j->x, j->y);
    snprintf(tmp, sizeof(tmp), "%s.part", path);
    body_t b;
    body_read(c, w, &b);
    *reusable = b.last == 0 && esp_http_client_is_complete_data_received(c);
    if (!b.is_jpeg || !b.fits || !*reusable || b.total == 0) {
        *rejected = b.checked && !b.is_jpeg;
        return false;
    }
    if (!tile_store(path, tmp, s_body[w], b.total)) {
        return false;
    }
    hand_over(j, s_body[w], b.total);
    return true;
}
static bool fetch(const job_t *j, int w)
{
    char url[TILES_URL_MAX + TILES_KEY_MAX + 32];
    build_url(j, url, sizeof(url));
    if (!url[0]) {
        return false;
    }

    client_rest(w, esp_timer_get_time() / 1000);
    esp_http_client_handle_t c = client_for(w, url);
    if (!c) {
        return false;
    }

    bool ok = false;
    /* The socket can be reused only if this response was read to its end. */
    bool reusable = false;
    /* Counted by the caller, under the lock: two workers incrementing a plain
     * int is a lost count, and the map shows these numbers. */
    bool rejected = false;
    const int status = tile_status(c, w);
    if (status == 200) {
        ok = tile_body(j, c, w, &reusable, &rejected);
    } else if (status > 0) {
        ESP_LOGW(TAG, "tile %d/%d/%d -> HTTP %d", j->z, j->x, j->y, status);
        /* An error page is small: read it off so the socket stays usable. */
        reusable = esp_http_client_flush_response(c, NULL) == ESP_OK;
    }
    if (reusable) {
        s_open[w] = true;
        s_used_ms[w] = esp_timer_get_time() / 1000;
    } else {
        client_drop(w);
    }
    if (rejected) {
        lock();
        s_stats.rejected++;
        unlock();
    }
    return ok;
}

/* WHICH JOB NEXT: the visible one nearest the centre of the view, whatever
 * order the requests arrived in. The map asks for a tile when its own card
 * read has failed, and those reads finish one by one, so arrival order is
 * the card's order, not the screen's. Background (margin) jobs keep their
 * queue order behind every visible one. Position in the ring; caller holds
 * the lock and s_len > 0. */
static int next_job(void)
{
    if (!s_view.valid) {
        return 0;
    }
    int best = -1;
    long best_d = 0;
    const long world2 = 2L << s_view.z;
    for (int i = 0; i < s_len; i++) {
        const job_t *j = &s_queue[(s_head + i) % QUEUE_MAX];
        if (j->background || j->z != s_view.z) {
            continue;
        }
        /* Twice the offset from the centre, the shorter way round the globe. */
        long dx = (2L * j->x + 1 - s_view.x2) % world2;
        if (dx < 0) {
            dx += world2;
        }
        if (dx > world2 / 2) {
            dx -= world2;
        }
        const long dy = 2L * j->y + 1 - s_view.y2;
        const long d = dx * dx + dy * dy;
        if (best < 0 || d < best_d) {
            best = i;
            best_d = d;
        }
    }
    return best < 0 ? 0 : best;
}

/* Saved by a download a moment ago: a visible request can come in between
 * the file landing and the map reading the log. Caller holds the lock. */
static bool landed_recently(const job_t *j)
{
    const uint32_t kept = s_landed_count < LANDED_MAX ? s_landed_count : LANDED_MAX;
    for (uint32_t i = 0; i < kept; i++) {
        const tiles_key_t *k = &s_landed[i];
        if (k->z == j->z && k->x == j->x && k->y == j->y) {
            return true;
        }
    }
    return false;
}

/* Called with the lock held. */
static void landed(const job_t *j)
{
    s_landed[s_landed_count % LANDED_MAX] = (tiles_key_t){j->z, j->x, j->y};
    s_landed_count++;
}

/* How many workers fetch for the configured source (svc_tiles.h). */
static int worker_limit(void)
{
    return strcmp(s_url, TILES_DEFAULT_URL) == 0 ? TILES_WORKERS : TILES_WORKERS_OTHER;
}

static void worker(void *arg)
{
    const int w = (int)(intptr_t)arg;
    for (;;) {
        /* Blocks until something is queued, rather than polling. The timeout is
         * the safety net for a count that pruning left ahead of the queue, and
         * for coming back online with work already waiting. */
        /* A worker past the source's limit takes nothing, not even a wake-up
         * meant for the others. */
        if (w >= worker_limit()) {
            client_rest(w, esp_timer_get_time() / 1000);
            vTaskDelay(pdMS_TO_TICKS(IDLE_MS));
            continue;
        }
        xSemaphoreTake(s_work, pdMS_TO_TICKS(IDLE_MS));
        client_rest(w, esp_timer_get_time() / 1000);

        if (!svc_tiles_online()) {
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }

        job_t j;
        bool have = false;

        bool skip = false;
        lock();
        if (s_len > 0) {
            const int pick = next_job();
            j = s_queue[(s_head + pick) % QUEUE_MAX];
            /* Close the gap: everything ahead of the pick moves back one. */
            for (int k = pick; k > 0; k--) {
                s_queue[(s_head + k) % QUEUE_MAX] = s_queue[(s_head + k - 1) % QUEUE_MAX];
            }
            s_head = (s_head + 1) % QUEUE_MAX;
            s_len--;
            skip = !j.background && landed_recently(&j);
            s_stats.pending = s_len;
            s_active[w] = j;
            s_busy[w] = true;
            s_stats.active++;
            have = true;
        }
        unlock();

        if (!have) {
            continue;
        }
        /* ONE CARD LOOKUP PER TILE. A visible request comes from the map
         * after its own read of the tile failed, so it is not looked up
         * again; only margin tiles, which the map never reads, are. */
        if (skip || (j.background && tile_on_card(j.z, j.x, j.y))) {
            lock();
            s_busy[w] = false;
            s_stats.active--;
            unlock();
            continue;
        }

        /* Claim the next start in the shared schedule before letting go of
         * the lock, so workers stagger by POLITE_MS instead of leaving at
         * once. */
        lock();
        const int64_t now = esp_timer_get_time() / 1000;
        const int64_t start_at = s_next_ms > now ? s_next_ms : now;
        s_next_ms = start_at + POLITE_MS;
        unlock();
        if (start_at > now) {
            vTaskDelay(pdMS_TO_TICKS(start_at - now));
        }

        const bool ok = fetch(&j, w);

        lock();
        s_busy[w] = false;
        s_stats.active--;
        if (ok) {
            s_stats.done++;
            landed(&j);
        } else {
            s_stats.failed++;
        }
        unlock();
    }
}

void svc_tiles_init(void)
{
    if (s_task[0]) {
        return;
    }
    load();
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
    }
    if (!s_work) {
        s_work = xSemaphoreCreateCounting(QUEUE_MAX, 0);
    }
    for (int w = 0; w < TILES_WORKERS; w++) {
#ifdef ESP_PLATFORM
        /* Their 6 KB stacks in PSRAM, not in the internal RAM the DMA
         * reserve needs: a worker only touches sockets and the card through
         * buffers of its own (s_body, in PSRAM too). */
        xTaskCreatePinnedToCoreWithCaps(worker, "tiles", 6144, (void *)(intptr_t)w, 2, &s_task[w], 1,
            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
        xTaskCreatePinnedToCore(worker, "tiles", 6144, (void *)(intptr_t)w, 2, &s_task[w], 1);
#endif
    }
}

void svc_tiles_stats(tiles_stats_t *out)
{
    if (!out) {
        return;
    }
    lock();
    *out = s_stats;
    out->pending = s_len;
    unlock();
}

int svc_tiles_landed(uint32_t *cursor, tiles_key_t *out, int cap)
{
    if (!cursor || !out || cap <= 0) {
        return 0;
    }
    lock();
    int n = 0;
    if (s_landed_count - *cursor > LANDED_MAX) {
        *cursor = s_landed_count;
        n = -1;
    } else {
        while (*cursor != s_landed_count && n < cap) {
            out[n++] = s_landed[(*cursor)++ % LANDED_MAX];
        }
    }
    unlock();
    return n;
}
