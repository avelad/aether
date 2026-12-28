/*
 * os_appload — see the header.
 *
 * Each app on the card gets a slot holding its manifest, icon and an os_app_t
 * whose callbacks are this file's proxies. os_core takes a name() and a
 * present() with no arguments, so those come from a fixed bank of one-line
 * functions, one per slot; the other callbacks find the slot through
 * os_app_current(), which os_core sets before on_create.
 *
 * Order of teardown is the point of the proxies: the app's on_destroy runs
 * first, then its root's children are deleted while its code is still there
 * to receive their delete events, then the tracker releases what is left
 * (tasks first), and only then is the code unloaded.
 */
#include "os_appload.h"

#include <dirent.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <sys/stat.h>

#include "aether_font.h"
#include "aether_icons.h"
#include "board.h"
#include "esp_log.h"
#include "esp_system.h"
#include "image_decode.h"
#include "lvgl.h"
#include "nvs.h"
#include "os_core.h"
#include "os_empty.h"
#include "os_i18n.h"
#include "os_notify.h"
#include "os_appdata.h"
#include "os_fm.h"
#include "os_http.h"
#include "os_location.h"
#include "os_net.h"
#include "os_palette.h"
#include "os_storage.h"
#include "os_svc.h"

#include "aeapp.h"
#include "appload_data.h"
#include "appload_keys.inc"
#include "appload_net.h"
#include "appload_private.h"
#include "os_appload_i18n_A.inc"

static const char *TAG = "appload";

#define MANIFEST_MAX  8192
#define ICON_MAX      96 /* px, each side */
#define ICON_FILE_MAX (64 * 1024)
#define SETTLE_MS     5000 /* an app that has run this long did not crash opening */
#define NVS_NS        "appload"
#define NVS_OPENING   "opening"
#define NVS_PAUSED    "paused"

/* An app is a signed package, /sdcard/apps/<id>.aeapp, or -- while it is
 * being written -- a development directory, /sdcard/apps/<id>/, unsigned. */
typedef struct {
    bool unknown_cap; /* requires a capability this firmware does not know */
    bool packaged;
    bool gone;        /* no longer on the card: off Home until it comes back */
    bool seen;        /* found by the scan in progress */
    appload_manifest_t m;
    os_app_t app;
    char path[sizeof APPLOAD_ROOT + APPLOAD_ID_MAX + sizeof ".aeapp"];
    uint32_t code_offset, code_size; /* in a package; 0, 0 for a directory */
    uint32_t icon_offset, icon_size; /* in a package; icon_size 0: none */
    lv_image_dsc_t icon;
    image_bitmap_t icon_px;
} slot_t;

/* The longest entry name a slot's path holds: an id (scan_entry() refuses a
 * longer one) and ".aeapp". As a precision, it also tells GCC so. */
#define ENTRY_NAME_MAX ((int)(APPLOAD_ID_MAX - 1 + sizeof ".aeapp" - 1))

/* One slot per app on the card, however many there are. Each is its own
 * allocation because os_core keeps a pointer to the os_app_t inside it. */
static slot_t **s_slots;
static size_t s_count;
static size_t s_cap;
/* Paused ids, NUL-separated, as stored in NVS. */
static char *s_paused;
static size_t s_paused_len;

/* The app that is open, if one from the card is. */
static struct {
    slot_t *slot;
    const aether_app_t *app;
    lv_obj_t *root;
    lv_timer_t *settle;
} s_run;

static const char *T(int id)
{
    const char *s = A_STR[os_i18n_lang()][id];
    return s ? s : A_STR[OS_LANG_EN][id];
}

/* --- safe mode ------------------------------------------------------------ */

static void opening_set(const char *id)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    if (id) {
        nvs_set_str(h, NVS_OPENING, id);
    } else {
        nvs_erase_key(h, NVS_OPENING);
    }
    nvs_commit(h);
    nvs_close(h);
}

static void paused_save(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    if (s_paused_len) {
        nvs_set_blob(h, NVS_PAUSED, s_paused, s_paused_len);
    } else {
        nvs_erase_key(h, NVS_PAUSED);
    }
    nvs_commit(h);
    nvs_close(h);
}

bool os_appload_paused(const char *id)
{
    for (size_t off = 0; off < s_paused_len; off += strlen(s_paused + off) + 1) {
        if (strcmp(s_paused + off, id) == 0) {
            return true;
        }
    }
    return false;
}

