/*
 * Store — the published apps, installed onto the card without a computer.
 *
 * Reads catalog.txt (store_catalog.h) from CONFIG_APP_STORE_CATALOG, lists
 * every app with what it would take to run it here, and installs one by
 * downloading its package into OS_APPLOAD_DIR/.store, checking the length,
 * the SHA-256 and then the signature the way opening it would
 * (os_appload_check), and only then moving it to OS_APPLOAD_DIR/<id>.aeapp
 * and rescanning, so Home shows it at once. docs/apps/STORE.md.
 *
 * One worker task does all the network and card work, for as long as the
 * device runs: an install keeps going when the person leaves the store, and
 * Home picks the app up when it lands. The screen reads the worker's state
 * from an lv_timer; the worker never touches LVGL except to rescan, which it
 * does holding os_ui_lock() from below LVGL's priority.
 */
#include "esp_timer.h"
#include "app_store.h"

#include <errno.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "aether_font.h"
#include "aether_icons.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "image_decode.h"
#include "lvgl.h"
#include "os_appload.h"
#include "os_chips.h"
#include "os_core.h"
#include "os_empty.h"
#include "os_fetch.h"
#include "os_glyph.h"
#include "os_i18n.h"
#include "os_metrics.h"
#include "os_modal.h"
#include "os_palette.h"
#include "os_tabs.h"
#include "os_ui.h"
#include "os_fmt.h"
#include "os_label.h"
#include "os_loading.h"
#include "store_catalog.h"

#include "app_store_i18n_A.inc"

_Static_assert(STORE_CAT_LANGS == OS_LANG_COUNT, "the catalogue's languages are os_i18n's");

static const char *TAG = "store";

#ifndef CONFIG_APP_STORE_CATALOG
#define CONFIG_APP_STORE_CATALOG "https://avelad.github.io/aether/device/catalog.txt"
#endif

#define MAX_APPS    64
#define TEXT_MAX    (64 * 1024)
#define ICON_PX     96
#define ICON_BYTES  (64 * 1024)
#define STAGE_DIR   OS_APPLOAD_DIR "/.store"
#define WORKER_PRIO 2 /* below LVGL's: it takes os_ui_lock() to rescan */

#define C_ACCENT OS_C_BLUE

static const char *T(int id)
{
    const char *s = A_STR[os_i18n_lang()][id];
    return s ? s : A_STR[OS_LANG_EN][id];
}

static const char *app_name(void)
{
    return T(A_NAME);
}

/* --- the worker's state ----------------------------------------------------- */

typedef enum { LOAD_IDLE, LOAD_BUSY, LOAD_READY, LOAD_FAILED } load_t;
typedef enum { JOB_NONE, JOB_QUEUED, JOB_FETCH, JOB_CHECK, JOB_FAILED } job_t;
typedef enum {
    E_NONE,
    E_OFFLINE,
    E_HTTP,
    E_FORMAT,
    E_CARD,
    E_CORRUPT,
    E_MEMORY,
    E_UNTRUSTED,
    E_TAMPERED,
    E_BROKEN,
} err_t;

static struct {
    SemaphoreHandle_t wake;
    SemaphoreHandle_t lock; /* the queue and the flags below it */
    bool started;
    bool want_load;
    int queue[MAX_APPS];
    int qlen;
    atomic_bool cancel; /* the install in progress */

    /* Written by the worker while `load` is LOAD_BUSY, read by the screen
     * only once it is LOAD_READY: no lock needed for the catalogue itself. */
    atomic_int load;
    atomic_int load_err;
    store_cat_t cat;
    char *text;

    /* Icons, decoded one at a time after the list is up. */
    int icon_next;
    atomic_bool icon_ok[MAX_APPS];
    image_bitmap_t icon_px[MAX_APPS];
    lv_image_dsc_t icon[MAX_APPS];
    atomic_int icon_gen;

    /* Installs. `gen` moves on any change the list shows. */
    atomic_int job[MAX_APPS];
    atomic_int err[MAX_APPS];
    atomic_int active;
    atomic_uint done;
    atomic_int gen;
} W = {.active = -1};

static void lock(void)
{
    xSemaphoreTake(W.lock, portMAX_DELAY);
}

static void unlock(void)
{
    xSemaphoreGive(W.lock);
}

static void *ext_alloc(size_t n)
{
    void *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
    return p ? p : malloc(n);
}

static err_t fetch_err(os_fetch_err_t e)
{
    switch (e) {
    case OS_FETCH_OK:
    case OS_FETCH_E_CANCELLED:
        return E_NONE;
    case OS_FETCH_E_OFFLINE:
        return E_OFFLINE;
    case OS_FETCH_E_CARD:
        return E_CARD;
    case OS_FETCH_E_CORRUPT:
    case OS_FETCH_E_TOO_BIG:
        return E_CORRUPT;
    case OS_FETCH_E_MEMORY:
        return E_MEMORY;
    case OS_FETCH_E_HTTP:
    default:
        return E_HTTP;
    }
}

/* `rel` against the catalogue's own URL: the directory it is in. */
static void url_of(const char *rel, char *out, size_t cap)
{
    const char *base = CONFIG_APP_STORE_CATALOG;
#ifndef ESP_PLATFORM
    /* The simulator points at `npm run web`'s catalogue, or any other. */
    const char *env = getenv("AETHER_STORE_CATALOG");
    if (env && *env) {
        base = env;
    }
#endif
    if (!rel) {
        snprintf(out, cap, "%s", base);
        return;
    }
    const char *slash = strrchr(base, '/');
    const int dir = slash ? (int)(slash - base) + 1 : 0;
    snprintf(out, cap, "%.*s%s", dir, base, rel);
}

static void stage_dir(void)
{
    if (mkdir(STAGE_DIR, 0777) != 0 && errno != EEXIST) {
        ESP_LOGW(TAG, "%s: %d", STAGE_DIR, errno);
    }
}

static void free_icons(void)
{
    for (int i = 0; i < MAX_APPS; i++) {
        atomic_store(&W.icon_ok[i], false);
        image_bitmap_free(&W.icon_px[i]);
    }
    W.icon_next = 0;
}

