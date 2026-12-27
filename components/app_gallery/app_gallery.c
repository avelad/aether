/* Gallery: a bounded thumbnail window and asynchronous image/QR workers.
 * LVGL draws already fitted RGB565 pixels at their native size. */
#include "app_gallery.h"
#include "gallery_image.h"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include "aether_font.h"
#include "aether_icons.h"
#include "board.h"
#include "codes.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "os_chips.h"
#include "os_sort.h"
#include "os_codeinfo.h"
#include "os_confirm.h"
#include "os_core.h"
#include "os_dirwalk.h"
#include "os_empty.h"
#include "os_i18n.h"
#include "os_list.h"
#include "os_modal.h"
#include "os_palette.h"
#include "os_text.h"
#include "os_ui.h"
#include "os_fmt.h"
#include "os_label.h"
#include "os_loading.h"

#define ROOT_DIR    "/sdcard"
#define DCIM_DIR    ROOT_DIR "/DCIM"
#define CACHE_SLOTS 24
#define THUMB_MAX   240
#define GAP         16
#define POLL_MS     80

#include "app_gallery_i18n_G.inc"
static const char *T(int id)
{
    const char *value = G_STR[os_i18n_lang()][id];
    return value ? value : G_STR[OS_LANG_EN][id];
}
static const char *gallery_name(void)
{
    return T(G_NAME);
}

typedef struct {
    char name[OS_DIR_NAME_MAX];
    long size;
    time_t mtime;
    bool directory;
} entry_t;
typedef struct {
    entry_t *entries;
    int count, capacity, images;
    char directory[OS_DIR_PATH_MAX];
    bool failed;
    uint32_t generation;
} directory_t;
typedef struct {
    char path[OS_DIR_PATH_MAX];
    uint32_t epoch, ticket, width, height;
    int index, slot;
    bool directory;
} image_job_t;
typedef enum {
    CACHE_EMPTY,
    CACHE_PENDING,
    CACHE_WORKING,
    CACHE_READY,
    CACHE_FAILED
} cache_state_t;
typedef struct {
    cache_state_t state;
    uint32_t ticket, used, generation, width, height;
    int index, pins;
    image_job_t job;
    gallery_image_t image;
    lv_image_dsc_t descriptor;
} cache_t;
typedef struct {
    uint8_t *gray;
    int width, height;
    uint32_t epoch;
} qr_job_t;

/* Cold queues/results and every pixel allocation use external RAM. */
EXT_RAM_BSS_ATTR static struct {
    bool active, image_running, qr_running;
    uint32_t generation, epoch, ticket, used;
    bool directory_pending, directory_available, photo_pending, delete_pending;
    char directory[OS_DIR_PATH_MAX], delete_path[OS_DIR_PATH_MAX];
    directory_t *directory_ready;
    image_job_t photo;
    gallery_image_t photo_ready;
    uint32_t photo_ready_epoch;
    bool photo_available, photo_ok;
    int delete_result;
    qr_job_t qr;
    codes_result_t code;
    uint32_t code_epoch;
    bool code_found;
    cache_t cache[CACHE_SLOTS];
} s_work;
static SemaphoreHandle_t s_lock, s_image_wake, s_qr_wake;

typedef struct binding {
    struct binding *next;
    lv_obj_t *image, *box, *placeholder;
    int index, slot;
    uint32_t ticket, width, height;
    bool viewer;
} binding_t;
static binding_t *s_bindings;
static directory_t *s_directory;
static lv_obj_t *s_root, *s_list, *s_header_sub;
static lv_obj_t *s_view_root, *s_stage, *s_photo, *s_loading, *s_load_fail, *s_qr_button;
static lv_timer_t *s_poll, *s_resize;
static gallery_image_t s_picture;
static lv_image_dsc_t s_picture_descriptor;
static int s_index, s_columns, s_tile, s_row_height;
static int32_t s_scroll;
static bool s_newest, s_loading_directory, s_picture_ok;
static uint32_t s_epoch, s_code_seen;
static char s_dir[OS_DIR_PATH_MAX] = DCIM_DIR;
static char s_pending[OS_DIR_PATH_MAX];
static lv_point_t s_press;
static bool s_pressed;
static void (*s_external_return)(void);

static void build_browser(void);
static void build_viewer(void);
static void open_viewer(int index);
static void show_index(int index);
static void request_directory(const char *directory);

static bool image_name(const char *name)
{
    return os_dirwalk_ext_is(name, ".jpg") || os_dirwalk_ext_is(name, ".jpeg") ||
           os_dirwalk_ext_is(name, ".png");
}
static bool join_path(char *out, size_t capacity, const char *directory, const char *name)
{
    int length = snprintf(out, capacity, "%s/%s", directory, name);
    return length > 0 && (size_t)length < capacity;
}
static void free_directory(directory_t *directory)
{
    if (directory) {
        free(directory->entries);
        free(directory);
    }
}
static void collect_entry(const os_dir_entry_t *entry, void *user)
{
    directory_t *directory = user;
    if (!entry->isdir && !image_name(entry->name)) {
        return;
    }
    if (directory->count == directory->capacity) {
        int capacity = directory->capacity ? directory->capacity * 2 : 64;
        entry_t *entries =
            heap_caps_realloc(directory->entries, (size_t)capacity * sizeof *entries, MALLOC_CAP_SPIRAM);
        if (!entries) {
            directory->failed = true;
            return;
        }
        directory->entries = entries;
        directory->capacity = capacity;
    }
    entry_t *out = &directory->entries[directory->count++];
    strlcpy(out->name, entry->name, sizeof out->name);
    out->size = entry->size;
    out->mtime = entry->mtime;
    out->directory = entry->isdir;
    if (!entry->isdir) {
        directory->images++;
    }
}
static directory_t *read_directory(const char *path, uint32_t generation)
{
    directory_t *directory = heap_caps_calloc(1, sizeof *directory, MALLOC_CAP_SPIRAM);
    if (!directory) {
        return NULL;
    }
    struct stat status;
    const char *start;
    if (path[0]) {
        start = path;
    } else if (stat(DCIM_DIR, &status) == 0 && S_ISDIR(status.st_mode)) {
        start = DCIM_DIR;
    } else {
        start = ROOT_DIR;
    }
    strlcpy(directory->directory, start, sizeof directory->directory);
    directory->generation = generation;
    if (!board_sd_mounted() || os_dirwalk(start, collect_entry, directory) < 0) {
        directory->failed = true;
    }
    return directory;
}
/* Read one child for a folder cover, on the worker. There is no recursive index. */
static bool folder_cover(char *path, size_t capacity)
{
    DIR *directory = opendir(path);
    if (!directory) {
        return false;
    }
    struct dirent *entry;
    char name[OS_DIR_NAME_MAX] = "";
    while ((entry = readdir(directory))) {
        if (entry->d_name[0] != '.' && image_name(entry->d_name)) {
            strlcpy(name, entry->d_name, sizeof name);
            break;
        }
    }
    closedir(directory);
    if (!name[0]) {
        return false;
    }
    char parent[OS_DIR_PATH_MAX];
    strlcpy(parent, path, sizeof parent);
    return join_path(path, capacity, parent, name);
}
/* How long one photo may take. A still picture deserves more than a camera
 * frame does, since there is no better one coming: the hardest symbol of the
 * test corpus, 85 modules under a strong keystone, reads in 14 s on V1. But a
 * photo full of clutter would hold the worker for minutes. */