static void paused_add(const char *id)
{
    const size_t n = strlen(id) + 1;
    if (os_appload_paused(id)) {
        return;
    }
    char *grown = realloc(s_paused, s_paused_len + n);
    if (!grown) {
        return;
    }
    s_paused = grown;
    memcpy(s_paused + s_paused_len, id, n);
    s_paused_len += n;
    paused_save();
}

static void paused_remove(const char *id)
{
    for (size_t off = 0; off < s_paused_len;) {
        const size_t n = strlen(s_paused + off) + 1;
        if (strcmp(s_paused + off, id) == 0) {
            memmove(s_paused + off, s_paused + off + n, s_paused_len - off - n);
            s_paused_len -= n;
            paused_save();
            return;
        }
        off += n;
    }
}

/* What the last boot left: the id of an app that was opening when it ended,
 * paused if the device restarted itself (a crash), not if it was switched off. */
static void safe_mode_boot(char *crashed, size_t cap)
{
    crashed[0] = '\0';
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    size_t len = 0;
    if (nvs_get_blob(h, NVS_PAUSED, NULL, &len) == ESP_OK && len > 0) {
        s_paused = malloc(len);
        if (s_paused && nvs_get_blob(h, NVS_PAUSED, s_paused, &len) == ESP_OK && s_paused[len - 1] == '\0') {
            s_paused_len = len;
        }
    }
    char id[APPLOAD_ID_MAX];
    len = sizeof id;
    if (nvs_get_str(h, NVS_OPENING, id, &len) == ESP_OK) {
        nvs_erase_key(h, NVS_OPENING);
        nvs_commit(h);
        const esp_reset_reason_t why = esp_reset_reason();
        if (why == ESP_RST_PANIC || why == ESP_RST_INT_WDT || why == ESP_RST_TASK_WDT || why == ESP_RST_WDT) {
            strlcpy(crashed, id, cap);
        }
    }
    nvs_close(h);
    if (crashed[0]) {
        ESP_LOGW(TAG, "%s restarted the device while opening: paused", crashed);
        paused_add(crashed);
    }
}

/* --- screens -------------------------------------------------------------- */

static const char *slot_name(const slot_t *s)
{
    const char *n = s->m.name[os_i18n_lang()];
    return n[0] ? n : s->m.name[OS_LANG_EN];
}

static void cant_open(lv_obj_t *root, const slot_t *s, const char *why)
{
    char title[96];
    snprintf(title, sizeof title, T(A_CANT_OPEN), slot_name(s));
    os_empty(root, title, why);
}

static void start(slot_t *s, lv_obj_t *root);

static void open_anyway_cb(lv_event_t *e)
{
    slot_t *s = lv_event_get_user_data(e);
    lv_obj_t *root = s_run.root;
    paused_remove(s->m.id);
    lv_obj_clean(root);
    start(s, root);
}

static void paused_screen(slot_t *s, lv_obj_t *root)
{
    char title[96];
    snprintf(title, sizeof title, T(A_PAUSED), slot_name(s));
    lv_obj_t *box = os_empty(root, title, T(A_PAUSED_HINT));
    lv_obj_t *b = lv_button_create(box);
    lv_obj_set_height(b, 96);
    lv_obj_set_style_pad_hor(b, 32, LV_PART_MAIN);
    lv_obj_set_style_radius(b, 20, LV_PART_MAIN);
    lv_obj_set_style_bg_color(b, lv_color_hex(OS_C_BTN), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(b, open_anyway_cb, LV_EVENT_CLICKED, s);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, T(A_OPEN_ANYWAY));
    lv_obj_set_style_text_font(l, &aether_font_26, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, lv_color_hex(OS_C_TEXT), LV_PART_MAIN);
    lv_obj_center(l);
}

/* --- load and unload ------------------------------------------------------- */

static void settle_cb(lv_timer_t *t)
{
    (void)t;
    s_run.settle = NULL;
    opening_set(NULL);
}

static bool api_ok(uint32_t api)
{
    return (api >> 16) == (appload_api_version >> 16) && (api & 0xffff) <= (appload_api_version & 0xffff);
}

static void other_api(lv_obj_t *root, const slot_t *s, uint32_t api)
{
    char why[192];
    /* Another major either way: an app of an older one needs its own update. */
    const int key = os_appload_api_old(api) ? A_OLDER : A_NEWER;
    snprintf(why, sizeof why, T(key), (unsigned)(api >> 16), (unsigned)(api & 0xffff), appload_api_version >> 16,
        appload_api_version & 0xffff);
    cant_open(root, s, why);
}