static void do_load(void)
{
    free_icons();
    for (int i = 0; i < MAX_APPS; i++) {
        atomic_store(&W.job[i], JOB_NONE);
        atomic_store(&W.err[i], E_NONE);
    }
    if (!W.text) {
        W.text = ext_alloc(TEXT_MAX);
    }
    if (!W.cat.apps) {
        W.cat.apps = ext_alloc(MAX_APPS * sizeof *W.cat.apps);
        W.cat.cap = MAX_APPS;
    }
    W.cat.count = 0;
    if (!W.text || !W.cat.apps) {
        atomic_store(&W.load_err, E_MEMORY);
        atomic_store(&W.load, LOAD_FAILED);
        return;
    }
    char url[256];
    url_of(NULL, url, sizeof url);
    size_t len = 0;
    const os_fetch_err_t fe = os_fetch_text(url, W.text, TEXT_MAX, &len, NULL, NULL);
    err_t err = fetch_err(fe);
    if (fe == OS_FETCH_OK) {
        const store_cat_err_t ce = store_cat_parse(W.text, len, &W.cat);
        if (ce != STORE_CAT_OK) {
            ESP_LOGW(TAG, "%s: %s", url, ce == STORE_CAT_E_NEWER ? "a newer format" : "not a catalogue");
            err = ce == STORE_CAT_E_NEWER ? E_FORMAT : E_HTTP;
            W.cat.count = 0;
        }
    }
    ESP_LOGI(TAG, "%s: %d apps, error %d", url, W.cat.count, (int)err);
    atomic_store(&W.load_err, err);
    atomic_store(&W.load, err == E_NONE ? LOAD_READY : LOAD_FAILED);
    atomic_fetch_add(&W.gen, 1);
}

/* The icon of app `i` into the cache, then decoded. A cached file of the
 * right length is taken as it is: a wrong picture is all it can cost. */
static void load_icon(int i)
{
    const store_cat_app_t *a = &W.cat.apps[i];
    if (!a->icon[0] || a->icon_size > ICON_BYTES) {
        return;
    }
    char path[96];
    snprintf(path, sizeof path, STAGE_DIR "/%s.png", a->id);
    struct stat st;
    if (stat(path, &st) != 0 || (uint32_t)st.st_size != a->icon_size) {
        stage_dir();
        char url[256];
        url_of(a->icon, url, sizeof url);
        const os_fetch_req_t req = {.url = url, .path = path, .size = a->icon_size, .sha256 = a->icon_sha256};
        if (os_fetch_file(&req, NULL, NULL, NULL) != OS_FETCH_OK) {
            return;
        }
    }
    const image_file_options_t opt = {
        .encoded_limit = ICON_BYTES,
        .source_width = ICON_PX,
        .source_height = ICON_PX,
        .png_format = IMAGE_DECODE_ARGB8888,
    };
    image_bitmap_t *px = &W.icon_px[i];
    if (!image_decode_file(path, &opt, px) || px->format != IMAGE_DECODE_ARGB8888) {
        image_bitmap_free(px);
        return;
    }
    W.icon[i] = (lv_image_dsc_t){
        .header = {
            .magic = LV_IMAGE_HEADER_MAGIC,
            .cf = LV_COLOR_FORMAT_ARGB8888,
            .w = px->width,
            .h = px->height,
            .stride = px->stride,
        },
        .data_size = px->bytes,
        .data = px->pixels,
    };
    atomic_store(&W.icon_ok[i], true);
    atomic_fetch_add(&W.icon_gen, 1);
}

static void progress(uint32_t done, void *ctx)
{
    (void)ctx;
    atomic_store(&W.done, done);
}

static void set_job(int i, job_t job, err_t err)
{
    atomic_store(&W.err[i], err);
    atomic_store(&W.job[i], job);
    atomic_fetch_add(&W.gen, 1);
}

static err_t pkg_err(os_appload_pkg_t pk)
{
    if (pk == OS_APPLOAD_PKG_UNTRUSTED) {
        return E_UNTRUSTED;
    }
    return pk == OS_APPLOAD_PKG_TAMPERED ? E_TAMPERED : E_BROKEN;
}

/* Downloads, checks and moves app `i` into place; returns how it ended. */
static err_t install(int i)
{
    const store_cat_app_t *a = &W.cat.apps[i];
    char stage[96];
    char dest[96];
    char old[96];
    snprintf(stage, sizeof stage, STAGE_DIR "/%s.aeapp", a->id);
    snprintf(dest, sizeof dest, OS_APPLOAD_DIR "/%s.aeapp", a->id);
    snprintf(old, sizeof old, STAGE_DIR "/%s.old", a->id);
    stage_dir();

    char url[256];
    url_of(a->file, url, sizeof url);
    const os_fetch_req_t req = {.url = url, .path = stage, .size = a->size, .sha256 = a->sha256};
    const os_fetch_err_t fe = os_fetch_file(&req, &W.cancel, progress, NULL);
    if (fe != OS_FETCH_OK) {
        return fetch_err(fe);
    }

    set_job(i, JOB_CHECK, E_NONE);
    const os_appload_pkg_t pk = os_appload_check(stage, a->id);
    if (pk != OS_APPLOAD_PKG_OK) {
        remove(stage);
        return pkg_err(pk);
    }
    if (atomic_load(&W.cancel)) {
        remove(stage);
        return E_NONE;
    }

    /* FAT renames onto nothing: the installed one steps aside first, and
     * comes back if the new one cannot take its place. */
    remove(old);
    const bool had = rename(dest, old) == 0;
    if (rename(stage, dest) != 0) {
        if (had) {
            rename(old, dest);
        }
        remove(stage);
        return E_CARD;
    }
    remove(old);
    os_ui_lock();
    os_appload_rescan();
    os_ui_unlock();
    ESP_LOGI(TAG, "installed %s %s", a->id, a->version);
    return E_NONE;
}

static bool next_job(int *out)
{
    lock();
    const bool any = W.qlen > 0;
    if (any) {
        *out = W.queue[0];
        memmove(W.queue, W.queue + 1, (size_t)(W.qlen - 1) * sizeof W.queue[0]);
        W.qlen--;
        atomic_store(&W.active, *out);
        atomic_store(&W.cancel, false);
    }
    unlock();
    return any;
}

static void worker(void *arg)
{
    (void)arg;
    for (;;) {
        xSemaphoreTake(W.wake, portMAX_DELAY);
        for (;;) {
            lock();
            const bool load = W.want_load;
            W.want_load = false;
            unlock();
            int i = -1;
            if (load) {
                do_load();
            } else if (next_job(&i)) {
                atomic_store(&W.done, 0);
                set_job(i, JOB_FETCH, E_NONE);
                const err_t e = install(i);
                atomic_store(&W.active, -1);
                set_job(i, e == E_NONE ? JOB_NONE : JOB_FAILED, e);
            } else if (atomic_load(&W.load) == LOAD_READY && W.icon_next < W.cat.count) {
                load_icon(W.icon_next++);
            } else {
                break;
            }
        }
    }
}