#define QR_BUDGET_MS 30000

typedef struct {
    uint32_t epoch;
    int64_t deadline_us;
} qr_limit_t;

/* Asked throughout a scan: the photo is no longer on screen, Gallery closed, or
 * time is up. */
static bool qr_over(void *ctx)
{
    const qr_limit_t *limit = ctx;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    const bool wanted = s_work.active && limit->epoch == s_work.epoch;
    xSemaphoreGive(s_lock);
    return !wanted || esp_timer_get_time() >= limit->deadline_us;
}
static void qr_worker(void *arg)
{
    (void)arg;
    for (;;) {
        qr_job_t job = {0};
        xSemaphoreTake(s_lock, portMAX_DELAY);
        if (!s_work.active && !s_work.qr.gray) {
            s_work.qr_running = false;
            xSemaphoreGive(s_lock);
            vTaskDelete(NULL);
            return;
        }
        job = s_work.qr;
        memset(&s_work.qr, 0, sizeof s_work.qr);
        xSemaphoreGive(s_lock);
        if (!job.gray) {
            xSemaphoreTake(s_qr_wake, pdMS_TO_TICKS(200));
            continue;
        }
        codes_result_t found = {0};
        qr_limit_t limit = {job.epoch, esp_timer_get_time() + QR_BUDGET_MS * 1000LL};
        int count = codes_scan_gray(job.gray, job.width, job.height, job.width, &found, 1, qr_over, &limit);
        free(job.gray);
        xSemaphoreTake(s_lock, portMAX_DELAY);
        if (s_work.active && job.epoch == s_work.epoch) {
            s_work.code = found;
            s_work.code_found = count > 0;
            s_work.code_epoch = job.epoch;
        }
        xSemaphoreGive(s_lock);
    }
}
/* Claims the first thumbnail waiting to be decoded. Called with s_lock held. */
static bool take_thumb_job(image_job_t *job)
{
    for (int i = 0; i < CACHE_SLOTS; i++) {
        if (s_work.cache[i].state == CACHE_PENDING) {
            *job = s_work.cache[i].job;
            s_work.cache[i].state = CACHE_WORKING;
            return true;
        }
    }
    return false;
}

/* Deletes a photo and reports the result, unless the folder moved on. */
static void run_delete(const char *path, uint32_t generation)
{
    int result = remove(path) == 0 ? 1 : -1;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_work.active && generation == s_work.generation) {
        s_work.delete_result = result;
    }
    xSemaphoreGive(s_lock);
}

/* Reads a folder and hands the listing over, unless the folder moved on. */
static void run_scan(const char *directory, uint32_t generation)
{
    directory_t *result = read_directory(directory, generation);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_work.active && generation == s_work.generation) {
        free_directory(s_work.directory_ready);
        s_work.directory_ready = result;
        s_work.directory_available = true;
        result = NULL;
    }
    xSemaphoreGive(s_lock);
    free_directory(result);
}

/* Hands a decoded photo to the viewer, and its greyscale to the QR scanner.
 * Called with s_lock held; takes `result` when the photo is still wanted. */
static void photo_deliver(const image_job_t *job, gallery_image_t *result, bool ok)
{
    if (!s_work.active || job->epoch != s_work.epoch) {
        return;
    }
    gallery_image_free(&s_work.photo_ready);
    s_work.photo_ready = *result;
    memset(result, 0, sizeof *result);
    s_work.photo_ready_epoch = job->epoch;
    s_work.photo_available = true;
    s_work.photo_ok = ok;
    if (s_work.photo_ready.gray && s_work.qr_running) {
        free(s_work.qr.gray);
        s_work.qr = (qr_job_t){s_work.photo_ready.gray, s_work.photo_ready.gray_width,
            s_work.photo_ready.gray_height, job->epoch};
        s_work.photo_ready.gray = NULL;
        xSemaphoreGive(s_qr_wake);
    }
}

/* Hands a decoded thumbnail to its cache slot. Called with s_lock held;
 * takes `result` when the slot still waits for it. */
static void thumb_deliver(const image_job_t *job, gallery_image_t *result, bool ok)
{
    cache_t *cache = &s_work.cache[job->slot];
    if (s_work.active && cache->ticket == job->ticket && cache->state == CACHE_WORKING) {
        cache->image = *result;
        memset(result, 0, sizeof *result);
        cache->state = ok ? CACHE_READY : CACHE_FAILED;
    }
}