/* The keys in trusted_keys.txt; in the simulator, also those named in
 * AETHER_SIM_APP_KEYS (hex, comma-separated), so tests can sign packages. */
static const uint8_t (*trusted_keys(size_t *count))[AEAPP_KEY]
{
#ifdef ESP_PLATFORM
    *count = APPLOAD_TRUSTED_COUNT;
    return APPLOAD_TRUSTED;
#else
    static uint8_t keys[APPLOAD_TRUSTED_COUNT + 8][AEAPP_KEY];
    static size_t n;
    if (!n) {
        memcpy(keys, APPLOAD_TRUSTED, APPLOAD_TRUSTED_COUNT * sizeof keys[0]);
        n = APPLOAD_TRUSTED_COUNT;
        const char *env = getenv("AETHER_SIM_APP_KEYS");
        while (env && strlen(env) >= 2 * AEAPP_KEY && n < sizeof keys / sizeof keys[0]) {
            for (int i = 0; i < AEAPP_KEY; i++) {
                unsigned b = 0;
                sscanf(env + 2 * i, "%2x", &b);
                keys[n][i] = (uint8_t)b;
            }
            n++;
            env = strchr(env, ',');
            env = env ? env + 1 : NULL;
        }
    }
    *count = n;
    return (const uint8_t (*)[AEAPP_KEY])keys;
#endif
}

/* A package's signature, checked each time it opens: the card can be written
 * by anything between one open and the next. */
static bool signature_ok(lv_obj_t *root, const slot_t *s)
{
    FILE *f = fopen(s->path, "rb");
    aeapp_t pkg;
    aeapp_err_t err = f ? aeapp_open(&pkg, f) : AEAPP_E_IO;
    if (err == AEAPP_OK) {
        size_t n = 0;
        const uint8_t (*keys)[AEAPP_KEY] = trusted_keys(&n);
        err = aeapp_verify(&pkg, keys, n);
    }
    if (f) {
        fclose(f);
    }
    if (err == AEAPP_OK) {
        return true;
    }
    ESP_LOGW(TAG, "%s: signature check failed (%d)", s->path, (int)err);
    int why = A_BROKEN;
    if (err == AEAPP_E_UNTRUSTED) {
        why = A_UNTRUSTED;
    } else if (err == AEAPP_E_SIGNATURE) {
        why = A_TAMPERED;
    }
    cant_open(root, s, T(why));
    return false;
}

static void start(slot_t *s, lv_obj_t *root)
{
    if (!api_ok(s->m.api)) {
        other_api(root, s, s->m.api);
        return;
    }
    if (s->packaged && !signature_ok(root, s)) {
        return;
    }
    opening_set(s->m.id);
    appload_track_begin();
    const aether_app_t *app = NULL;
    char missing[48] = "";
    char code[sizeof s->path + 16]; /* the directory and "/app.elf" */
    if (!s->packaged) {
        snprintf(code, sizeof code, "%s/%s", s->path, APPLOAD_BINARY);
    }
    const appload_err_t err = appload_backend_load(s->packaged ? s->path : code, s->code_offset, s->code_size, &app,
        missing, sizeof missing);
    if (err == APPLOAD_OK && !api_ok(app->api)) {
        const uint32_t api = app->api;
        appload_track_end(NULL);
        appload_backend_unload();
        opening_set(NULL);
        other_api(root, s, api);
        return;
    }
    if (err != APPLOAD_OK || !app->on_create) {
        appload_track_end(NULL);
        appload_backend_unload();
        opening_set(NULL);
        char why[160];
        if (err == APPLOAD_E_MISSING) {
            snprintf(why, sizeof why, T(A_MISSING), missing);
        } else {
            strlcpy(why, T(err == APPLOAD_E_MEMORY ? A_MEMORY : A_BROKEN), sizeof why);
        }
        cant_open(root, s, why);
        return;
    }
    s_run.app = app;
    s_run.settle = lv_timer_create(settle_cb, SETTLE_MS, NULL);
    lv_timer_set_repeat_count(s_run.settle, 1);
    app->on_create(root);
    appload_serving_begin();
}

static slot_t *current_slot(void)
{
    const char *id = os_app_current();
    for (size_t i = 0; i < s_count; i++) {
        if (strcmp(s_slots[i]->m.id, id) == 0) {
            return s_slots[i];
        }
    }
    return NULL;
}