static void worker_start(void)
{
    if (W.started) {
        return;
    }
    W.wake = xSemaphoreCreateBinary();
    W.lock = xSemaphoreCreateMutex();
    /* TLS needs about 8 KB, the PNG decoder a little more. */
    W.started = W.wake && W.lock && xTaskCreate(worker, "store", 12 * 1024, NULL, WORKER_PRIO, NULL) == pdPASS;
}

static bool busy(void)
{
    lock();
    const bool b = W.qlen > 0 || atomic_load(&W.active) >= 0;
    unlock();
    return b;
}

static void request_load(void)
{
    lock();
    W.want_load = true;
    atomic_store(&W.load, LOAD_BUSY);
    unlock();
    xSemaphoreGive(W.wake);
}

static void enqueue(int i)
{
    lock();
    bool there = atomic_load(&W.active) == i;
    for (int k = 0; k < W.qlen; k++) {
        there = there || W.queue[k] == i;
    }
    if (!there && W.qlen < MAX_APPS) {
        W.queue[W.qlen++] = i;
        atomic_store(&W.err[i], E_NONE);
        atomic_store(&W.job[i], JOB_QUEUED);
        atomic_fetch_add(&W.gen, 1);
    }
    unlock();
    xSemaphoreGive(W.wake);
}

/* Takes app `i` out of the queue, or stops it if it is the one running. */
static void cancel(int i)
{
    lock();
    for (int k = 0; k < W.qlen; k++) {
        if (W.queue[k] == i) {
            memmove(W.queue + k, W.queue + k + 1, (size_t)(W.qlen - k - 1) * sizeof W.queue[0]);
            W.qlen--;
            atomic_store(&W.job[i], JOB_NONE);
            atomic_fetch_add(&W.gen, 1);
            break;
        }
    }
    if (atomic_load(&W.active) == i) {
        atomic_store(&W.cancel, true);
    }
    unlock();
}

/* --- what an app is, here ----------------------------------------------------- */

typedef enum { ST_INSTALL, ST_UPDATE, ST_INSTALLED, ST_OTHER_API, ST_MISSING } state_t;

/* Writes the capabilities this board lacks into `missing`, comma-separated. */
static state_t state_of(int i, char *installed, size_t cap, char *missing, size_t mcap)
{
    const store_cat_app_t *a = &W.cat.apps[i];
    char have[STORE_CAT_VER] = "";
    const bool on_card = os_appload_installed(a->id, have, sizeof have);
    if (installed && cap) {
        snprintf(installed, cap, "%s", on_card ? have : "");
    }
    if (missing && mcap) {
        missing[0] = '\0';
    }
    bool lacks = false;
    for (int k = 0; k < a->requires_count; k++) {
        if (!os_appload_cap_present(a->requires[k])) {
            if (missing && mcap) {
                const size_t n = strlen(missing);
                snprintf(missing + n, mcap - n, "%s%s", lacks ? ", " : "", a->requires[k]);
            }
            lacks = true;
        }
    }
    const bool newer = on_card && store_cat_version_cmp(a->version, have) > 0;
    if (on_card && !newer) {
        return ST_INSTALLED;
    }
    if (!os_appload_api_ok(a->api)) {
        return ST_OTHER_API;
    }
    if (lacks) {
        return ST_MISSING;
    }
    return newer ? ST_UPDATE : ST_INSTALL;
}

/* What an app may do on the network, in the order it is told. */
static const struct {
    const char *cap;
    const char *icon;
    int title, hint;
} NET_CAPS[] = {
    {"internet", AETHER_SYM_CLOUD, A_NET_INTERNET, A_NET_INTERNET_HINT},
    {"lan", AETHER_SYM_ETHERNET, A_NET_LAN, A_NET_LAN_HINT},
    {"server", AETHER_SYM_NODES, A_NET_SERVER, A_NET_SERVER_HINT},
};
#define NET_CAP_N (sizeof NET_CAPS / sizeof NET_CAPS[0])

static bool is_net_cap(const char *cap)
{
    for (size_t k = 0; k < NET_CAP_N; k++) {
        if (strcmp(NET_CAPS[k].cap, cap) == 0) {
            return true;
        }
    }
    return false;
}

static bool names(const store_cat_app_t *a, const char *cap)
{
    for (int k = 0; k < a->requires_count; k++) {
        if (strcmp(a->requires[k], cap) == 0) {
            return true;
        }
    }
    for (int k = 0; k < a->uses_count; k++) {
        if (strcmp(a->uses[k], cap) == 0) {
            return true;
        }
    }
    return false;
}

/* The version on the card could not do `cap` and the catalogue's can. */
static bool newly_asks(const store_cat_app_t *a, const char *cap)
{
    return names(a, cap) && os_appload_installed(a->id, NULL, 0) && !os_appload_names(a->id, cap);
}

static bool asks_more(const store_cat_app_t *a)
{
    for (size_t k = 0; k < NET_CAP_N; k++) {
        if (newly_asks(a, NET_CAPS[k].cap)) {
            return true;
        }
    }
    return false;
}

/* An update that needs nobody's say: those "Update all" takes. */
static bool plain_update(int i)
{
    return state_of(i, NULL, 0, NULL, 0) == ST_UPDATE && !asks_more(&W.cat.apps[i]);
}

static int updates_count(void)
{
    int n = 0;
    for (int i = 0; i < W.cat.count; i++) {
        n += plain_update(i);
    }
    return n;
}

static const char *shelf_name(const char *id)
{
    static const struct {
        const char *id;
        int str;
    } SHELVES[] = {
        {"games", A_CAT_GAMES},
        {"utilities", A_CAT_UTILITIES},
        {"radio", A_CAT_RADIO},
        {"nfc", A_CAT_NFC},
        {"infrared", A_CAT_INFRARED},
        {"media", A_CAT_MEDIA},
    };
    for (size_t k = 0; k < sizeof SHELVES / sizeof SHELVES[0]; k++) {
        if (strcmp(SHELVES[k].id, id) == 0) {
            return T(SHELVES[k].str);
        }
    }
    return id; /* a shelf this firmware has no words for: its id */
}

static const char *err_text(int e)
{
    switch (e) {
    case E_OFFLINE:
        return T(A_ERR_OFFLINE);
    case E_FORMAT:
        return T(A_ERR_FORMAT);
    case E_CARD:
        return T(A_ERR_CARD);
    case E_CORRUPT:
        return T(A_ERR_CORRUPT);
    case E_MEMORY:
        return T(A_ERR_MEMORY);
    case E_UNTRUSTED:
        return T(A_ERR_UNTRUSTED);
    case E_TAMPERED:
        return T(A_ERR_TAMPERED);
    case E_BROKEN:
        return T(A_ERR_BROKEN);
    case E_HTTP:
    default:
        return T(A_ERR_HTTP);
    }
}