static void image_worker(void *arg)
{
    (void)arg;
    for (;;) {
        image_job_t job = {0};
        char directory[OS_DIR_PATH_MAX] = "";
        char delete_path[OS_DIR_PATH_MAX] = "";
        uint32_t generation = 0;
        bool scan = false;
        bool photo = false;
        bool have_job = false;
        xSemaphoreTake(s_lock, portMAX_DELAY);
        if (!s_work.active) {
            s_work.image_running = false;
            xSemaphoreGive(s_lock);
            vTaskDelete(NULL);
            return;
        }
        if (s_work.delete_pending) {
            strlcpy(delete_path, s_work.delete_path, sizeof delete_path);
            generation = s_work.generation;
            s_work.delete_pending = false;
        } else if (s_work.directory_pending) {
            strlcpy(directory, s_work.directory, sizeof directory);
            generation = s_work.generation;
            s_work.directory_pending = false;
            scan = true;
        } else if (s_work.photo_pending) {
            job = s_work.photo;
            s_work.photo_pending = false;
            photo = true;
            have_job = true;
        } else {
            have_job = take_thumb_job(&job);
        }
        xSemaphoreGive(s_lock);
        if (delete_path[0]) {
            run_delete(delete_path, generation);
            continue;
        }
        if (scan) {
            run_scan(directory, generation);
            continue;
        }
        if (!have_job) {
            xSemaphoreTake(s_image_wake, pdMS_TO_TICKS(200));
            continue;
        }
        gallery_image_t result = {0};
        bool ok = (!job.directory || folder_cover(job.path, sizeof job.path)) &&
                  gallery_image_load(job.path, job.width, job.height, !photo, photo, &result);
        xSemaphoreTake(s_lock, portMAX_DELAY);
        if (photo) {
            photo_deliver(&job, &result, ok);
        } else {
            thumb_deliver(&job, &result, ok);
        }
        xSemaphoreGive(s_lock);
        gallery_image_free(&result);
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}
static bool start_workers(void)
{
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
    }
    if (!s_image_wake) {
        s_image_wake = xSemaphoreCreateBinary();
    }
    if (!s_qr_wake) {
        s_qr_wake = xSemaphoreCreateBinary();
    }
    if (!s_lock || !s_image_wake || !s_qr_wake) {
        return false;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_work.active = true;
    if (!s_work.image_running) {
        s_work.image_running = true;
        if (xTaskCreatePinnedToCore(image_worker, "gallery_img", 12288, NULL, 2, NULL, 1) != pdPASS) {
            s_work.image_running = false;
        }
    }
    if (!s_work.qr_running) {
        s_work.qr_running = true;
        if (xTaskCreatePinnedToCore(qr_worker, "gallery_qr", 8192, NULL, 2, NULL, 1) != pdPASS) {
            s_work.qr_running = false;
        }
    }
    bool ready = s_work.image_running;
    xSemaphoreGive(s_lock);
    return ready;
}
static void set_descriptor(lv_image_dsc_t *descriptor, const gallery_image_t *image)
{
    memset(descriptor, 0, sizeof *descriptor);
    descriptor->header.magic = LV_IMAGE_HEADER_MAGIC;
    descriptor->header.cf = LV_COLOR_FORMAT_RGB565;
    descriptor->header.w = image->width;
    descriptor->header.h = image->height;
    descriptor->header.stride = image->width * 2;
    descriptor->data = image->pixels;
    descriptor->data_size = image->bytes;
}
static void detach_binding(binding_t *binding)
{
    if (binding->slot < 0) {
        return;
    }
    cache_t *cache = &s_work.cache[binding->slot];
    if (cache->ticket == binding->ticket && cache->pins > 0) {
        cache->pins--;
    }
    lv_image_set_src(binding->image, NULL);
    lv_obj_set_hidden(binding->image, true);
    lv_obj_set_hidden(binding->placeholder, false);
    binding->slot = -1;
}
static void binding_deleted(lv_event_t *event)
{
    binding_t *binding = lv_event_get_user_data(event);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (binding->slot >= 0) {
        cache_t *cache = &s_work.cache[binding->slot];
        if (cache->ticket == binding->ticket && cache->pins > 0) {
            cache->pins--;
        }
    }
    xSemaphoreGive(s_lock);
    binding_t **link = &s_bindings;
    while (*link && *link != binding) {
        link = &(*link)->next;
    }
    if (*link) {
        *link = binding->next;
    }
    free(binding);
}
static void clear_cache(void)
{
    if (!s_lock) {
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (binding_t *binding = s_bindings; binding; binding = binding->next) {
        detach_binding(binding);
    }
    for (int i = 0; i < CACHE_SLOTS; i++) {
        cache_t *cache = &s_work.cache[i];
        if (cache->image.pixels) {
            lv_image_cache_drop(&cache->descriptor);
        }
        gallery_image_free(&cache->image);
        cache->ticket = ++s_work.ticket;
        cache->state = CACHE_EMPTY;
        memset(&cache->descriptor, 0, sizeof cache->descriptor);
    }
    xSemaphoreGive(s_lock);
}
static bool binding_visible(const binding_t *binding)
{
    if (!lv_obj_is_visible(binding->box) || (s_view_root != NULL) != binding->viewer) {
        return false;
    }
    lv_area_t box;
    lv_area_t viewport;
    lv_obj_get_coords(binding->box, &box);
    lv_obj_get_coords(binding->viewer ? s_view_root : s_list, &viewport);
    return box.y2 >= viewport.y1 && box.y1 <= viewport.y2 && box.x2 >= viewport.x1 && box.x1 <= viewport.x2;
}
/* The cache slot already holding this binding's thumbnail at its size, or -1. */
static int cache_find(const binding_t *binding)
{
    for (int i = 0; i < CACHE_SLOTS; i++) {
        const cache_t *cache = &s_work.cache[i];
        if (cache->state != CACHE_EMPTY && cache->index == binding->index &&
            cache->generation == s_directory->generation && cache->width == binding->width &&
            cache->height == binding->height) {
            return i;
        }
    }
    return -1;
}

/* The slot to reuse: an empty one, else the least recently used unpinned
 * one; -1 when every slot is pinned. */
static int cache_victim(void)
{
    int slot = -1;
    uint32_t oldest = UINT32_MAX;
    for (int i = 0; i < CACHE_SLOTS; i++) {
        if (!s_work.cache[i].pins && s_work.cache[i].used <= oldest) {
            slot = i;
            oldest = s_work.cache[i].used;
            if (s_work.cache[i].state == CACHE_EMPTY) {
                break;
            }
        }
    }
    return slot;
}

/* Points `slot` at this binding's image and queues its decode. False when
 * the path does not fit. */
static bool cache_assign(int slot, const binding_t *binding)
{
    cache_t *cache = &s_work.cache[slot];
    if (cache->image.pixels) {
        lv_image_cache_drop(&cache->descriptor);
    }
    gallery_image_free(&cache->image);
    cache->ticket = ++s_work.ticket;
    cache->index = binding->index;
    cache->pins = 0;
    cache->generation = s_directory->generation;
    cache->width = binding->width;
    cache->height = binding->height;
    cache->job = (image_job_t){.ticket = cache->ticket,
        .width = cache->width,
        .height = cache->height,
        .index = binding->index,
        .slot = slot,
        .directory = s_directory->entries[binding->index].directory};
    if (!join_path(
            cache->job.path, sizeof cache->job.path, s_dir, s_directory->entries[binding->index].name)) {
        return false;
    }
    cache->state = CACHE_PENDING;
    memset(&cache->descriptor, 0, sizeof cache->descriptor);
    xSemaphoreGive(s_image_wake);
    return true;
}

/* Gives a binding without a slot one, found or newly queued, and pins it.
 * False when none can be had this pass. */
static bool binding_attach(binding_t *binding)
{
    int slot = cache_find(binding);
    if (slot < 0) {
        slot = cache_victim();
        if (slot < 0 || !cache_assign(slot, binding)) {
            return false;
        }
    }
    cache_t *cache = &s_work.cache[slot];
    cache->pins++;
    binding->slot = slot;
    binding->ticket = cache->ticket;
    return true;
}

static void refresh_thumbnails(void)
{
    if (!s_directory || s_loading_directory) {
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (binding_t *binding = s_bindings; binding; binding = binding->next) {
        if (!binding_visible(binding)) {
            detach_binding(binding);
        }
    }
    for (binding_t *binding = s_bindings; binding; binding = binding->next) {
        if (!binding_visible(binding) || binding->index >= s_directory->count) {
            continue;
        }
        if (binding->slot < 0 && !binding_attach(binding)) {
            continue;
        }
        cache_t *cache = &s_work.cache[binding->slot];
        cache->used = ++s_work.used;
        if (cache->state == CACHE_READY && lv_obj_is_hidden(binding->image)) {
            set_descriptor(&cache->descriptor, &cache->image);
            lv_image_set_src(binding->image, &cache->descriptor);
            lv_obj_center(binding->image);
            lv_obj_set_hidden(binding->image, false);
            lv_obj_set_hidden(binding->placeholder, true);
        }
    }
    xSemaphoreGive(s_lock);
}
static void plain(lv_obj_t *object)
{
    lv_obj_set_style_bg_opa(object, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(object, 0, 0);
    lv_obj_set_style_pad_all(object, 0, 0);
    lv_obj_set_scrollable(object, false);
    lv_obj_set_clickable(object, false);
}
static lv_obj_t *text(lv_obj_t *parent, const char *value, const lv_font_t *font, uint32_t color)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_text(label, value);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    lv_obj_set_clickable(label, false);
    return label;
}
static lv_obj_t *icon_button(lv_obj_t *parent, const char *icon, lv_event_cb_t callback, bool material)
{
    lv_obj_t *button = lv_button_create(parent);
    lv_obj_set_size(button, OS_ROW_MIN, OS_ROW_MIN);
    lv_obj_set_style_radius(button, 12, 0);
    lv_obj_set_style_shadow_width(button, 0, 0);
    lv_obj_set_style_bg_color(button, lv_color_hex(OS_C_CARD), 0);
    lv_obj_add_event_cb(button, callback, LV_EVENT_CLICKED, NULL);
    lv_obj_t *label = text(button, icon, material ? &aether_icons_40 : &aether_font_32, OS_C_TEXT);
    lv_obj_center(label);
    return button;
}
static lv_obj_t *menu_button(lv_obj_t *parent, const char *label, lv_event_cb_t callback, bool destructive)
{
    lv_obj_t *button = lv_button_create(parent);
    lv_obj_set_size(button, LV_PCT(100), OS_ROW_MIN);
    lv_obj_set_style_radius(button, 12, 0);
    lv_obj_set_style_shadow_width(button, 0, 0);
    lv_obj_set_style_bg_color(button, lv_color_hex(destructive ? OS_C_BAD_DIM : OS_C_CARD), 0);
    lv_obj_add_event_cb(button, callback, LV_EVENT_CLICKED, NULL);
    lv_obj_t *caption = text(button, label, &aether_font_26, destructive ? OS_C_BAD : OS_C_TEXT);
    lv_obj_center(caption);
    return button;
}
static void close_modal(lv_event_t *event)
{
    (void)event;
    os_modal_close();
}
static void info_cb(lv_event_t *event)
{
    (void)event;
    if (!s_directory || s_index >= s_directory->count) {
        return;
    }
    lv_obj_t *card = os_modal_open(OS_MODAL_CENTRE);
    text(card, T(G_INFO), &aether_font_32, OS_C_TEXT);
    char label[OS_DIR_NAME_MAX];
    os_text_label(s_directory->entries[s_index].name, label, sizeof label);
    lv_obj_t *name = text(card, label, &aether_font_26, OS_C_TEXT);
    lv_obj_set_width(name, LV_PCT(100));
    lv_label_set_long_mode(name, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_t *path = text(card, s_dir, &aether_font_20, OS_C_DIM);
    lv_obj_set_width(path, LV_PCT(100));
    lv_label_set_long_mode(path, LV_LABEL_LONG_MODE_WRAP);
    char size[32];
    char details[96];
    const long bytes = s_directory->entries[s_index].size;
    os_fmt_bytes(size, sizeof size, bytes > 0 ? (uint64_t)bytes : 0);
    if (s_picture_ok) {
        snprintf(details, sizeof details, "%s  ·  %lu × %lu px  ·  %s", s_picture.png ? "PNG" : "JPEG",
            (unsigned long)s_picture.original_width, (unsigned long)s_picture.original_height, size);
    } else {
        strlcpy(details, size, sizeof details);
    }
    lv_obj_t *detail = text(card, details, &aether_font_26, OS_C_TEXT);
    lv_obj_set_width(detail, LV_PCT(100));
    lv_label_set_long_mode(detail, LV_LABEL_LONG_MODE_WRAP);
    menu_button(card, T(G_CLOSE), close_modal, false);
}
static void delete_yes(void *arg)
{
    (void)arg;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_directory && s_index < s_directory->count &&
        join_path(s_work.delete_path, sizeof s_work.delete_path, s_dir, s_directory->entries[s_index].name)) {
        s_work.delete_pending = true;
        s_work.delete_result = 0;
        xSemaphoreGive(s_image_wake);
    }
    xSemaphoreGive(s_lock);
}
static void delete_cb(lv_event_t *event)
{
    (void)event;
    char label[OS_DIR_NAME_MAX];
    os_text_label(s_directory->entries[s_index].name, label, sizeof label);
    os_confirm(&(os_confirm_t){.question = T(G_DELETE_QUESTION), .name = label, .yes = delete_yes});
}
static void more_cb(lv_event_t *event)
{
    (void)event;
    lv_obj_t *card = os_modal_open(OS_MODAL_SHEET);
    menu_button(card, T(G_INFO), info_cb, false);
    menu_button(card, T(G_DELETE), delete_cb, true);
    menu_button(card, T(G_CANCEL), close_modal, false);
}
static void card_root_cb(lv_event_t *event)
{
    (void)event;
    os_modal_close();
    request_directory(ROOT_DIR);
}
static void camera_folder_cb(lv_event_t *event)
{
    (void)event;
    os_modal_close();
    request_directory(DCIM_DIR);
}
static void folders_cb(lv_event_t *event)
{
    (void)event;
    lv_obj_t *card = os_modal_open(OS_MODAL_SHEET);
    menu_button(card, T(G_CAMERA_FOLDER), camera_folder_cb, false);
    menu_button(card, T(G_CARD), card_root_cb, false);
    menu_button(card, T(G_CANCEL), close_modal, false);
}
static int compare_entries(const void *a, const void *b)
{
    const entry_t *x = a;
    const entry_t *y = b;
    if (x->directory != y->directory) {
        return x->directory ? -1 : 1;
    }
    if (s_newest && !x->directory && x->mtime != y->mtime) {
        return x->mtime > y->mtime ? -1 : 1;
    }
    int result = strcasecmp(x->name, y->name);
    return result ? result : strcmp(x->name, y->name);
}
static void sort_picked(int group, int index, void *user_data)
{
    (void)group;
    (void)user_data;
    s_newest = index != 0;
    os_sort_save("gallery", index);
    if (s_directory) {
        qsort(s_directory->entries, (size_t)s_directory->count, sizeof(entry_t), compare_entries);
    }
    clear_cache();
    s_scroll = 0;
    build_browser();
}
static void sort_cb(lv_event_t *event)
{
    (void)event;
    const char *names[] = {T(G_SORT_NAME), T(G_SORT_RECENT)};
    const os_choice_group_t g = {.names = names, .count = 2, .chosen = s_newest};
    os_choice_open(OS_CHOICE_SORT, &g, 1, OS_C_BLUE, NULL, sort_picked, NULL);
}
static lv_obj_t *header(lv_obj_t *root, bool viewer)
{
    lv_obj_t *row = lv_obj_create(root);
    plain(row);
    lv_obj_set_size(row, LV_PCT(100), OS_ROW_MIN);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(row, GAP, 0);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *titles = lv_obj_create(row);
    plain(titles);
    lv_obj_set_flex_grow(titles, 1);
    lv_obj_set_height(titles, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(titles, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(titles, 8, 0);
    text(titles, T(G_NAME), &aether_font_32, OS_C_TEXT);
    lv_obj_t *sub = text(titles, "", &aether_font_20, OS_C_DIM);
    lv_obj_set_width(sub, LV_PCT(100));
    os_label_scroll(sub);
    if (viewer) {
        icon_button(row, "…", more_cb, false);
    } else {
        os_chip_sort(row, s_newest ? T(G_SORT_RECENT) : NULL, OS_C_BLUE, sort_cb, NULL);
        icon_button(row, AETHER_SYM_FILES, folders_cb, true);
    }
    return sub;
}
static void binding_create(lv_obj_t *box, int index, uint32_t width, uint32_t height, bool viewer)
{
    lv_obj_t *placeholder =
        text(box, s_directory->entries[index].directory ? AETHER_SYM_FILES : AETHER_SYM_GALLERY,
            &aether_icons_40, OS_C_FAINT);
    lv_obj_center(placeholder);
    lv_obj_t *image = lv_image_create(box);
    lv_obj_set_clickable(image, false);
    lv_obj_set_hidden(image, true);
    binding_t *binding = calloc(1, sizeof *binding);
    if (!binding) {
        return;
    }
    *binding = (binding_t){.next = s_bindings,
        .image = image,
        .box = box,
        .placeholder = placeholder,
        .index = index,
        .slot = -1,
        .width = width,
        .height = height,
        .viewer = viewer};
    s_bindings = binding;
    lv_obj_add_event_cb(image, binding_deleted, LV_EVENT_DELETE, binding);
}
static void tile_cb(lv_event_t *event)
{
    if (s_loading_directory || os_list_click_blocked(s_list, event)) {
        return;
    }
    int index = (int)(intptr_t)lv_event_get_user_data(event);
    if (!s_directory || index < 0 || index >= s_directory->count) {
        return;
    }
    if (s_directory->entries[index].directory) {
        char path[OS_DIR_PATH_MAX];
        if (join_path(path, sizeof path, s_dir, s_directory->entries[index].name)) {
            request_directory(path);
        }
    } else {
        open_viewer(index);
    }
}
static void build_row(lv_obj_t *parent, int row_index, void *user)
{
    (void)user;
    lv_obj_t *row = lv_obj_create(parent);
    plain(row);
    lv_obj_set_size(row, LV_PCT(100), s_row_height);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(row, GAP, 0);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    for (int column = 0; column < s_columns; column++) {
        int index = row_index * s_columns + column;
        if (index >= s_directory->count) {
            break;
        }
        lv_obj_t *tile = lv_button_create(row);
        lv_obj_set_size(tile, s_tile, s_row_height);
        lv_obj_set_style_pad_all(tile, 0, 0);
        lv_obj_set_style_shadow_width(tile, 0, 0);
        lv_obj_set_style_border_width(tile, 0, 0);
        lv_obj_set_style_bg_opa(tile, LV_OPA_TRANSP, 0);
        lv_obj_set_style_radius(tile, 12, 0);
        lv_obj_add_event_cb(tile, tile_cb, LV_EVENT_CLICKED, (void *)(intptr_t)index);
        lv_obj_t *box = lv_obj_create(tile);
        plain(box);
        lv_obj_set_size(box, s_tile, s_tile);
        lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(box, lv_color_hex(OS_C_CARD), 0);
        lv_obj_set_style_radius(box, 12, 0);
        lv_obj_set_style_clip_corner(box, true, 0);
        binding_create(box, index, (uint32_t)s_tile, (uint32_t)s_tile, false);
        char label[OS_DIR_NAME_MAX];
        os_text_label(s_directory->entries[index].name, label, sizeof label);
        lv_obj_t *name = text(tile, label, &aether_font_20, OS_C_DIM);
        lv_obj_set_width(name, s_tile);
        os_label_scroll(name);
        lv_obj_set_pos(name, 0, s_tile + 8);
    }
}
static void root_style(lv_obj_t *root)
{
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_hor(root, 32, 0);
    lv_obj_set_style_pad_ver(root, 16, 0);
    lv_obj_set_style_pad_row(root, GAP, 0);
    lv_obj_set_style_text_font(root, &aether_font_26, 0);
}
static void retry_cb(lv_event_t *e)
{
    (void)e;
    request_directory(s_dir);
}
static void build_browser(void)
{
    if (!s_root) {
        return;
    }
    s_list = NULL;
    s_header_sub = NULL;
    lv_obj_clean(s_root);
    root_style(s_root);
    s_header_sub = header(s_root, false);
    const char *path =
        strncmp(s_dir, ROOT_DIR "/", sizeof(ROOT_DIR)) == 0 ? s_dir + sizeof(ROOT_DIR) : T(G_CARD);
    if (s_loading_directory) {
        lv_label_set_text(s_header_sub, path);
    } else {
        lv_label_set_text_fmt(s_header_sub, "%s  ·  %d", path, s_directory ? s_directory->images : 0);
    }
    s_list = os_list_create(s_root);
    if (s_loading_directory) {
        os_loading_page(s_list, T(G_LOADING), NULL, OS_C_BLUE);
        return;
    }
    if (!s_directory || s_directory->failed) {
        os_chip_retry(os_empty(s_list, T(G_READFAIL), NULL), OS_C_BLUE, retry_cb, NULL);
        return;
    }
    if (!s_directory->count) {
        /* ui-ok(empty): an empty folder has no more to say */
        os_empty(s_list, T(G_EMPTY), NULL);
        return;
    }
    lv_obj_update_layout(s_root);
    int width = lv_obj_get_content_width(s_list);
    s_columns = lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL) ? 5 : 2;
    s_tile = (width - GAP * (s_columns - 1)) / s_columns;
    if (s_tile > THUMB_MAX) {
        s_tile = THUMB_MAX;
    }
    s_tile &= ~1;
    s_row_height = s_tile + 36;
    os_list_set_virtual(s_list, s_row_height);
    os_list_set(s_list, (s_directory->count + s_columns - 1) / s_columns, build_row, NULL);
    lv_obj_scroll_to_y(s_list, s_scroll, LV_ANIM_OFF);
}
static int step_image(int from, int direction)
{
    if (!s_directory || !s_directory->images) {
        return -1;
    }
    int index = from;
    for (int n = 0; n < s_directory->count; n++) {
        index = (index + direction + s_directory->count) % s_directory->count;
        if (!s_directory->entries[index].directory) {
            return index;
        }
    }
    return -1;
}
static void film_cb(lv_event_t *event)
{
    show_index((int)(intptr_t)lv_event_get_user_data(event));
}
static void qr_cb(lv_event_t *event)
{
    (void)event;
    codes_result_t code = {0};
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool found = s_work.code_found && s_work.code_epoch == s_epoch;
    if (found) {
        code = s_work.code;
    }
    xSemaphoreGive(s_lock);
    if (found) {
        os_codeinfo_show(code.text);
    }
}
static void swipe_cb(lv_event_t *event)
{
    lv_indev_t *input = lv_indev_active();
    if (!input) {
        return;
    }
    if (lv_event_get_code(event) == LV_EVENT_PRESSED) {
        lv_indev_get_point(input, &s_press);
        s_pressed = true;
    } else if (lv_event_get_code(event) == LV_EVENT_RELEASED && s_pressed) {
        lv_point_t point;
        lv_indev_get_point(input, &point);
        s_pressed = false;
        int dx = point.x - s_press.x;
        int dy = point.y - s_press.y;
        /* A horizontal swipe changes one image on release. Other directions
         * also stay here rather than bubbling into the notification shade. */
        if (abs(dx) >= 72 && abs(dx) > abs(dy) * 3 / 2) {
            int index = step_image(s_index, dx < 0 ? 1 : -1);
            if (index >= 0) {
                show_index(index);
            }
        }
    } else if (lv_event_get_code(event) == LV_EVENT_PRESS_LOST) {
        s_pressed = false;
    }
}
static void free_picture(void)
{
    if (s_photo) {
        lv_image_set_src(s_photo, NULL);
    }
    if (s_picture.pixels) {
        lv_image_cache_drop(&s_picture_descriptor);
    }
    gallery_image_free(&s_picture);
    memset(&s_picture_descriptor, 0, sizeof s_picture_descriptor);
    s_picture_ok = false;
}
static void show_index(int index)
{
    if (!s_stage || !s_directory || index < 0 || index >= s_directory->count ||
        s_directory->entries[index].directory) {
        return;
    }
    s_index = index;
    s_code_seen = 0;
    s_pressed = false;
    free_picture();
    lv_obj_set_hidden(s_qr_button, true);
    lv_obj_set_hidden(s_photo, true);
    lv_obj_set_hidden(s_loading, false);
    lv_obj_set_hidden(s_load_fail, true);
    int ordinal = 0;
    for (int i = 0; i <= index; i++) {
        if (!s_directory->entries[i].directory) {
            ordinal++;
        }
    }
    char name[OS_DIR_NAME_MAX];
    os_text_label(s_directory->entries[index].name, name, sizeof name);
    lv_label_set_text_fmt(s_header_sub, "%d / %d  ·  %s", ordinal, s_directory->images, name);
    lv_obj_update_layout(s_view_root);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_epoch = ++s_work.epoch;
    s_work.code_found = false;
    gallery_image_free(&s_work.photo_ready);
    s_work.photo_available = false;
    free(s_work.qr.gray);
    memset(&s_work.qr, 0, sizeof s_work.qr);
    s_work.photo = (image_job_t){.epoch = s_epoch,
        .width = (uint32_t)lv_obj_get_width(s_stage) & ~1u,
        .height = (uint32_t)lv_obj_get_height(s_stage) & ~1u,
        .index = index};
    if (join_path(s_work.photo.path, sizeof s_work.photo.path, s_dir, s_directory->entries[index].name)) {
        s_work.photo_pending = true;
        xSemaphoreGive(s_image_wake);
    }
    xSemaphoreGive(s_lock);
    /* Fixed-size film children never affect the stage's dimensions. */
    lv_obj_t *film = lv_obj_get_user_data(s_view_root);
    lv_obj_clean(film);
    int indices[3] = {step_image(index, -1), index, step_image(index, 1)};
    int made[3] = {-1, -1, -1};
    int count = 0;
    for (int n = 0; n < 3; n++) {
        int value = indices[n];
        bool duplicate = false;
        for (int j = 0; j < count; j++) {
            if (made[j] == value) {
                duplicate = true;
            }
        }
        if (value < 0 || duplicate) {
            continue;
        }
        made[count++] = value;
        lv_obj_t *button = lv_button_create(film);
        lv_obj_set_size(button, OS_ROW_MIN, OS_ROW_MIN);
        lv_obj_set_style_pad_all(button, 4, 0);
        lv_obj_set_style_shadow_width(button, 0, 0);
        lv_obj_set_style_radius(button, 12, 0);
        lv_obj_set_style_border_width(button, value == index ? 2 : 0, 0);
        lv_obj_set_style_border_color(button, lv_color_hex(OS_C_GOOD), 0);
        lv_obj_set_style_bg_color(button, lv_color_hex(OS_C_CARD), 0);
        lv_obj_add_event_cb(button, film_cb, LV_EVENT_CLICKED, (void *)(intptr_t)value);
        lv_obj_t *box = lv_obj_create(button);
        plain(box);
        lv_obj_set_size(box, 84, 84);
        lv_obj_center(box);
        binding_create(box, value, 84, 84, true);
    }
}
static void build_viewer(void)
{
    free_picture();
    s_stage = s_photo = s_loading = s_load_fail = s_qr_button = NULL;
    lv_obj_clean(s_view_root);
    root_style(s_view_root);
    s_header_sub = header(s_view_root, true);
    bool wide = lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL);
    lv_obj_t *body = lv_obj_create(s_view_root);
    plain(body);
    lv_obj_set_width(body, LV_PCT(100));
    lv_obj_set_flex_grow(body, 1);
    lv_obj_set_flex_flow(body, wide ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_column(body, GAP, 0);
    s_stage = lv_obj_create(body);
    plain(s_stage);
    lv_obj_set_flex_grow(s_stage, 1);
    if (wide) {
        lv_obj_set_height(s_stage, LV_PCT(100));
    } else {
        lv_obj_set_width(s_stage, LV_PCT(100));
    }
    lv_obj_set_style_bg_opa(s_stage, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(s_stage, lv_color_black(), 0);
    lv_obj_set_style_radius(s_stage, 12, 0);
    lv_obj_set_style_clip_corner(s_stage, true, 0);
    lv_obj_set_clickable(s_stage, true);
    lv_obj_set_gesture_bubble(s_stage, false);
    lv_obj_add_event_cb(s_stage, swipe_cb, LV_EVENT_ALL, NULL);
    s_photo = lv_image_create(s_stage);
    lv_obj_set_clickable(s_photo, false);
    lv_obj_center(s_photo);
    s_loading = os_loading(s_stage, OS_LOADING_LARGE, OS_C_BLUE);
    lv_obj_center(s_loading);
    s_load_fail = text(s_stage, T(G_LOADFAIL), &aether_font_26, OS_C_DIM);
    lv_obj_center(s_load_fail);
    lv_obj_set_hidden(s_load_fail, true);
    s_qr_button = lv_button_create(s_stage);
    lv_obj_set_height(s_qr_button, OS_ROW_MIN);
    lv_obj_set_width(s_qr_button, LV_PCT(90));
    lv_obj_align(s_qr_button, LV_ALIGN_BOTTOM_MID, 0, -16);
    lv_obj_set_style_bg_color(s_qr_button, lv_color_hex(OS_C_GOOD_DIM), 0);
    lv_obj_set_style_radius(s_qr_button, 12, 0);
    lv_obj_set_style_shadow_width(s_qr_button, 0, 0);
    lv_obj_set_gesture_bubble(s_qr_button, false);
    lv_obj_add_event_cb(s_qr_button, qr_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *label = text(s_qr_button, T(G_CODE_FOUND), &aether_font_26, OS_C_GOOD);
    lv_obj_set_width(label, LV_PCT(100));
    os_label_cut(label);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(label);
    lv_obj_set_hidden(s_qr_button, true);
    lv_obj_t *film = lv_obj_create(wide ? body : s_view_root);
    plain(film);
    lv_obj_set_size(film, wide ? OS_ROW_MIN : LV_PCT(100), wide ? LV_PCT(100) : OS_ROW_MIN);
    lv_obj_set_flex_flow(film, wide ? LV_FLEX_FLOW_COLUMN : LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_row(film, GAP, 0);
    lv_obj_set_style_pad_column(film, GAP, 0);
    lv_obj_set_flex_align(film, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_user_data(s_view_root, film);
    show_index(s_index);
}
static void viewer_destroy(void)
{
    os_modal_close();
    free_picture();
    s_stage = s_photo = s_loading = s_load_fail = s_qr_button = s_view_root = NULL;
    s_pressed = false;
    if (!s_lock) {
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_work.epoch++;
    s_work.photo_pending = false;
    s_work.code_found = false;
    gallery_image_free(&s_work.photo_ready);
    s_work.photo_available = false;
    free(s_work.qr.gray);
    memset(&s_work.qr, 0, sizeof s_work.qr);
    xSemaphoreGive(s_lock);
}
static void resize_later(lv_timer_t *timer)
{
    (void)timer;
    s_resize = NULL;
    os_modal_close();
    clear_cache();
    if (s_view_root) {
        build_viewer();
    } else if (s_root) {
        build_browser();
    }
}
static void resized(lv_event_t *event)
{
    if (lv_event_get_target(event) != lv_event_get_current_target(event) || s_resize) {
        return;
    }
    s_resize = lv_timer_create(resize_later, 0, NULL);
    lv_timer_set_repeat_count(s_resize, 1);
}
static void viewer_create(lv_obj_t *root)
{
    s_view_root = root;
    build_viewer();
    lv_obj_add_event_cb(root, resized, LV_EVENT_SIZE_CHANGED, NULL);
}
static bool external_back(void)
{
    if (!s_external_return) {
        return false;
    }
    void (*back)(void) = s_external_return;
    s_external_return = NULL;
    back();
    return true;
}
static void open_viewer(int index)
{
    if (s_list) {
        s_scroll = lv_obj_get_scroll_y(s_list);
    }
    s_index = index;
    const os_view_t view = {
        .on_create = viewer_create, .on_destroy = viewer_destroy, .on_back = external_back};
    os_view_push(&view);
}
static void request_directory(const char *directory)
{
    if (s_list) {
        s_scroll = lv_obj_get_scroll_y(s_list);
    }
    bool changed = directory && strcmp(directory, s_dir) != 0;
    char path[OS_DIR_PATH_MAX];
    strlcpy(path, directory ? directory : "", sizeof path);
    if (changed) {
        s_scroll = 0;
    }
    if (path[0]) {
        strlcpy(s_dir, path, sizeof s_dir);
    }
    clear_cache();
    s_loading_directory = true;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_work.generation++;
    strlcpy(s_work.directory, path, sizeof s_work.directory);
    s_work.directory_pending = true;
    s_work.directory_available = false;
    free_directory(s_work.directory_ready);
    s_work.directory_ready = NULL;
    xSemaphoreGive(s_image_wake);
    xSemaphoreGive(s_lock);
    build_browser();
}
/* A folder listing arrived: show it, and open the photo it was read for. */
static void directory_arrived(directory_t *directory)
{
    free_directory(s_directory);
    s_directory = directory;
    s_loading_directory = false;
    if (directory) {
        strlcpy(s_dir, directory->directory, sizeof s_dir);
        if (s_newest) {
            qsort(directory->entries, (size_t)directory->count, sizeof(entry_t), compare_entries);
        }
    }
    build_browser();
    if (s_pending[0] && directory) {
        const char *name = strrchr(s_pending, '/');
        name = name ? name + 1 : s_pending;
        for (int i = 0; i < directory->count; i++) {
            if (!directory->entries[i].directory && !strcmp(directory->entries[i].name, name)) {
                open_viewer(i);
                break;
            }
        }
        s_pending[0] = 0;
    }
}

/* A decoded photo arrived for the viewer. */
static void picture_arrived(gallery_image_t picture, bool ok)
{
    free_picture();
    s_picture = picture;
    s_picture_ok = ok;
    if (ok) {
        set_descriptor(&s_picture_descriptor, &s_picture);
        lv_image_cache_drop(&s_picture_descriptor);
        lv_image_set_src(s_photo, &s_picture_descriptor);
        lv_obj_center(s_photo);
        lv_obj_set_hidden(s_photo, false);
        lv_obj_set_hidden(s_loading, true);
    } else {
        lv_obj_set_hidden(s_loading, true);
        lv_obj_set_hidden(s_load_fail, false);
    }
}

/* A delete finished: leave the photo, or say it failed. */
static void delete_done(int deleted)
{
    if (deleted > 0) {
        if (s_view_root) {
            os_view_pop();
        } else {
            request_directory(s_dir);
        }
    } else if (deleted < 0) {
        lv_obj_t *card = os_modal_open(OS_MODAL_CENTRE);
        text(card, T(G_DELETEFAIL), &aether_font_26, OS_C_BAD);
        menu_button(card, T(G_CLOSE), close_modal, false);
    }
}

static void poll(lv_timer_t *timer)
{
    (void)timer;
    directory_t *directory = NULL;
    gallery_image_t picture = {0};
    bool directory_available = false, available = false, ok = false;
    codes_result_t code = {0};
    bool code_found = false;
    uint32_t code_epoch = 0;
    int deleted = 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_work.directory_available) {
        directory = s_work.directory_ready;
        s_work.directory_ready = NULL;
        directory_available = true;
        s_work.directory_available = false;
    }
    if (s_work.photo_available && s_work.photo_ready_epoch == s_epoch && s_view_root) {
        picture = s_work.photo_ready;
        memset(&s_work.photo_ready, 0, sizeof s_work.photo_ready);
        available = true;
        ok = s_work.photo_ok;
        s_work.photo_available = false;
    }
    if (s_work.code_epoch == s_epoch) {
        code = s_work.code;
        code_found = s_work.code_found;
        code_epoch = s_work.code_epoch;
    }
    deleted = s_work.delete_result;
    s_work.delete_result = 0;
    xSemaphoreGive(s_lock);
    if (directory_available) {
        directory_arrived(directory);
    }
    if (available) {
        picture_arrived(picture, ok);
    }
    if (s_qr_button && code_epoch && code_epoch != s_code_seen) {
        s_code_seen = code_epoch;
        if (code_found) {
            const char *kind = os_codeinfo_kind(code.text);
            lv_label_set_text_fmt(lv_obj_get_child(s_qr_button, 0), "%s%s%s", T(G_CODE_FOUND),
                kind ? " · " : "", kind ? kind : "");
            lv_obj_set_hidden(s_qr_button, false);
        }
    }
    delete_done(deleted);
    refresh_thumbnails();
}
static void on_create(lv_obj_t *root);
/* The workers did not start: once more from the beginning. */
static void restart_cb(lv_event_t *e)
{
    (void)e;
    lv_obj_t *root = s_root;
    lv_obj_clean(root);
    on_create(root);
}
static void on_create(lv_obj_t *root)
{
    s_root = root;
    s_scroll = 0;
    s_newest = os_sort_load("gallery", 2) != 0;
    if (!start_workers()) {
        os_chip_retry(os_empty(root, T(G_READFAIL), NULL), OS_C_BLUE, restart_cb, NULL);
        return;
    }
    s_poll = lv_timer_create(poll, POLL_MS, NULL);
    if (s_pending[0]) {
        char directory[OS_DIR_PATH_MAX];
        strlcpy(directory, s_pending, sizeof directory);
        char *slash = strrchr(directory, '/');
        if (slash) {
            *slash = 0;
            request_directory(directory);
        } else {
            request_directory(NULL);
        }
    } else {
        request_directory(NULL);
    }
    lv_obj_add_event_cb(root, resized, LV_EVENT_SIZE_CHANGED, NULL);
}
static void on_resume(void)
{
    if (s_root) {
        request_directory(s_dir);
    }
}
static bool on_back(void)
{
    if (s_external_return) {
        return external_back(); /* Also return while the folder is loading. */
    }
    if (!strcmp(s_dir, ROOT_DIR)) {
        return false;
    }
    char parent[OS_DIR_PATH_MAX];
    strlcpy(parent, s_dir, sizeof parent);
    char *slash = strrchr(parent, '/');
    if (slash) {
        *slash = 0;
    }
    if (strlen(parent) < strlen(ROOT_DIR)) {
        strlcpy(parent, ROOT_DIR, sizeof parent);
    }
    request_directory(parent);
    return true;
}
static void on_destroy(void)
{
    s_external_return = NULL;
    if (s_poll) {
        lv_timer_delete(s_poll);
        s_poll = NULL;
    }
    if (s_resize) {
        lv_timer_delete(s_resize);
        s_resize = NULL;
    }
    viewer_destroy();
    clear_cache();
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_work.active = false;
        s_work.generation++;
        s_work.directory_pending = false;
        s_work.delete_pending = false;
        s_work.delete_result = 0;
        free_directory(s_work.directory_ready);
        s_work.directory_ready = NULL;
        s_work.directory_available = false;
        xSemaphoreGive(s_image_wake);
        xSemaphoreGive(s_qr_wake);
        xSemaphoreGive(s_lock);
    }
    free_directory(s_directory);
    s_directory = NULL;
    s_root = s_list = s_header_sub = NULL;
    s_pending[0] = 0;
    s_loading_directory = false;
}
static const os_app_t GALLERY_APP = {
    .id = "gallery",
    .name = gallery_name,
    .icon = AETHER_SYM_GALLERY,
    .color = 0x1f9e6e,
    .needs_sd = true,
    .on_create = on_create,
    .on_destroy = on_destroy,
    .on_resume = on_resume,
    .on_back = on_back,
    .notifies = true,
};
void app_gallery_register(void)
{
    os_app_register(&GALLERY_APP);
}
void app_gallery_show(const char *path)
{
    app_gallery_show_from(path, NULL);
}
void app_gallery_show_from(const char *path, void (*on_return)(void))
{
    if (!strcmp(os_app_current(), "gallery")) {
        os_app_home();
    }
    if (path && !strncmp(path, ROOT_DIR "/", sizeof(ROOT_DIR)) && strlen(path) < sizeof s_pending) {
        strlcpy(s_pending, path, sizeof s_pending);
    }
    os_app_open("gallery");
    s_external_return = on_return;
}