static void proxy_create(lv_obj_t *root)
{
    slot_t *s = current_slot();
    if (!s) {
        return;
    }
    s_run.slot = s;
    s_run.root = root;
    s_run.app = NULL;
    if (os_appload_paused(s->m.id)) {
        paused_screen(s, root);
        return;
    }
    start(s, root);
}

static void proxy_destroy(void)
{
    const aether_app_t *app = s_run.app;
    if (app) {
        if (app->on_destroy) {
            app->on_destroy();
        }
        /* Children first, while their delete handlers still exist. */
        if (s_run.root) {
            lv_obj_clean(s_run.root);
        }
        appload_serving_end();
        os_location_stop();
        os_http_stop();
        os_net_ping_stop();
        os_fm_stop();
        appload_leftovers_t left;
        appload_track_end(&left);
        if (left.tasks || left.timers || left.asyncs || left.objects || left.files || left.queues ||
            left.wake_locks || left.radios || left.sockets || left.tls || left.requests || left.blocks) {
            ESP_LOGW(TAG,
                "%s left %u tasks, %u timers, %u async calls, %u objects, %u files, %u queues, "
                "%u wake locks, %u radio sessions, %u sockets, %u TLS connections, %u requests, "
                "%u blocks (%u bytes): released",
                s_run.slot->m.id, left.tasks, left.timers, left.asyncs, left.objects, left.files, left.queues,
                left.wake_locks, left.radios, left.sockets, left.tls, left.requests,
                left.blocks, (unsigned)left.block_bytes);
        }
        appload_backend_unload();
        /* Last, with every radio session closed: Wi-Fi wants the same chip. */
        os_radio_resume();
    }
    if (s_run.settle) {
        lv_timer_delete(s_run.settle);
        s_run.settle = NULL;
        opening_set(NULL);
    }
    s_run.app = NULL;
    s_run.slot = NULL;
    s_run.root = NULL;
}

static void proxy_resume(void)
{
    if (s_run.app && s_run.app->on_resume) {
        s_run.app->on_resume();
    }
}

static void proxy_home(void)
{
    if (s_run.app && s_run.app->on_home) {
        s_run.app->on_home();
    }
}

static bool proxy_back(void)
{
    return s_run.app && s_run.app->on_back && s_run.app->on_back();
}

/* --- what os_core asks of a slot ------------------------------------------ */

static const slot_t *slot_of(const os_app_t *app)
{
    return (const slot_t *)((const char *)app - offsetof(slot_t, app));
}

static const char *slot_name_for(const os_app_t *app)
{
    return slot_name(slot_of(app));
}

static bool slot_present_for(const os_app_t *app)
{
    const slot_t *s = slot_of(app);
    if (s->unknown_cap || s->gone) {
        return false;
    }
    for (int k = 0; k < s->m.requires_count; k++) {
        if (!appload_cap_present(s->m.requires[k])) {
            return false;
        }
    }
    return true;
}

/* --- scanning the card ------------------------------------------------------ */

static char *read_text(const char *path, size_t max)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        return NULL;
    }
    char *buf = malloc(max + 1);
    const size_t n = buf ? fread(buf, 1, max + 1, f) : 0;
    fclose(f);
    if (!buf || n > max) {
        free(buf);
        return NULL;
    }
    buf[n] = '\0';
    return buf;
}

/* A 96-px icon decodes in a few milliseconds; at boot, before Home is drawn,
 * that is cheaper than drawing Home twice. */
static void load_icon(slot_t *s)
{
    char path[sizeof s->path + 16];
    if (s->packaged) {
        if (!s->icon_size) {
            return;
        }
        strlcpy(path, s->path, sizeof path);
    } else {
        snprintf(path, sizeof path, "%s/icon.png", s->path);
    }
    const image_file_options_t opt = {
        .offset = s->icon_offset,
        .length = s->icon_size,
        .encoded_limit = ICON_FILE_MAX,
        .source_width = ICON_MAX,
        .source_height = ICON_MAX,
        .png_format = IMAGE_DECODE_ARGB8888,
    };
    if (!image_decode_file(path, &opt, &s->icon_px) || s->icon_px.format != IMAGE_DECODE_ARGB8888) {
        image_bitmap_free(&s->icon_px);
        return;
    }
    s->icon = (lv_image_dsc_t){
        .header = {
            .magic = LV_IMAGE_HEADER_MAGIC,
            .cf = LV_COLOR_FORMAT_ARGB8888,
            .w = s->icon_px.width,
            .h = s->icon_px.height,
            .stride = s->icon_px.stride,
        },
        .data_size = s->icon_px.bytes,
        .data = s->icon_px.pixels,
    };
    s->app.icon_img = &s->icon;
}