/* "Radio · 1.1.0" and, when `size`, " · 104 KB". */
static void caption(int i, bool size, char *out, size_t cap)
{
    const store_cat_app_t *a = &W.cat.apps[i];
    int n = 0;
    if (a->category[0]) {
        n = snprintf(out, cap, "%s · ", shelf_name(a->category));
    }
    if (n >= 0 && (size_t)n < cap) {
        n += snprintf(out + n, cap - (size_t)n, "%s", a->version);
    }
    if (size && n >= 0 && (size_t)n < cap) {
        char sz[16];
        os_fmt_bytes(sz, sizeof sz, a->size);
        snprintf(out + n, cap - (size_t)n, " · %s", sz);
    }
}

/* --- the screen ------------------------------------------------------------------ */

static lv_obj_t *s_root;
static lv_timer_t *s_tick;
static int s_seen_gen = -1;
static int s_seen_icons = -1;
static int s_seen_load = -1;
static char s_shelf[STORE_CAT_WORD]; /* "" is All */
static bool s_installed_tab;          /* the Installed tab, not the catalogue */
static char s_remove_id[STORE_CAT_ID]; /* the app the confirmation asks about */
static bool s_remove_failed;
static lv_obj_t *s_remove_data; /* "also delete its data", when it has any */
static lv_obj_t *s_glyph[MAX_APPS];

/* The detail view: which app, and what the tick rewrites in place. */
static int s_detail = -1;
static lv_obj_t *s_d_root;
static lv_obj_t *s_d_wait; /* the download */
static lv_obj_t *s_d_glyph;

static void build(void);
static void build_detail(void);

static lv_obj_t *plain(lv_obj_t *parent)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_scrollable(o, false);
    lv_obj_set_clickable(o, false);
    return o;
}

static lv_obj_t *text(lv_obj_t *parent, const char *str, const lv_font_t *font, uint32_t colour)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, str);
    lv_obj_set_style_text_font(l, font, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, lv_color_hex(colour), LV_PART_MAIN);
    return l;
}

static lv_obj_t *wrap(lv_obj_t *parent, const char *str, const lv_font_t *font, uint32_t colour)
{
    lv_obj_t *l = text(parent, str, font, colour);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(l, LV_PCT(100));
    return l;
}

/* One line that moves sideways when it is long: a name, whose tail matters. */
static void name_line(lv_obj_t *l)
{
    lv_obj_set_width(l, LV_PCT(100));
    os_label_scroll(l);
}

/* One line, cut with an ellipsis: only a label whose height is fixed is cut,
 * and it grows line by line otherwise. */
static void one_line(lv_obj_t *l)
{
    os_label_cut(l);
    lv_obj_set_width(l, LV_PCT(100));
    lv_obj_set_height(l, lv_font_get_line_height(lv_obj_get_style_text_font(l, LV_PART_MAIN)));
}

static lv_obj_t *column(lv_obj_t *parent, int32_t gap)
{
    lv_obj_t *c = plain(parent);
    lv_obj_set_width(c, LV_PCT(100));
    lv_obj_set_height(c, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(c, gap, LV_PART_MAIN);
    return c;
}

static lv_obj_t *row(lv_obj_t *parent, int32_t gap)
{
    lv_obj_t *r = plain(parent);
    lv_obj_set_size(r, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(r, gap, LV_PART_MAIN);
    return r;
}

/* A pill button: `bg` filled, or outlined text when `bg` is 0. */
static lv_obj_t *pill(lv_obj_t *parent, const char *str, uint32_t bg, lv_event_cb_t cb, void *user)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_size(b, LV_SIZE_CONTENT, OS_TOUCH_FLOOR);
    lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(b, 32, LV_PART_MAIN);
    lv_obj_set_style_bg_color(b, lv_color_hex(bg ? bg : OS_C_BTN), LV_PART_MAIN);
    lv_obj_center(text(b, str, &aether_font_26, OS_C_WHITE));
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, user);
    return b;
}