static int by_id(const void *a, const void *b)
{
    return strcmp((*(slot_t *const *)a)->m.id, (*(slot_t *const *)b)->m.id);
}

/* A development directory: manifest.json and the code, unsigned. */
static bool scan_directory(slot_t *s, const char *name)
{
    snprintf(s->path, sizeof s->path, "%s/%.*s", APPLOAD_ROOT, ENTRY_NAME_MAX, name);
    char path[sizeof s->path + 16];
    snprintf(path, sizeof path, "%s/manifest.json", s->path);
    char *json = read_text(path, MANIFEST_MAX);
    char err[64] = "unreadable";
    const bool ok = json && appload_manifest_parse(json, &s->m, err, sizeof err);
    free(json);
    if (!ok) {
        ESP_LOGW(TAG, "%s: %s", path, err);
        return false;
    }
    struct stat st;
    snprintf(path, sizeof path, "%s/%s", s->path, APPLOAD_BINARY);
    if (strcmp(s->m.id, name) != 0 || stat(path, &st) != 0) {
        ESP_LOGW(TAG, "%s: id is not the directory's name, or no %s", s->path, APPLOAD_BINARY);
        return false;
    }
    return true;
}

/* A package: its manifest and where its code and icon are. The signature is
 * checked when it opens, not here -- that reads the whole file. */
static bool scan_package(slot_t *s, const char *name, size_t id_len)
{
    snprintf(s->path, sizeof s->path, "%s/%.*s", APPLOAD_ROOT, ENTRY_NAME_MAX, name);
    FILE *f = fopen(s->path, "rb");
    aeapp_t pkg;
    aeapp_entry_t e;
    char err[64] = "not a package";
    char *json = NULL;
    bool ok = f && aeapp_open(&pkg, f) == AEAPP_OK && aeapp_find(&pkg, "manifest.json", &e) &&
              (json = aeapp_read(&pkg, &e, MANIFEST_MAX)) != NULL && appload_manifest_parse(json, &s->m, err, sizeof err);
    free(json);
    if (ok && (strlen(s->m.id) != id_len || strncmp(s->m.id, name, id_len) != 0)) {
        strlcpy(err, "id is not the file's name", sizeof err);
        ok = false;
    }
    if (ok && !aeapp_find(&pkg, APPLOAD_BINARY, &e)) {
        snprintf(err, sizeof err, "no %s", APPLOAD_BINARY);
        ok = false;
    }
    if (ok) {
        s->packaged = true;
        s->code_offset = e.offset;
        s->code_size = e.size;
        if (aeapp_find(&pkg, "icon.png", &e)) {
            s->icon_offset = e.offset;
            s->icon_size = e.size;
        }
    }
    if (f) {
        fclose(f);
    }
    if (!ok) {
        ESP_LOGW(TAG, "%s: %s", s->path, err);
    }
    return ok;
}

static slot_t *slot_find(const char *id)
{
    for (size_t i = 0; i < s_count; i++) {
        if (strcmp(s_slots[i]->m.id, id) == 0) {
            return s_slots[i];
        }
    }
    return NULL;
}

static bool slots_grow(void)
{
    if (s_count < s_cap) {
        return true;
    }
    const size_t cap = s_cap ? s_cap * 2 : 16;
    slot_t **grown = realloc(s_slots, cap * sizeof *grown);
    if (!grown) {
        return false;
    }
    s_slots = grown;
    s_cap = cap;
    return true;
}

static void slot_caps(slot_t *s)
{
    s->unknown_cap = false;
    s->app.needs_gps = s->app.wants_gps = s->app.needs_internet = false;
    for (int k = 0; k < s->m.requires_count; k++) {
        const char *cap = s->m.requires[k];
        if (!appload_cap_known(cap)) {
            ESP_LOGW(TAG, "%s requires \"%s\", unknown here: hidden", s->m.id, cap);
            s->unknown_cap = true;
        }
        s->app.needs_gps |= strcmp(cap, "gps") == 0;
        /* The gate asks for an address, which is what the three stand on. */
        s->app.needs_internet |= strcmp(cap, "internet") == 0 || strcmp(cap, "lan") == 0 || strcmp(cap, "server") == 0;
    }
    /* A name this firmware does not know is nothing the app cannot do without. */
    for (int k = 0; k < s->m.uses_count; k++) {
        s->app.wants_gps |= !s->app.needs_gps && strcmp(s->m.uses[k], "gps") == 0;
    }
}

static void register_slot(slot_t *s)
{
    s->app = (os_app_t){
        .id = s->m.id,
        .name_for = slot_name_for,
        .icon = AETHER_SYM_SDCARD, /* until icon.png decodes */
        .color = s->m.color,
        .needs_sd = true,
        .present_for = slot_present_for,
        .on_create = proxy_create,
        .on_destroy = proxy_destroy,
        .on_resume = proxy_resume,
        .on_home = proxy_home,
        .on_back = proxy_back,
    };
    slot_caps(s);
    load_icon(s);
    os_app_register(&s->app);
}

/* A registered app whose files changed on the card: take the new manifest,
 * code location and icon, keeping the os_app_t that os_core points at. */
static void slot_update(slot_t *s, const slot_t *fresh)
{
    image_bitmap_t old_px = s->icon_px;
    s->packaged = fresh->packaged;
    s->m = fresh->m;
    memcpy(s->path, fresh->path, sizeof s->path);
    s->code_offset = fresh->code_offset;
    s->code_size = fresh->code_size;
    s->icon_offset = fresh->icon_offset;
    s->icon_size = fresh->icon_size;
    s->app.color = s->m.color;
    slot_caps(s);
    memset(&s->icon_px, 0, sizeof s->icon_px);
    s->app.icon_img = NULL;
    load_icon(s);
    /* Nothing keeps the old pixels: LVGL's image cache is off
     * (LV_CACHE_DEF_SIZE 0), so a redraw reads s->icon as it is now. */
    image_bitmap_free(&old_px);
}

/* One entry of /sdcard/apps into *s: a package or a development directory. */
static bool scan_entry(slot_t *s, const char *name)
{
    const size_t len = strlen(name);
    const bool package = len > 6 && strcmp(name + len - 6, ".aeapp") == 0;
    if (name[0] == '.' || (package ? len - 6 : len) >= APPLOAD_ID_MAX) {
        return false;
    }
    memset(s, 0, sizeof *s);
    return package ? scan_package(s, name, len - 6) : scan_directory(s, name);
}

/* Reads the card into the slots. At boot (`live` false) it only collects
 * them, sorted, for os_appload_init() to register. Afterwards it registers
 * an app that is new, updates one that changed and takes one that went away
 * off Home; the app that is open is left as it is until it closes. A package
 * and a directory with one id: the package, which is signed. */
static void scan(bool live)
{
    DIR *d = opendir(APPLOAD_ROOT);
    const struct dirent *e;
    slot_t *t = NULL;
    while (d && (e = readdir(d)) != NULL) {
        if (!t) {
            t = calloc(1, sizeof *t);
        }
        if (!t) {
            ESP_LOGE(TAG, "no memory for more apps");
            break;
        }
        if (!scan_entry(t, e->d_name)) {
            continue;
        }
        const os_app_t *taken = os_app_find(t->m.id);
        if (taken && taken->present_for != slot_present_for) {
            ESP_LOGW(TAG, "%s: id taken by a built-in app", t->m.id);
            continue;
        }
        slot_t *s = slot_find(t->m.id);
        if (s) {
            if (s->seen && (!t->packaged || s->packaged)) {
                ESP_LOGW(TAG, "%s: both a package and a directory; opening the package", t->m.id);
                continue;
            }
            s->seen = true;
            s->gone = false;
            if (s != s_run.slot) {
                slot_update(s, t);
            }
            continue;
        }
        if (!slots_grow()) {
            ESP_LOGE(TAG, "no memory for more apps");
            break;
        }
        t->seen = true;
        s_slots[s_count++] = t;
        if (live) {
            register_slot(t);
        }
        t = NULL;
    }
    free(t); /* the last one, if it was refused */
    if (d) {
        closedir(d);
    }
    for (size_t i = 0; i < s_count; i++) {
        if (!s_slots[i]->seen && s_slots[i] != s_run.slot) {
            s_slots[i]->gone = true;
        }
        s_slots[i]->seen = false;
    }
    if (!live) {
        qsort(s_slots, s_count, sizeof s_slots[0], by_id);
    }
}