/* The app's tile: its colour, its icon once decoded. */
static lv_obj_t *tile(lv_obj_t *parent, int i, int32_t side, const lv_font_t *font)
{
    const store_cat_app_t *a = &W.cat.apps[i];
    lv_obj_t *t = plain(parent);
    lv_obj_set_size(t, side, side);
    lv_obj_set_style_radius(t, side / 4, LV_PART_MAIN);
    lv_obj_set_style_bg_color(t, lv_color_hex(a->color ? a->color : OS_C_LINE), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(t, LV_OPA_COVER, LV_PART_MAIN);
    const bool ok = atomic_load(&W.icon_ok[i]);
    lv_obj_t *g = os_glyph_create(t, AETHER_SYM_SDCARD, ok ? &W.icon[i] : NULL, font, OS_C_WHITE);
    lv_obj_center(g);
    return g;
}

static void open_detail(int i);

static void row_cb(lv_event_t *e)
{
    open_detail((int)(intptr_t)lv_event_get_user_data(e));
}

static void action_cb(lv_event_t *e)
{
    enqueue((int)(intptr_t)lv_event_get_user_data(e));
}

static void update_all_cb(lv_event_t *e)
{
    (void)e;
    for (int i = 0; i < W.cat.count; i++) {
        if (plain_update(i)) {
            enqueue(i);
        }
    }
}

static void shelf_cb(lv_event_t *e)
{
    const char *id = lv_event_get_user_data(e);
    snprintf(s_shelf, sizeof s_shelf, "%s", id ? id : "");
    build();
}

static void retry_cb(lv_event_t *e)
{
    (void)e;
    request_load();
    build();
}

static void chip(lv_obj_t *parent, const char *label, const char *id, bool on)
{
    os_chip(parent, label, on, C_ACCENT, shelf_cb, (void *)id);
}

static bool on_shelf(int i)
{
    return !s_shelf[0] || strcmp(W.cat.apps[i].category, s_shelf) == 0;
}

/* All, then each shelf that has apps: the catalogue's order, then any it
 * does not list, as they come. */
static void build_chips(lv_obj_t *parent)
{
    lv_obj_t *r = row(parent, OS_CHIP_GAP);
    lv_obj_set_flex_grow(r, 1);
    lv_obj_set_style_pad_ver(r, OS_CHIP_EXT, LV_PART_MAIN);
    lv_obj_set_scrollable(r, true);
    lv_obj_set_scroll_dir(r, LV_DIR_HOR);
    lv_obj_set_scrollbar_mode(r, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_gesture_bubble(r, false);
    chip(r, T(A_ALL), NULL, !s_shelf[0]);
    const char *shown[MAX_APPS + STORE_CAT_SHELVES];
    int n = 0;
    for (int pass = 0; pass < 2; pass++) {
        const int count = pass ? W.cat.count : W.cat.shelf_count;
        for (int k = 0; k < count; k++) {
            const char *id = pass ? W.cat.apps[k].category : W.cat.shelves[k];
            bool used = false;
            bool dup = false;
            for (int i = 0; i < W.cat.count && !used; i++) {
                used = strcmp(W.cat.apps[i].category, id) == 0;
            }
            for (int j = 0; j < n && !dup; j++) {
                dup = strcmp(shown[j], id) == 0;
            }
            if (id[0] && used && !dup) {
                shown[n++] = id;
                chip(r, shelf_name(id), id, strcmp(s_shelf, id) == 0);
            }
        }
    }
}

/* What an install in progress is doing, in a word. */
static int job_word(int job)
{
    if (job == JOB_QUEUED) {
        return A_WAITING;
    }
    return job == JOB_FETCH ? A_DOWNLOADING : A_CHECKING;
}

/* What the right of a row says: a button, a word, or how far it has got. */
static void build_action(lv_obj_t *parent, int i, state_t st)
{
    const int job = atomic_load(&W.job[i]);
    if (job == JOB_QUEUED || job == JOB_FETCH || job == JOB_CHECK) {
        text(parent, T(job_word(job)), &aether_font_20, OS_C_DIM);
        return;
    }
    switch (st) {
    case ST_INSTALL:
    case ST_UPDATE:
        /* One that asks for more opens its page, which says for what. */
        pill(parent, T(st == ST_UPDATE ? A_UPDATE : A_INSTALL), C_ACCENT,
            st == ST_UPDATE && asks_more(&W.cat.apps[i]) ? row_cb : action_cb, (void *)(intptr_t)i);
        break;
    case ST_INSTALLED:
        text(parent, T(A_INSTALLED), &aether_font_20, OS_C_GOOD);
        break;
    default:
        text(parent, T(A_UNSUPPORTED), &aether_font_20, OS_C_DIM);
        break;
    }
}

static void build_row(lv_obj_t *list, int i)
{
    const store_cat_app_t *a = &W.cat.apps[i];
    const int lang = os_i18n_lang();
    char missing[96];
    const state_t st = state_of(i, NULL, 0, missing, sizeof missing);

    lv_obj_t *r = lv_obj_create(list);
    lv_obj_remove_style_all(r);
    lv_obj_set_size(r, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_min_height(r, OS_ROW_MIN, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(r, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(r, 24, LV_PART_MAIN);
    lv_obj_set_style_border_side(r, LV_BORDER_SIDE_BOTTOM, LV_PART_MAIN);
    lv_obj_set_style_border_width(r, 1, LV_PART_MAIN);
    lv_obj_set_style_border_color(r, lv_color_hex(OS_C_BTN), LV_PART_MAIN);
    lv_obj_set_style_bg_color(r, lv_color_hex(OS_C_BTN), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(r, LV_OPA_COVER, LV_STATE_PRESSED);
    lv_obj_add_event_cb(r, row_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    if (st == ST_OTHER_API || st == ST_MISSING) {
        lv_obj_set_style_opa(r, LV_OPA_60, LV_PART_MAIN);
    }

    s_glyph[i] = tile(r, i, 64, &aether_icons_28);

    lv_obj_t *words = column(r, 2);
    lv_obj_set_width(words, 0);
    lv_obj_set_flex_grow(words, 1);
    name_line(text(words, store_cat_name(a, lang), &aether_font_26, OS_C_TEXT));
    char cap[STORE_CAT_DESC + 64];
    if (st == ST_MISSING) {
        snprintf(cap, sizeof cap, "%s: %s", T(A_NEEDS), missing);
    } else if (st == ST_OTHER_API) {
        snprintf(cap, sizeof cap, "%s", T(os_appload_api_old(a->api) ? A_OLDER : A_NEWER));
    } else {
        caption(i, false, cap, sizeof cap);
        const char *d = store_cat_desc(a, lang);
        if (*d) {
            const size_t n = strlen(cap);
            snprintf(cap + n, sizeof cap - n, " · %s", d);
        }
    }
    one_line(text(words, cap, &aether_font_20, OS_C_DIM));
    /* A failure is said whole: it is the one line here that asks for action. */
    if (atomic_load(&W.job[i]) == JOB_FAILED) {
        wrap(words, err_text(atomic_load(&W.err[i])), &aether_font_20, OS_C_BAD);
    }

    build_action(r, i, st);
}

static void build_catalogue(void)
{
    const bool wide = lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL);
    if (s_seen_load == LOAD_BUSY || s_seen_load == LOAD_IDLE) {
        os_loading_page(s_root, T(A_LOADING), NULL, C_ACCENT);
        return;
    }
    if (s_seen_load == LOAD_FAILED) {
        os_chip_retry(os_empty(s_root, err_text(atomic_load(&W.load_err)), NULL), C_ACCENT, retry_cb, NULL);
        return;
    }
    if (W.cat.count == 0) {
        os_empty(s_root, T(A_EMPTY), T(A_EMPTY_HINT));
        return;
    }

    const int updates = updates_count();
    lv_obj_t *head = row(s_root, OS_TOUCH_GAP);
    build_chips(head);
    if (updates && wide) {
        char buf[64];
        snprintf(buf, sizeof buf, "%s (%d)", T(A_UPDATE_ALL), updates);
        pill(head, buf, C_ACCENT, update_all_cb, NULL);
    } else if (updates) {
        lv_obj_t *card = row(s_root, 16);
        lv_obj_set_style_bg_color(card, lv_color_hex(OS_C_CARD), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(card, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_radius(card, 16, LV_PART_MAIN);
        lv_obj_set_style_pad_hor(card, 24, LV_PART_MAIN);
        lv_obj_set_style_pad_ver(card, 8, LV_PART_MAIN);
        char buf[64];
        snprintf(buf, sizeof buf, T(A_UPDATES), updates);
        /* Between words, never inside one: the button takes half the card. */
        lv_obj_t *l = text(card, buf, &aether_font_26, OS_C_TEXT);
        lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_width(l, 0);
        lv_obj_set_flex_grow(l, 1);
        pill(card, T(A_UPDATE_ALL), C_ACCENT, update_all_cb, NULL);
    }

    lv_obj_t *list = column(s_root, 0);
    for (int i = 0; i < W.cat.count; i++) {
        if (on_shelf(i)) {
            build_row(list, i);
        }
    }
}

/* --- the Installed tab ---------------------------------------------------------------- */

/* True while the worker is installing app `id`: it is not removed under it. */
static bool installing(const char *id)
{
    if (atomic_load(&W.load) != LOAD_READY) {
        return false;
    }
    for (int i = 0; i < W.cat.count; i++) {
        if (strcmp(W.cat.apps[i].id, id) == 0) {
            const int job = atomic_load(&W.job[i]);
            return job == JOB_QUEUED || job == JOB_FETCH || job == JOB_CHECK;
        }
    }
    return false;
}

/* The catalogue's version of `id` when it is newer than `have`, else NULL. */
static const char *newer_in_catalogue(const char *id, const char *have)
{
    if (atomic_load(&W.load) != LOAD_READY) {
        return NULL;
    }
    for (int i = 0; i < W.cat.count; i++) {
        if (strcmp(W.cat.apps[i].id, id) == 0) {
            return store_cat_version_cmp(W.cat.apps[i].version, have) > 0 ? W.cat.apps[i].version : NULL;
        }
    }
    return NULL;
}

static int installed_count(void)
{
    int n = 0;
    os_appload_info_t info;
    for (size_t i = 0; i < os_appload_count(); i++) {
        n += os_appload_info(i, &info);
    }
    return n;
}

static void modal_close_cb(lv_event_t *e)
{
    (void)e;
    s_remove_data = NULL;
    os_modal_close();
}

static void remove_cb(lv_event_t *e)
{
    (void)e;
    /* Read before closing: the box is deleted with the modal. */
    const bool data = s_remove_data && lv_obj_has_state(s_remove_data, LV_STATE_CHECKED);
    s_remove_data = NULL;
    os_modal_close();
    s_remove_failed = !os_appload_remove(s_remove_id);
    /* Data only once the app is gone: a failed uninstall keeps both. */
    if (!s_remove_failed && data) {
        s_remove_failed = !os_appload_remove_data(s_remove_id);
    }
    build();
}

static lv_obj_t *modal_button(lv_obj_t *parent, const char *str, uint32_t bg, uint32_t fg, lv_event_cb_t cb)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_size(b, 0, OS_ROW_MIN);
    lv_obj_set_flex_grow(b, 1);
    lv_obj_set_style_radius(b, 16, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_color(b, lv_color_hex(bg), LV_PART_MAIN);
    lv_obj_center(text(b, str, &aether_font_26, fg));
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    return b;
}

static void ask_remove_cb(lv_event_t *e)
{
    const char *id = lv_event_get_user_data(e);
    os_appload_info_t info = {0};
    for (size_t i = 0; i < os_appload_count(); i++) {
        if (os_appload_info(i, &info) && strcmp(info.id, id) == 0) {
            break;
        }
    }
    snprintf(s_remove_id, sizeof s_remove_id, "%s", id);
    lv_obj_t *card = os_modal_open(OS_MODAL_CENTRE);
    lv_obj_set_style_pad_row(card, 16, LV_PART_MAIN);
    char buf[96];
    snprintf(buf, sizeof buf, T(A_UNINSTALL_Q), info.name ? info.name : id);
    wrap(card, buf, &aether_font_32, OS_C_TEXT);
    wrap(card, T(info.packaged ? A_UNINSTALL_HINT : A_UNINSTALL_DEV_HINT), &aether_font_20, OS_C_DIM);
    /* Off by default: what someone made in an app outlives a reinstall
     * unless they say otherwise (os_appdata.h). */
    s_remove_data = NULL;
    if (os_appload_data_exists(id)) {
        s_remove_data = lv_checkbox_create(card);
        lv_checkbox_set_text(s_remove_data, T(A_UNINSTALL_DATA));
        lv_obj_set_width(s_remove_data, lv_pct(100));
        /* A 96 px target with its text in the middle, not at the top. */
        lv_obj_set_style_pad_ver(s_remove_data, (OS_ROW_MIN - 36) / 2, LV_PART_MAIN);
        lv_obj_set_style_text_font(s_remove_data, &aether_font_26, LV_PART_MAIN);
        lv_obj_set_style_text_color(s_remove_data, lv_color_hex(OS_C_TEXT), LV_PART_MAIN);
    }
    lv_obj_t *r = row(card, OS_TOUCH_GAP);
    modal_button(r, T(A_CANCEL), OS_C_BTN, OS_C_LINK, modal_close_cb);
    modal_button(r, T(A_UNINSTALL), OS_C_BAD, OS_C_WHITE, remove_cb);
}

static void build_installed_row(lv_obj_t *list, const os_appload_info_t *info)
{
    lv_obj_t *r = row(list, 24);
    lv_obj_set_style_min_height(r, OS_ROW_MIN, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(r, 8, LV_PART_MAIN);
    lv_obj_set_style_border_side(r, LV_BORDER_SIDE_BOTTOM, LV_PART_MAIN);
    lv_obj_set_style_border_width(r, 1, LV_PART_MAIN);
    lv_obj_set_style_border_color(r, lv_color_hex(OS_C_BTN), LV_PART_MAIN);

    lv_obj_t *t = plain(r);
    lv_obj_set_size(t, 64, 64);
    lv_obj_set_style_radius(t, 16, LV_PART_MAIN);
    lv_obj_set_style_bg_color(t, lv_color_hex(info->color ? info->color : OS_C_LINE), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(t, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_center(os_glyph_create(t, AETHER_SYM_SDCARD, info->icon, &aether_icons_28, OS_C_WHITE));

    lv_obj_t *words = column(r, 2);
    lv_obj_set_width(words, 0);
    lv_obj_set_flex_grow(words, 1);
    name_line(text(words, info->name, &aether_font_26, OS_C_TEXT));
    char cap[96];
    if (!info->packaged) {
        snprintf(cap, sizeof cap, "%s", T(A_DEV_DIR));
    } else {
        char sz[16];
        os_fmt_bytes(sz, sizeof sz, info->size);
        int n = snprintf(cap, sizeof cap, "%s · %s", info->version, sz);
        const char *newer = newer_in_catalogue(info->id, info->version);
        if (newer && n >= 0 && (size_t)n < sizeof cap) {
            char up[48];
            snprintf(up, sizeof up, T(A_UPDATE_TO), newer);
            snprintf(cap + n, sizeof cap - (size_t)n, " · %s", up);
        }
    }
    one_line(text(words, cap, &aether_font_20, OS_C_DIM));

    if (installing(info->id)) {
        text(r, T(A_INSTALLING), &aether_font_20, OS_C_DIM);
    } else {
        lv_obj_t *b = pill(r, T(A_UNINSTALL), OS_C_CARD, ask_remove_cb, (void *)info->id);
        lv_obj_set_style_text_color(lv_obj_get_child(b, 0), lv_color_hex(OS_C_BAD), LV_PART_MAIN);
    }
}

static void build_installed(void)
{
    if (s_remove_failed) {
        wrap(s_root, T(A_ERR_REMOVE), &aether_font_20, OS_C_BAD);
    }
    if (!installed_count()) {
        os_empty(s_root, T(A_NONE_INSTALLED), T(A_NONE_INSTALLED_HINT));
        return;
    }
    lv_obj_t *list = column(s_root, 0);
    os_appload_info_t info;
    for (size_t i = 0; i < os_appload_count(); i++) {
        if (os_appload_info(i, &info)) {
            build_installed_row(list, &info);
        }
    }
}

static void tab_cb(lv_event_t *e)
{
    s_installed_tab = (bool)(intptr_t)lv_event_get_user_data(e);
    s_remove_failed = false;
    build();
}

static void build_tabs(void)
{
    char installed[48];
    snprintf(installed, sizeof installed, T(A_TAB_INSTALLED), installed_count());
    lv_obj_t *tabs = os_tabs(s_root, C_ACCENT);
    os_tab(tabs, T(A_TAB_CATALOG), !s_installed_tab, tab_cb, (void *)(intptr_t)0);
    os_tab(tabs, installed, s_installed_tab, tab_cb, (void *)(intptr_t)1);
}

static void build(void)
{
    if (!s_root) {
        return;
    }
    lv_obj_clean(s_root);
    memset(s_glyph, 0, sizeof s_glyph);
    s_seen_gen = atomic_load(&W.gen);
    s_seen_icons = atomic_load(&W.icon_gen);
    s_seen_load = atomic_load(&W.load);
    build_tabs();
    if (s_installed_tab) {
        build_installed();
    } else {
        build_catalogue();
    }
}

/* --- the detail view ---------------------------------------------------------------- */

static void cancel_cb(lv_event_t *e)
{
    (void)e;
    cancel(s_detail);
}

static void detail_action_cb(lv_event_t *e)
{
    (void)e;
    enqueue(s_detail);
}

static void open_cb(lv_event_t *e)
{
    (void)e;
    os_app_open(W.cat.apps[s_detail].id);
}

static os_fmt_rate_t s_d_rate;

static void bytes_render(void)
{
    if (!s_d_wait || s_detail < 0) {
        return;
    }
    const uint32_t size = W.cat.apps[s_detail].size;
    const uint32_t done = atomic_load(&W.active) == s_detail ? atomic_load(&W.done) : 0;
    char line[96];
    os_fmt_transfer(line, sizeof line, done, size, os_fmt_rate(&s_d_rate, done, esp_timer_get_time()));
    /* Queued or checking: there is no figure to give. */
    const bool moving = size && atomic_load(&W.job[s_detail]) == JOB_FETCH;
    os_loading_update(s_d_wait, moving ? (int)((uint64_t)done * 100u / size) : OS_LOADING_UNKNOWN, NULL, line);
}

static lv_obj_t *wide_button(lv_obj_t *parent, const char *str, bool primary, lv_event_cb_t cb)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_size(b, LV_PCT(100), primary ? OS_TOUCH_COMFY : OS_ROW_MIN);
    lv_obj_set_style_radius(b, 16, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_color(b, lv_color_hex(primary ? C_ACCENT : OS_C_CARD), LV_PART_MAIN);
    lv_obj_center(text(b, str, &aether_font_26, primary ? OS_C_WHITE : OS_C_LINK));
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    return b;
}

/* A heading and one chip a capability, in `absent` where the board lacks it. */
static void cap_chips(const char *title, const char (*caps)[STORE_CAT_WORD], int count, uint32_t absent)
{
    int shown = 0;
    for (int k = 0; k < count; k++) {
        shown += !is_net_cap(caps[k]);
    }
    if (!shown) {
        return;
    }
    text(s_d_root, title, &aether_font_20, OS_C_DIM);
    lv_obj_t *chips = row(s_d_root, 8);
    lv_obj_set_flex_flow(chips, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_row(chips, 8, LV_PART_MAIN);
    for (int k = 0; k < count; k++) {
        if (is_net_cap(caps[k])) {
            continue; /* net_card() says it in words */
        }
        lv_obj_t *c = plain(chips);
        lv_obj_set_size(c, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
        lv_obj_set_style_bg_color(c, lv_color_hex(OS_C_CARD), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(c, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_radius(c, LV_RADIUS_CIRCLE, LV_PART_MAIN);
        lv_obj_set_style_pad_hor(c, 16, LV_PART_MAIN);
        lv_obj_set_style_pad_ver(c, 4, LV_PART_MAIN);
        text(c, caps[k], &aether_font_20, os_appload_cap_present(caps[k]) ? OS_C_TEXT : absent);
    }
}

/* What it may do on the network, one row a thing, marked where the version on
 * the card could not. */
static void net_card(const store_cat_app_t *a)
{
    lv_obj_t *card = NULL;
    for (size_t k = 0; k < NET_CAP_N; k++) {
        if (!names(a, NET_CAPS[k].cap)) {
            continue;
        }
        if (!card) {
            text(s_d_root, T(A_NET_CAN), &aether_font_20, OS_C_DIM);
            card = column(s_d_root, 24);
            lv_obj_set_style_bg_color(card, lv_color_hex(OS_C_CARD), LV_PART_MAIN);
            lv_obj_set_style_bg_opa(card, LV_OPA_COVER, LV_PART_MAIN);
            lv_obj_set_style_radius(card, 12, LV_PART_MAIN);
            lv_obj_set_style_pad_all(card, 24, LV_PART_MAIN);
        }
        const bool guests = strcmp(NET_CAPS[k].cap, "server") == 0;
        lv_obj_t *r = row(card, 24);
        text(r, NET_CAPS[k].icon, &aether_icons_28, guests ? OS_C_WARN : OS_C_DIM);
        lv_obj_t *words = column(r, 2);
        lv_obj_set_width(words, 0);
        lv_obj_set_flex_grow(words, 1);
        wrap(words, T(NET_CAPS[k].title), &aether_font_26, guests ? OS_C_WARN : OS_C_TEXT);
        wrap(words, T(NET_CAPS[k].hint), &aether_font_20, OS_C_DIM);
        if (newly_asks(a, NET_CAPS[k].cap)) {
            text(r, T(A_NEW), &aether_font_20, OS_C_WARN);
        }
    }
}

static void build_detail(void)
{
    if (!s_d_root || s_detail < 0) {
        return;
    }
    lv_obj_clean(s_d_root);
    s_d_wait = NULL;
    const int i = s_detail;
    const store_cat_app_t *a = &W.cat.apps[i];
    const int lang = os_i18n_lang();
    char installed[STORE_CAT_VER];
    char missing[96];
    const state_t st = state_of(i, installed, sizeof installed, missing, sizeof missing);
    const int job = atomic_load(&W.job[i]);

    lv_obj_t *head = row(s_d_root, 24);
    s_d_glyph = tile(head, i, 112, &aether_icons_40);
    lv_obj_t *words = column(head, 4);
    lv_obj_set_width(words, 0);
    lv_obj_set_flex_grow(words, 1);
    wrap(words, store_cat_name(a, lang), &aether_font_32, OS_C_TEXT);
    char cap[96];
    caption(i, true, cap, sizeof cap);
    wrap(words, cap, &aether_font_20, OS_C_DIM);

    const char *d = store_cat_desc(a, lang);
    if (*d) {
        wrap(s_d_root, d, &aether_font_26, OS_C_TEXT);
    }
    cap_chips(T(A_NEEDS), a->requires, a->requires_count, OS_C_BAD);
    cap_chips(T(A_USES), a->uses, a->uses_count, OS_C_DIM);
    net_card(a);
    if (installed[0]) {
        char buf[48];
        snprintf(buf, sizeof buf, T(A_INSTALLED_V), installed);
        text(s_d_root, buf, &aether_font_20, OS_C_DIM);
    }
    if (job == JOB_FAILED) {
        wrap(s_d_root, err_text(atomic_load(&W.err[i])), &aether_font_20, OS_C_BAD);
    }

    if (job == JOB_QUEUED || job == JOB_FETCH || job == JOB_CHECK) {
        s_d_wait = os_loading_row(s_d_root, T(job_word(job)), "", C_ACCENT);
        bytes_render();
        if (job != JOB_CHECK) {
            wide_button(s_d_root, T(A_CANCEL), false, cancel_cb);
        }
    } else if (st == ST_INSTALL || st == ST_UPDATE) {
        if (st == ST_UPDATE && asks_more(a)) {
            wrap(s_d_root, T(A_ASKS_MORE), &aether_font_20, OS_C_WARN);
        }
        wide_button(s_d_root, T(st == ST_UPDATE ? A_UPDATE : A_INSTALL), true, detail_action_cb);
    } else if (st == ST_INSTALLED) {
        wide_button(s_d_root, T(A_OPEN), true, open_cb);
    } else {
        char buf[STORE_CAT_DESC];
        if (st == ST_MISSING) {
            snprintf(buf, sizeof buf, "%s: %s", T(A_NEEDS), missing);
        } else {
            snprintf(buf, sizeof buf, "%s", T(os_appload_api_old(W.cat.apps[i].api) ? A_OLDER : A_NEWER));
        }
        wrap(s_d_root, buf, &aether_font_26, OS_C_DIM);
    }
    wrap(s_d_root, T(A_SIGNED), &aether_font_20, OS_C_DIM);
}

static void detail_create(lv_obj_t *root)
{
    s_d_root = root;
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_hor(root, 32, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(root, 24, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 24, LV_PART_MAIN);
    lv_obj_set_scrollable(root, true);
    lv_obj_set_scroll_dir(root, LV_DIR_VER);
    build_detail();
}

static void detail_destroy(void)
{
    s_d_root = s_d_wait = s_d_glyph = NULL;
    s_detail = -1;
}

static void open_detail(int i)
{
    s_detail = i;
    const os_view_t v = {.on_create = detail_create, .on_destroy = detail_destroy};
    os_view_push(&v);
}

/* --- the app ------------------------------------------------------------------------- */

static void tick(lv_timer_t *t)
{
    (void)t;
    const int load = atomic_load(&W.load);
    const int gen = atomic_load(&W.gen);
    if (load != s_seen_load || gen != s_seen_gen) {
        build();
        build_detail();
        return;
    }
    const int icons = atomic_load(&W.icon_gen);
    if (icons != s_seen_icons) {
        s_seen_icons = icons;
        for (int i = 0; i < W.cat.count; i++) {
            if (atomic_load(&W.icon_ok[i])) {
                if (s_glyph[i]) {
                    os_glyph_set(s_glyph[i], AETHER_SYM_SDCARD, &W.icon[i]);
                }
                if (s_detail == i && s_d_glyph) {
                    os_glyph_set(s_d_glyph, AETHER_SYM_SDCARD, &W.icon[i]);
                }
            }
        }
    }
    bytes_render();
}

static bool s_wide;

/* Rotation, not every size change: the list's own growth raises this too. */
static void on_resize(lv_event_t *e)
{
    (void)e;
    const bool wide = lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL);
    if (wide != s_wide) {
        s_wide = wide;
        build();
    }
}

static void on_create(lv_obj_t *root)
{
    s_root = root;
    s_shelf[0] = '\0';
    s_installed_tab = false;
    s_remove_failed = false;
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_hor(root, 32, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(root, 16, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 16, LV_PART_MAIN);
    lv_obj_set_scrollable(root, true);
    lv_obj_set_scroll_dir(root, LV_DIR_VER);
    s_wide = lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL);
    lv_obj_add_event_cb(root, on_resize, LV_EVENT_SIZE_CHANGED, NULL);
    worker_start();
    /* A fresh catalogue each visit, unless an install is still using this
     * one: its indices are the queue's. */
    if (W.started && !busy()) {
        request_load();
    }
    build();
    s_tick = lv_timer_create(tick, 200, NULL);
}

static void on_destroy(void)
{
    os_modal_close();
    if (s_tick) {
        lv_timer_delete(s_tick);
        s_tick = NULL;
    }
    s_root = NULL;
    memset(s_glyph, 0, sizeof s_glyph);
}

static void on_resume(void)
{
    build();
}

static const os_app_t STORE_APP = {
    .id = "store",
    .name = app_name,
    .icon = AETHER_SYM_STORE,
    .color = 0x1f6feb,
    /* Not needs_internet: what is installed is listed and removed offline. */
    .needs_sd = true,
    .on_create = on_create,
    .on_destroy = on_destroy,
    .on_resume = on_resume,
};

void app_store_register(void)
{
    os_app_register(&STORE_APP);
}