void os_appload_init(void)
{
    char crashed[APPLOAD_ID_MAX];
    safe_mode_boot(crashed, sizeof crashed);
    if (!board_sd_mounted()) {
        return;
    }
    scan(false);
    for (size_t i = 0; i < s_count; i++) {
        register_slot(s_slots[i]);
    }
    ESP_LOGI(TAG, "%u apps on the card (API %u.%u, %u names)", (unsigned)s_count, appload_api_version >> 16,
        appload_api_version & 0xffff, appload_api_count);
    for (size_t i = 0; crashed[0] && i < s_count; i++) {
        if (strcmp(s_slots[i]->m.id, crashed) == 0) {
            char title[96];
            snprintf(title, sizeof title, T(A_PAUSED), slot_name(s_slots[i]));
            os_notify_post(crashed, OS_NOTE_WARN, title, T(A_PAUSED_HINT));
        }
    }
}

size_t os_appload_count(void)
{
    return s_count;
}

size_t os_appload_describe(char *out, size_t cap)
{
    size_t k = (size_t)snprintf(out, cap, "\"api\":\"%u.%u\",\"caps\":", appload_api_version >> 16,
        appload_api_version & 0xffff);
    if (k < cap) {
        k += appload_caps_json(out + k, cap - k);
    }
    return k < cap ? k : cap - 1;
}

void os_appload_rescan(void)
{
    if (!board_sd_mounted()) {
        return;
    }
    scan(true);
    size_t on_card = 0;
    for (size_t i = 0; i < s_count; i++) {
        on_card += !s_slots[i]->gone;
    }
    ESP_LOGI(TAG, "card read again: %u apps", (unsigned)on_card);
    if (strcmp(os_app_current(), "launcher") == 0) {
        os_app_reload();
    }
}

bool os_appload_names(const char *id, const char *cap)
{
    const slot_t *s = slot_find(id);
    if (!s || s->gone) {
        return false;
    }
    for (int k = 0; k < s->m.requires_count; k++) {
        if (strcmp(s->m.requires[k], cap) == 0) {
            return true;
        }
    }
    for (int k = 0; k < s->m.uses_count; k++) {
        if (strcmp(s->m.uses[k], cap) == 0) {
            return true;
        }
    }
    return false;
}

bool os_appload_requires(const os_app_t *app, const char *cap)
{
    if (!app || app->present_for != slot_present_for) {
        return false;
    }
    const slot_t *s = slot_of(app);
    for (int k = 0; k < s->m.requires_count; k++) {
        if (strcmp(s->m.requires[k], cap) == 0) {
            return true;
        }
    }
    return false;
}

/* --- for a store ------------------------------------------------------------ */

os_appload_pkg_t os_appload_check(const char *path, const char *id)
{
    FILE *f = fopen(path, "rb");
    aeapp_t pkg;
    aeapp_entry_t e;
    aeapp_err_t err = f ? aeapp_open(&pkg, f) : AEAPP_E_IO;
    if (err == AEAPP_OK) {
        size_t n = 0;
        const uint8_t (*keys)[AEAPP_KEY] = trusted_keys(&n);
        err = aeapp_verify(&pkg, keys, n);
    }
    os_appload_pkg_t r = OS_APPLOAD_PKG_OK;
    if (err == AEAPP_E_UNTRUSTED) {
        r = OS_APPLOAD_PKG_UNTRUSTED;
    } else if (err == AEAPP_E_SIGNATURE) {
        r = OS_APPLOAD_PKG_TAMPERED;
    } else if (err != AEAPP_OK) {
        r = OS_APPLOAD_PKG_BROKEN;
    }
    if (r == OS_APPLOAD_PKG_OK) {
        appload_manifest_t *m = malloc(sizeof *m);
        char *json = m && aeapp_find(&pkg, "manifest.json", &e) ? aeapp_read(&pkg, &e, MANIFEST_MAX) : NULL;
        char why[64];
        if (!json || !appload_manifest_parse(json, m, why, sizeof why) || !aeapp_find(&pkg, APPLOAD_BINARY, &e)) {
            r = OS_APPLOAD_PKG_BROKEN;
        } else if (strcmp(m->id, id) != 0) {
            r = OS_APPLOAD_PKG_OTHER_ID;
        }
        free(json);
        free(m);
    }
    if (f) {
        fclose(f);
    }
    if (r != OS_APPLOAD_PKG_OK) {
        ESP_LOGW(TAG, "%s: not installable as %s (%d)", path, id, (int)r);
    }
    return r;
}

bool os_appload_installed(const char *id, char *version, size_t cap)
{
    const slot_t *s = slot_find(id);
    if (!s || s->gone) {
        return false;
    }
    if (version && cap) {
        strlcpy(version, s->m.version, cap);
    }
    return true;
}

bool os_appload_api_ok(uint32_t api)
{
    return api_ok(api);
}

bool os_appload_api_old(uint32_t api)
{
    return (api >> 16) < (appload_api_version >> 16);
}

bool os_appload_cap_present(const char *cap)
{
    return appload_cap_known(cap) && appload_cap_present(cap);
}

bool os_appload_info(size_t i, os_appload_info_t *out)
{
    if (i >= s_count || s_slots[i]->gone) {
        return false;
    }
    const slot_t *s = s_slots[i];
    uint32_t size = 0;
    struct stat st;
    if (s->packaged && stat(s->path, &st) == 0) {
        size = (uint32_t)st.st_size;
    }
    *out = (os_appload_info_t){
        .id = s->m.id,
        .version = s->m.version,
        .name = slot_name(s),
        .color = s->m.color,
        .icon = s->app.icon_img,
        .size = size,
        .packaged = s->packaged,
    };
    return true;
}

bool os_appload_remove(const char *id)
{
    const slot_t *s = slot_find(id);
    if (!s || s->gone || s == s_run.slot) {
        return false;
    }
    /* A development directory goes with everything in it: what was copied
     * there is the app, and a part left behind is no app at all. */
    const bool gone = s->packaged ? remove(s->path) == 0 : appload_data_remove_tree(s->path);
    if (!gone) {
        ESP_LOGW(TAG, "%s: could not remove (%d)", s->path, errno);
    } else {
        ESP_LOGI(TAG, "removed %s", id);
    }
    /* A tree removed in part has changed what is on the card too. */
    if (gone || !s->packaged) {
        os_appload_rescan();
    }
    return gone;
}

/* --- the running app's data (os_appdata.h) -------------------------------- */

const char *appload_running_id(void)
{
    return s_run.slot && s_run.app ? s_run.slot->m.id : NULL;
}

bool appload_running_uses(const char *cap)
{
    const slot_t *s = s_run.app ? s_run.slot : NULL;
    for (int k = 0; s && k < s->m.requires_count; k++) {
        if (strcmp(s->m.requires[k], cap) == 0) {
            return true;
        }
    }
    for (int k = 0; s && k < s->m.uses_count; k++) {
        if (strcmp(s->m.uses[k], cap) == 0) {
            return true;
        }
    }
    return false;
}

/* The running app's path for `name`, or -1. */
static int data_path(const char *name, char *out, size_t cap)
{
    char dir[APPLOAD_DATA_PATH_MAX];
    if (!appload_data_dir(appload_running_id(), dir, sizeof dir)) {
        return -1;
    }
    return appload_data_join(dir, name, out, cap);
}

bool os_appdata_write(const char *name, const void *data, size_t len)
{
    char path[APPLOAD_DATA_PATH_MAX];
    return data_path(name, path, sizeof path) >= 0 && appload_data_write_file(path, data, len);
}

int os_appdata_read(const char *name, void *out, size_t max)
{
    char path[APPLOAD_DATA_PATH_MAX];
    return data_path(name, path, sizeof path) >= 0 ? appload_data_read_file(path, out, max) : -1;
}

bool os_appdata_remove(const char *name)
{
    char path[APPLOAD_DATA_PATH_MAX];
    return data_path(name, path, sizeof path) >= 0 && appload_data_remove_file(path);
}

int os_appdata_path(const char *name, char *out, size_t cap)
{
    char path[APPLOAD_DATA_PATH_MAX];
    const int n = data_path(name, path, sizeof path);
    if (n < 0 || (size_t)n >= cap || !os_storage_ensure_parent(path)) {
        return -1;
    }
    memcpy(out, path, (size_t)n + 1);
    return n;
}

bool os_appload_data_exists(const char *id)
{
    char dir[APPLOAD_DATA_PATH_MAX];
    struct stat st;
    return appload_data_dir(id, dir, sizeof dir) && stat(dir, &st) == 0 && S_ISDIR(st.st_mode);
}

bool os_appload_remove_data(const char *id)
{
    char dir[APPLOAD_DATA_PATH_MAX];
    const slot_t *s = slot_find(id);
    if ((s && s == s_run.slot) || !appload_data_dir(id, dir, sizeof dir)) {
        return false;
    }
    const bool ok = appload_data_remove_tree(dir);
    ESP_LOGI(TAG, "%s: data %s", id, ok ? "removed" : "not fully removed");
    return ok;
}
