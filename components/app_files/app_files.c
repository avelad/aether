/* Files owns navigation and widgets; its worker owns card I/O. */
#include "app_files.h"
#include "files_worker.h"
#include <errno.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include "aether_font.h"
#include "aether_icons.h"
#include "app_gallery.h"
#include "app_music.h"
#include "board.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "image_decode.h"
#include "lvgl_private.h"
#include "os_core.h"
#include "os_dirwalk.h"
#include "os_empty.h"
#include "os_i18n.h"
#include "os_input.h"
#include "os_list.h"
#include "os_modal.h"
#include "os_storage.h"
#include "os_text.h"
#include "os_ui.h"

#define ROW_HEIGHT  112
#define THUMB_SIDE  80
#define CACHE_SLOTS 24
#define IMAGE_LIMIT (4 * 1024 * 1024)
#define QUERY_MAX   128
#include "app_files_i18n_T.inc"
static const char *T(int id)
{
    const char *value = T_STR[os_i18n_lang()][id];
    return value ? value : T_STR[OS_LANG_EN][id];
}
static const char *files_name(void)
{
    return T(T_FILES);
}

typedef enum {
    SORT_NAME,
    SORT_RECENT,
    SORT_SIZE
} sort_t;
typedef struct {
    char path[FILE_OPS_PATH_MAX], query[QUERY_MAX];
    int32_t scroll;
} visit_t;
EXT_RAM_BSS_ATTR static visit_t s_history[128];
static unsigned s_history_count;
static char s_path[FILE_OPS_PATH_MAX] = OS_SD_ROOT, s_query[QUERY_MAX], s_focus[OS_DIR_NAME_MAX];
static char s_menu_path[FILE_OPS_PATH_MAX], s_detail_path[FILE_OPS_PATH_MAX], s_detail_meta[128];
static files_entry_t *s_entries;
static int s_count, *s_visible, s_visible_count, s_selected;
static sort_t s_sort;
static bool s_wide, s_loading, s_selecting, s_searching, s_busy, s_restore, s_handoff, s_return_error;
static int32_t s_scroll;
static int s_read_error, s_operation_count;
static files_operation_t s_operation;
static char (*s_clipboard)[FILE_OPS_PATH_MAX];
static int s_clip_count;
static bool s_clip_move;
static lv_obj_t *s_root, *s_list, *s_title, *s_subtitle, *s_count_label, *s_search, *s_progress;
static lv_obj_t *s_inspector, *s_stage, *s_preview_image, *s_preview_label, *s_detail_root, *s_detail_body,
    *s_name_input;
static lv_timer_t *s_poll, *s_resize, *s_preview_resize;
static image_bitmap_t s_preview_bitmap;
static lv_image_dsc_t s_preview_descriptor;
static uint32_t s_preview_request;
static int32_t s_preview_width, s_preview_height;
static char s_preview_path[FILE_OPS_PATH_MAX];
static bool s_new_folder;

static void build_browser(void);
static void request_scan(void);
static void request_preview(void);
static void show_error(int error, int completed);
static void open_entry(int index);
static void show_item_menu(int index);
static void filter_entries(bool preserve_scroll);
static void preview_clear(void);
static int row_height(void)
{
    return s_wide ? 104 : ROW_HEIGHT;
}
static void path_caption(char *out, size_t cap)
{
    if (!strcmp(s_path, OS_SD_ROOT)) {
        strlcpy(out, T(T_ROOT), cap);
    } else {
        char composed[FILE_OPS_PATH_MAX];
        os_text_label(s_path + strlen(OS_SD_ROOT), composed, sizeof composed);
        strlcpy(out, T(T_ROOT), cap);
        strlcat(out, composed, cap);
    }
}

static bool image_name(const char *name)
{
    return os_dirwalk_ext_is(name, ".jpg") || os_dirwalk_ext_is(name, ".jpeg") ||
           os_dirwalk_ext_is(name, ".png");
}
static bool audio_name(const char *name)
{
    return os_dirwalk_ext_is(name, ".mp3") || os_dirwalk_ext_is(name, ".wav");
}
static void plain(lv_obj_t *obj)
{
    lv_obj_set_style_bg_opa(obj, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(obj, 0, 0);
    lv_obj_set_style_pad_all(obj, 0, 0);
    lv_obj_set_scrollable(obj, false);
    lv_obj_set_clickable(obj, false);
}
static lv_obj_t *label(lv_obj_t *parent, const char *text, const lv_font_t *font, uint32_t color)
{
    lv_obj_t *obj = lv_label_create(parent);
    lv_label_set_text(obj, text);
    lv_obj_set_style_text_font(obj, font, 0);
    lv_obj_set_style_text_color(obj, lv_color_hex(color), 0);
    lv_obj_set_clickable(obj, false);
    return obj;
}
static uint32_t surface(void)
{
    return os_ui_panel_amoled() ? 0x141c22 : 0x161b22;
}
static void bitmap_descriptor(lv_image_dsc_t *d, const image_bitmap_t *b)
{
    memset(d, 0, sizeof *d);
    d->header.magic = LV_IMAGE_HEADER_MAGIC;
    d->header.cf = LV_COLOR_FORMAT_RGB565;
    d->header.w = b->width;
    d->header.h = b->height;
    d->header.stride = b->stride;
    d->data = b->pixels;
    d->data_size = b->bytes;
}
static lv_obj_t *icon_button(
    lv_obj_t *parent, const char *symbol, bool material, lv_event_cb_t cb, void *user)
{
    lv_obj_t *button = lv_button_create(parent);
    lv_obj_set_size(button, OS_ROW_MIN, OS_ROW_MIN);
    lv_obj_set_style_bg_color(button, lv_color_hex(surface()), 0);
    lv_obj_set_style_radius(button, 16, 0);
    lv_obj_set_style_shadow_width(button, 0, 0);
    lv_obj_set_style_pad_all(button, 0, 0);
    lv_obj_add_event_cb(button, cb, LV_EVENT_CLICKED, user);
    lv_obj_center(label(button, symbol, material ? &aether_icons_40 : &aether_font_32, 0xe6edf3));
    return button;
}
static lv_obj_t *menu_button(
    lv_obj_t *parent, const char *text, lv_event_cb_t cb, void *user, bool destructive)
{
    lv_obj_t *button = lv_button_create(parent);
    lv_obj_set_size(button, LV_PCT(100), OS_ROW_MIN);
    lv_obj_set_style_bg_color(button, lv_color_hex(destructive ? 0x402020 : surface()), 0);
    lv_obj_set_style_radius(button, 12, 0);
    lv_obj_set_style_shadow_width(button, 0, 0);
    lv_obj_add_event_cb(button, cb, LV_EVENT_CLICKED, user);
    lv_obj_t *caption = label(button, text, &aether_font_26, destructive ? 0xffb4b4 : 0xe6edf3);
    lv_obj_set_width(caption, LV_PCT(100));
    lv_obj_set_style_text_align(caption, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(caption, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_center(caption);
    return button;
}
static void close_modal(lv_event_t *event)
{
    (void)event;
    os_modal_close();
}
static void metadata(const files_entry_t *entry, char *out, size_t cap)
{
    if (entry->directory) {
        snprintf(out, cap, "%s", T(T_FOLDER));
        return;
    }
    char size[32];
    char date[40] = "";
    os_dirwalk_size_text(entry->size, size, sizeof size);
    struct tm tm;
    if (entry->mtime > 0 && localtime_r(&entry->mtime, &tm)) {
        strftime(date, sizeof date, "%d/%m/%Y", &tm);
    }
    snprintf(out, cap, "%s%s%s", size, date[0] ? " · " : "", date);
}
static files_job_t *job_new(files_job_kind_t kind)
{
    files_job_t *job = heap_caps_calloc(1, sizeof *job, MALLOC_CAP_SPIRAM);
    if (job) {
        job->kind = kind;
    }
    return job;
}
static int full_path(int index, char *out)
{
    if (index < 0 || index >= s_count) {
        return EINVAL;
    }
    return file_ops_join(s_path, s_entries[index].name, out, FILE_OPS_PATH_MAX);
}
static int focus_index(void)
{
    for (int i = 0; i < s_count; i++) {
        if (!s_entries[i].directory && !strcmp(s_entries[i].name, s_focus)) {
            return i;
        }
    }
    return -1;
}

/* The thumbnail cache belongs to mounted rows. Unbound slots can be reused;
 * no list, even one with thousands of entries, owns thousands of bitmaps. */
typedef struct thumb_binding thumb_binding_t;
typedef struct {
    char path[FILE_OPS_PATH_MAX];
    long size;
    time_t mtime;
    image_bitmap_t bitmap;
    lv_image_dsc_t descriptor;
    uint32_t request, used;
    unsigned pins;
    bool known;
} thumb_t;
struct thumb_binding {
    thumb_binding_t *next;
    thumb_t *slot;
    lv_obj_t *image, *placeholder;
};
EXT_RAM_BSS_ATTR static thumb_t s_thumbs[CACHE_SLOTS];
static thumb_binding_t *s_bindings;
static uint32_t s_thumb_clock;
static void thumb_clear(thumb_t *slot)
{
    image_decode_cancel(slot->request);
    lv_image_cache_drop(&slot->descriptor);
    image_bitmap_free(&slot->bitmap);
    memset(slot, 0, sizeof *slot);
}
static void thumb_show(thumb_binding_t *binding)
{
    if (!binding->slot->bitmap.pixels) {
        return;
    }
    lv_image_set_src(binding->image, &binding->slot->descriptor);
    lv_obj_center(binding->image);
    lv_obj_set_hidden(binding->image, false);
    lv_obj_set_hidden(binding->placeholder, true);
}
static void thumb_ready(uint32_t request, image_bitmap_t *bitmap, void *user)
{
    thumb_t *slot = user;
    if (slot->request != request) {
        return;
    }
    slot->request = 0;
    slot->known = true;
    slot->bitmap = *bitmap;
    memset(bitmap, 0, sizeof *bitmap);
    if (!slot->bitmap.pixels) {
        return;
    }
    bitmap_descriptor(&slot->descriptor, &slot->bitmap);
    for (thumb_binding_t *b = s_bindings; b; b = b->next) {
        if (b->slot == slot) {
            thumb_show(b);
        }
    }
}
static void thumb_deleted(lv_event_t *event)
{
    thumb_binding_t *binding = lv_event_get_user_data(event);
    thumb_binding_t **p = &s_bindings;
    while (*p && *p != binding) {
        p = &(*p)->next;
    }
    if (*p) {
        *p = binding->next;
    }
    if (--binding->slot->pins == 0 && binding->slot->request) {
        thumb_clear(binding->slot);
    }
    free(binding);
}
static void thumb_retry(void)
{
    for (int i = 0; i < CACHE_SLOTS; i++) {
        thumb_t *slot = &s_thumbs[i];
        if (!slot->pins || slot->request || slot->known) {
            continue;
        }
        image_file_options_t options = {.encoded_limit = IMAGE_LIMIT,
            .png_format = IMAGE_DECODE_RGB565,
            .background_rgb = 0x141c22,
            .fit_width = THUMB_SIDE,
            .fit_height = THUMB_SIDE};
        slot->request = image_decode_submit(slot->path, &options, thumb_ready, slot);
        if (!slot->request) {
            break;
        }
    }
}
static void row_icon(lv_obj_t *row, int index)
{
    files_entry_t *entry = &s_entries[index];
    lv_obj_t *box = lv_obj_create(row);
    plain(box);
    lv_obj_set_size(box, THUMB_SIDE, THUMB_SIDE);
    lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(box, lv_color_hex(entry->directory ? 0x1c302b : 0x202a32), 0);
    lv_obj_set_style_radius(box, 12, 0);
    lv_obj_set_style_clip_corner(box, true, 0);
    const char *symbol;
    if (entry->directory) {
        symbol = AETHER_SYM_FILES;
    } else if (image_name(entry->name)) {
        symbol = AETHER_SYM_GALLERY;
    } else if (audio_name(entry->name)) {
        symbol = AETHER_SYM_MUSIC;
    } else {
        symbol = AETHER_SYM_NOTES;
    }
    lv_obj_t *placeholder = label(box, symbol, &aether_icons_40, entry->directory ? 0x70d3a4 : 0x9caab5);
    lv_obj_center(placeholder);
    if (entry->directory || !image_name(entry->name)) {
        return;
    }
    char path[FILE_OPS_PATH_MAX];
    if (full_path(index, path)) {
        return;
    }
    thumb_t *slot = NULL;
    thumb_t *oldest = NULL;
    for (int i = 0; i < CACHE_SLOTS; i++) {
        thumb_t *candidate = &s_thumbs[i];
        if (!strcmp(candidate->path, path) && candidate->size == entry->size &&
            candidate->mtime == entry->mtime) {
            slot = candidate;
            break;
        }
        if (!candidate->pins && (!oldest || candidate->used < oldest->used)) {
            oldest = candidate;
        }
    }
    if (!slot) {
        slot = oldest;
        if (!slot) {
            return;
        }
        thumb_clear(slot);
        strlcpy(slot->path, path, sizeof slot->path);
        slot->size = entry->size;
        slot->mtime = entry->mtime;
    }
    thumb_binding_t *binding = calloc(1, sizeof *binding);
    if (!binding) {
        return;
    }
    *binding = (thumb_binding_t){
        .next = s_bindings, .slot = slot, .placeholder = placeholder, .image = lv_image_create(box)};
    s_bindings = binding;
    slot->pins++;
    slot->used = ++s_thumb_clock;
    lv_obj_set_clickable(binding->image, false);
    lv_obj_set_hidden(binding->image, true);
    lv_obj_add_event_cb(binding->image, thumb_deleted, LV_EVENT_DELETE, binding);
    thumb_show(binding);
}

static int compare_entries(const void *a, const void *b)
{
    const files_entry_t *x = a;
    const files_entry_t *y = b;
    if (x->directory != y->directory) {
        return x->directory ? -1 : 1;
    }
    if (s_sort == SORT_RECENT && x->mtime != y->mtime) {
        return x->mtime > y->mtime ? -1 : 1;
    }
    if (s_sort == SORT_SIZE && x->size != y->size) {
        return x->size > y->size ? -1 : 1;
    }
    int c = strcasecmp(x->name, y->name);
    return c ? c : strcmp(x->name, y->name);
}
static bool matches(const char *name, const char *query)
{
    if (!*query) {
        return true;
    }
    char composed[OS_DIR_NAME_MAX];
    os_text_label(name, composed, sizeof composed);
    size_t n = strlen(query);
    for (const char *p = composed; *p; p++) {
        if (strncasecmp(p, query, n) == 0) {
            return true;
        }
    }
    return false;
}
static void update_count(void)
{
    if (s_title && s_selecting) {
        lv_label_set_text_fmt(s_title, T(T_SELECTED), s_selected);
    }
    /* Ordinary headings are set by build_browser; only selection is dynamic. */
    if (!s_selecting && s_title) {
        char name[OS_DIR_NAME_MAX];
        const char *leaf = strrchr(s_path, '/');
        const char *title;
        if (!strcmp(s_path, OS_SD_ROOT)) {
            title = T(T_FILES);
        } else if (leaf) {
            title = leaf + 1;
        } else {
            title = s_path;
        }
        os_text_label(title, name, sizeof name);
        lv_label_set_text(s_title, name);
    }
    if (s_count_label || (s_wide && s_subtitle && !s_busy)) {
        char count[80];
        char clip[80] = "";
        snprintf(count, sizeof count, T(T_ITEMS), s_visible_count);
        if (s_clip_count) {
            snprintf(clip, sizeof clip, T(T_COPIED), s_clip_count);
        }
        if (s_count_label) {
            lv_label_set_text_fmt(s_count_label, "%s%s%s", count, s_clip_count ? " · " : "", clip);
        } else {
            char path[FILE_OPS_PATH_MAX];
            path_caption(path, sizeof path);
            lv_label_set_text_fmt(s_subtitle, "%s · %s%s%s", path, count, s_clip_count ? " · " : "", clip);
        }
    }
}
static void row_cb(lv_event_t *event)
{
    if (s_loading || s_busy || os_list_click_blocked(s_list, event)) {
        return;
    }
    int index = (int)(intptr_t)lv_event_get_user_data(event);
    if (index < 0 || index >= s_count) {
        return;
    }
    if (s_selecting) {
        s_entries[index].selected = !s_entries[index].selected;
        s_selected += s_entries[index].selected ? 1 : -1;
        update_count();
        os_list_refresh(s_list);
    } else {
        open_entry(index);
    }
}
static void row_more_cb(lv_event_t *event)
{
    if (s_loading || s_busy || os_list_click_blocked(s_list, event)) {
        return;
    }
    show_item_menu((int)(intptr_t)lv_event_get_user_data(event));
}
static void build_row(lv_obj_t *parent, int row_index, void *user)
{
    (void)user;
    int index = s_visible[row_index];
    files_entry_t *entry = &s_entries[index];
    lv_obj_t *row = lv_obj_create(parent);
    plain(row);
    lv_obj_set_size(row, LV_PCT(100), row_height());
    bool selected = entry->selected || (!s_selecting && s_wide && !strcmp(entry->name, s_focus));
    lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(row, lv_color_hex(selected ? 0x17332a : surface()), 0);
    lv_obj_set_style_radius(row, 16, 0);
    lv_obj_set_style_pad_column(row, 0, 0);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_t *main = lv_button_create(row);
    plain(main);
    lv_obj_set_clickable(main, true);
    lv_obj_set_style_shadow_width(main, 0, 0);
    lv_obj_set_height(main, row_height());
    lv_obj_set_flex_grow(main, 1);
    lv_obj_set_style_pad_hor(main, 16, 0);
    lv_obj_set_style_pad_column(main, 16, 0);
    lv_obj_set_flex_flow(main, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(main, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_add_event_cb(main, row_cb, LV_EVENT_CLICKED, (void *)(intptr_t)index);
    if (s_selecting) {
        lv_obj_t *check = lv_obj_create(main);
        plain(check);
        lv_obj_set_size(check, 40, 40);
        lv_obj_set_style_radius(check, 8, 0);
        lv_obj_set_style_border_width(check, 1, 0);
        lv_obj_set_style_border_color(check, lv_color_hex(0x70d3a4), 0);
        if (entry->selected) {
            lv_obj_center(label(check, AETHER_SYM_CHECK, &aether_icons_40, 0x70d3a4));
        }
    } else {
        row_icon(main, index);
    }
    lv_obj_t *copy = lv_obj_create(main);
    plain(copy);
    lv_obj_set_width(copy, 0);
    lv_obj_set_height(copy, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(copy, 1);
    lv_obj_set_flex_flow(copy, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(copy, 6, 0);
    char name[OS_DIR_NAME_MAX];
    char meta[128];
    os_text_label(entry->name, name, sizeof name);
    metadata(entry, meta, sizeof meta);
    lv_obj_t *title = label(copy, name, &aether_font_26, 0xe6edf3);
    lv_obj_set_width(title, LV_PCT(100));
    lv_label_set_long_mode(title, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_t *sub = label(copy, meta, &aether_font_20, 0x9caab5);
    lv_obj_set_width(sub, LV_PCT(100));
    lv_label_set_long_mode(sub, LV_LABEL_LONG_MODE_DOTS);
    if (!s_selecting) {
        lv_obj_t *more = icon_button(row, "…", false, row_more_cb, (void *)(intptr_t)index);
        lv_obj_set_height(more, row_height());
        lv_obj_set_style_bg_opa(more, LV_OPA_TRANSP, 0);
    }
}
static void filter_entries(bool preserve_scroll)
{
    if (!s_list || s_loading || s_busy) {
        return;
    }
    s_visible_count = 0;
    for (int i = 0; i < s_count; i++) {
        if (matches(s_entries[i].name, s_query)) {
            s_visible[s_visible_count++] = i;
        }
    }
    if (preserve_scroll) {
        os_list_update(s_list, s_visible_count, build_row, NULL);
    } else {
        os_list_set(s_list, s_visible_count, build_row, NULL);
    }
    if (!s_visible_count) {
        os_empty(s_list, T(s_query[0] ? T_NORESULTS : T_EMPTY), NULL);
    }
    update_count();
    thumb_retry();
}

static void preview_clear(void)
{
    image_decode_cancel(s_preview_request);
    s_preview_request = 0;
    if (s_preview_resize) {
        lv_timer_delete(s_preview_resize);
        s_preview_resize = NULL;
    }
    if (s_preview_image) {
        lv_image_set_src(s_preview_image, NULL);
    }
    lv_image_cache_drop(&s_preview_descriptor);
    image_bitmap_free(&s_preview_bitmap);
    memset(&s_preview_descriptor, 0, sizeof s_preview_descriptor);
    s_stage = s_preview_image = s_preview_label = NULL;
    s_preview_path[0] = 0;
    s_preview_width = s_preview_height = 0;
}
static void preview_ready(uint32_t request, image_bitmap_t *bitmap, void *user)
{
    (void)user;
    if (s_preview_request != request || !s_preview_image) {
        return;
    }
    s_preview_request = 0;
    if (!bitmap->pixels) {
        lv_label_set_text(s_preview_label, T(T_READERROR));
        lv_obj_set_hidden(s_preview_label, false);
        return;
    }
    s_preview_bitmap = *bitmap;
    memset(bitmap, 0, sizeof *bitmap);
    bitmap_descriptor(&s_preview_descriptor, &s_preview_bitmap);
    lv_image_set_src(s_preview_image, &s_preview_descriptor);
    lv_obj_center(s_preview_image);
    lv_obj_set_hidden(s_preview_image, false);
    lv_obj_set_hidden(s_preview_label, true);
}
static void preview_fit(lv_timer_t *timer)
{
    (void)timer;
    s_preview_resize = NULL;
    if (!s_stage || !s_preview_image || !s_preview_path[0]) {
        return;
    }
    lv_obj_update_layout(s_stage);
    int w = lv_obj_get_content_width(s_stage);
    int h = lv_obj_get_content_height(s_stage);
    if (w <= 0 || h <= 0) {
        return;
    }
    if (w == s_preview_width && h == s_preview_height) {
        return;
    }
    s_preview_width = w;
    s_preview_height = h;
    image_decode_cancel(s_preview_request);
    s_preview_request = 0;
    lv_image_set_src(s_preview_image, NULL);
    lv_image_cache_drop(&s_preview_descriptor);
    image_bitmap_free(&s_preview_bitmap);
    lv_obj_set_hidden(s_preview_image, true);
    lv_obj_set_hidden(s_preview_label, false);
    lv_label_set_text(s_preview_label, T(T_LOADING));
    image_file_options_t options = {.encoded_limit = IMAGE_LIMIT,
        .png_format = IMAGE_DECODE_RGB565,
        .background_rgb = 0x141c22,
        .fit_width = w,
        .fit_height = h};
    s_preview_request = image_decode_submit(s_preview_path, &options, preview_ready, NULL);
    if (!s_preview_request) {
        lv_label_set_text(s_preview_label, T(T_READERROR));
    }
}
static void preview_resized(lv_event_t *event)
{
    if (event && lv_event_get_target(event) != s_stage) {
        return;
    }
    if (!s_preview_resize) {
        s_preview_resize = lv_timer_create(preview_fit, 0, NULL);
        lv_timer_set_repeat_count(s_preview_resize, 1);
    }
}
static void return_from_viewer(void)
{
    s_restore = true;
    os_app_open("files");
}
static void return_from_music(bool opened)
{
    s_return_error = !opened;
    return_from_viewer();
}
static void handoff_image(const char *path)
{
    s_scroll = s_list ? lv_obj_get_scroll_y(s_list) : s_scroll;
    s_handoff = true;
    app_gallery_show_from(path, return_from_viewer);
}
static void open_gallery_cb(lv_event_t *event)
{
    (void)event;
    int index = focus_index();
    char path[FILE_OPS_PATH_MAX];
    if (index >= 0 && !full_path(index, path)) {
        handoff_image(path);
    }
}
static void request_preview(void)
{
    preview_clear();
    if (!s_inspector || s_loading || s_busy) {
        return;
    }
    lv_obj_clean(s_inspector);
    int index = focus_index();
    if (index < 0) {
        os_empty(s_inspector, T(T_PREVIEW_HINT), NULL);
        return;
    }
    files_entry_t *entry = &s_entries[index];
    char name[OS_DIR_NAME_MAX];
    os_text_label(entry->name, name, sizeof name);
    lv_obj_t *title = label(s_inspector, name, &aether_font_26, 0xe6edf3);
    lv_obj_set_width(title, LV_PCT(100));
    lv_label_set_long_mode(title, LV_LABEL_LONG_MODE_DOTS);
    if (full_path(index, s_preview_path)) {
        show_error(ENAMETOOLONG, 0);
        return;
    }
    if (audio_name(entry->name)) {
        label(s_inspector, AETHER_SYM_MUSIC, &aether_icons_40, 0x9caab5);
        char meta[128];
        metadata(entry, meta, sizeof meta);
        label(s_inspector, meta, &aether_font_20, 0x9caab5);
        return; /* Tapping the song opens Music; no second playback affordance. */
    }
    s_stage = lv_obj_create(s_inspector);
    plain(s_stage);
    lv_obj_set_size(s_stage, LV_PCT(100), 0);
    lv_obj_set_flex_grow(s_stage, 1);
    if (image_name(entry->name)) {
        s_preview_image = lv_image_create(s_stage);
        lv_obj_set_hidden(s_preview_image, true);
        s_preview_label = label(s_stage, T(T_LOADING), &aether_font_20, 0x9caab5);
        lv_obj_center(s_preview_label);
        lv_obj_set_width(s_preview_label, LV_PCT(100));
        lv_label_set_long_mode(s_preview_label, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_style_text_align(s_preview_label, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_add_event_cb(s_stage, preview_resized, LV_EVENT_SIZE_CHANGED, NULL);
        preview_resized(NULL);
        menu_button(s_inspector, T(T_OPEN_GALLERY), open_gallery_cb, NULL, false);
    } else {
        lv_obj_set_scrollable(s_stage, true);
        lv_obj_set_scroll_dir(s_stage, LV_DIR_VER);
        s_preview_label = label(s_stage, T(T_LOADING), &aether_font_26, 0xe6edf3);
        lv_obj_set_width(s_preview_label, LV_PCT(100));
        lv_label_set_long_mode(s_preview_label, LV_LABEL_LONG_MODE_WRAP);
        files_job_t *job = job_new(FILES_TEXT);
        if (job) {
            strlcpy(job->path, s_preview_path, sizeof job->path);
            files_worker_submit(job);
        }
    }
}
static void detail_destroy(void)
{
    s_detail_root = s_detail_body = NULL;
    s_detail_path[0] = 0;
}
static void detail_create(lv_obj_t *root)
{
    s_detail_root = root;
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 24, 0);
    lv_obj_set_style_pad_row(root, 16, 0);
    char name[OS_DIR_NAME_MAX];
    const char *leaf = strrchr(s_detail_path, '/');
    os_text_label(leaf ? leaf + 1 : s_detail_path, name, sizeof name);
    lv_obj_t *title = label(root, name, &aether_font_32, 0xe6edf3);
    lv_obj_set_width(title, LV_PCT(100));
    lv_label_set_long_mode(title, LV_LABEL_LONG_MODE_WRAP);
    label(root, s_detail_meta, &aether_font_20, 0x9caab5);
    lv_obj_t *card = lv_obj_create(root);
    lv_obj_set_width(card, LV_PCT(100));
    lv_obj_set_flex_grow(card, 1);
    lv_obj_set_style_bg_color(card, lv_color_hex(surface()), 0);
    lv_obj_set_style_border_width(card, 0, 0);
    lv_obj_set_style_radius(card, 16, 0);
    lv_obj_set_style_pad_all(card, 24, 0);
    lv_obj_set_scroll_dir(card, LV_DIR_VER);
    s_detail_body = label(card, T(T_LOADING), &aether_font_26, 0xe6edf3);
    lv_obj_set_width(s_detail_body, LV_PCT(100));
    lv_label_set_long_mode(s_detail_body, LV_LABEL_LONG_MODE_WRAP);
    files_job_t *job = job_new(FILES_TEXT);
    if (job) {
        strlcpy(job->path, s_detail_path, sizeof job->path);
        files_worker_submit(job);
    } else {
        lv_label_set_text(s_detail_body, T(T_READERROR));
    }
}
static void open_entry(int index)
{
    char path[FILE_OPS_PATH_MAX];
    int error = full_path(index, path);
    if (error) {
        show_error(error, 0);
        return;
    }
    files_entry_t *entry = &s_entries[index];
    if (entry->directory) {
        if (s_history_count >= 128) {
            show_error(ENAMETOOLONG, 0);
            return;
        }
        visit_t *visit = &s_history[s_history_count++];
        strlcpy(visit->path, s_path, sizeof visit->path);
        strlcpy(visit->query, s_query, sizeof visit->query);
        visit->scroll = s_list ? lv_obj_get_scroll_y(s_list) : 0;
        strlcpy(s_path, path, sizeof s_path);
        s_query[0] = s_focus[0] = 0;
        s_scroll = 0;
        s_searching = false;
        request_scan();
    } else if (audio_name(entry->name)) {
        s_scroll = s_list ? lv_obj_get_scroll_y(s_list) : 0;
        s_handoff = true;
        if (!app_music_play_file(path, return_from_music)) {
            s_handoff = false;
            if (strcmp(os_app_current(), "files") != 0) {
                s_return_error = true;
                return_from_viewer();
            } else {
                show_error(EIO, 0);
            }
        }
    } else if (s_wide && !s_searching) {
        strlcpy(s_focus, entry->name, sizeof s_focus);
        os_list_refresh(s_list);
        request_preview();
    } else if (image_name(entry->name)) {
        handoff_image(path);
    } else {
        strlcpy(s_detail_path, path, sizeof s_detail_path);
        metadata(entry, s_detail_meta, sizeof s_detail_meta);
        const os_view_t view = {.on_create = detail_create, .on_destroy = detail_destroy};
        os_view_push(&view);
    }
}

static const char *error_text(int error)
{
    switch (error) {
    case EEXIST:
        return T(T_EXISTS);
    case EINVAL:
        return T(T_INVALID_NAME);
    case ENAMETOOLONG:
    case ELOOP:
        return T(T_PATH_LONG);
    case ECANCELED:
        return T(T_CANCELED);
    default:
        return T(T_IO_ERROR);
    }
}
static void show_error(int error, int completed)
{
    if (!s_root) {
        return;
    }
    lv_obj_t *card = os_modal_open(OS_MODAL_CENTRE);
    lv_obj_t *text = label(card, "", &aether_font_26, 0xffb4b4);
    lv_obj_set_width(text, LV_PCT(100));
    lv_label_set_long_mode(text, LV_LABEL_LONG_MODE_WRAP);
    lv_label_set_text_fmt(text, T(T_FAILED), completed, error_text(error));
    menu_button(card, T(T_CLOSE), close_modal, NULL, false);
}
static bool start_operation(files_job_t *job)
{
    if (!job) {
        show_error(ENOMEM, 0);
        return false;
    }
    s_operation = job->operation;
    s_operation_count = job->count ? job->count : 1;
    if (s_list) {
        s_scroll = lv_obj_get_scroll_y(s_list);
    }
    if (!files_worker_submit(job)) {
        show_error(ENOMEM, 0);
        return false;
    }
    s_busy = true;
    s_selecting = false;
    s_selected = 0;
    os_modal_close();
    os_input_hide();
    build_browser();
    return true;
}
static char (*selected_paths(int *count))[FILE_OPS_PATH_MAX]
{
    *count = s_selecting ? s_selected : 1;
    if (!*count) {
        return NULL;
    }
    char (*paths)[FILE_OPS_PATH_MAX] = heap_caps_calloc((size_t)*count, sizeof *paths, MALLOC_CAP_SPIRAM);
    if (!paths) {
        return NULL;
    }
    if (s_selecting) {
        int n = 0;
        for (int i = 0; i < s_count; i++) {
            if (s_entries[i].selected) {
                if (full_path(i, paths[n++])) {
                    free(paths);
                    return NULL;
                }
            }
        }
    } else {
        strlcpy(paths[0], s_menu_path, FILE_OPS_PATH_MAX);
    }
    return paths;
}
static void clipboard_cb(lv_event_t *event)
{
    int count = 0;
    char (*paths)[FILE_OPS_PATH_MAX] = selected_paths(&count);
    if (!paths) {
        if (count) {
            show_error(ENOMEM, 0);
        }
        return;
    }
    free(s_clipboard);
    s_clipboard = paths;
    s_clip_count = count;
    s_clip_move = lv_event_get_user_data(event) != NULL;
    for (int i = 0; i < s_count; i++) {
        s_entries[i].selected = false;
    }
    s_selecting = false;
    s_selected = 0;
    os_modal_close();
    build_browser();
}
static void paste_cb(lv_event_t *event)
{
    (void)event;
    if (!s_clip_count || s_busy) {
        return;
    }
    files_job_t *job = job_new(FILES_OPERATION);
    if (!job) {
        show_error(ENOMEM, 0);
        return;
    }
    job->sources = heap_caps_malloc((size_t)s_clip_count * sizeof *job->sources, MALLOC_CAP_SPIRAM);
    if (!job->sources) {
        free(job);
        show_error(ENOMEM, 0);
        return;
    }
    memcpy(job->sources, s_clipboard, (size_t)s_clip_count * sizeof *job->sources);
    job->count = s_clip_count;
    job->operation = s_clip_move ? FILES_MOVE : FILES_COPY;
    strlcpy(job->destination, s_path, sizeof job->destination);
    start_operation(job);
}
static void delete_confirmed(lv_event_t *event)
{
    (void)event;
    files_job_t *job = job_new(FILES_OPERATION);
    if (!job) {
        show_error(ENOMEM, 0);
        return;
    }
    job->sources = selected_paths(&job->count);
    job->operation = FILES_DELETE;
    if (!job->sources) {
        free(job);
        show_error(ENOMEM, 0);
        return;
    }
    start_operation(job);
}
static void delete_cb(lv_event_t *event)
{
    (void)event;
    if (s_selecting && !s_selected) {
        return;
    }
    lv_obj_t *card = os_modal_open(OS_MODAL_CENTRE);
    lv_obj_t *question = label(card, T(T_DELETE_QUESTION), &aether_font_32, 0xe6edf3);
    lv_obj_set_width(question, LV_PCT(100));
    lv_label_set_long_mode(question, LV_LABEL_LONG_MODE_WRAP);
    if (!s_selecting) {
        char name[OS_DIR_NAME_MAX];
        const char *leaf = strrchr(s_menu_path, '/');
        os_text_label(leaf ? leaf + 1 : s_menu_path, name, sizeof name);
        lv_obj_t *caption = label(card, name, &aether_font_26, 0x9caab5);
        lv_obj_set_width(caption, LV_PCT(100));
        lv_label_set_long_mode(caption, LV_LABEL_LONG_MODE_WRAP);
    }
    lv_obj_t *warning = label(card, T(T_DELETE_WARNING), &aether_font_20, 0x9caab5);
    lv_obj_set_width(warning, LV_PCT(100));
    lv_label_set_long_mode(warning, LV_LABEL_LONG_MODE_WRAP);
    menu_button(card, T(T_DELETE), delete_confirmed, NULL, true);
    menu_button(card, T(T_CANCEL), close_modal, NULL, false);
}
static void save_name_cb(lv_event_t *event)
{
    (void)event;
    const char *name = lv_textarea_get_text(s_name_input);
    if (!file_ops_valid_name(name)) {
        show_error(EINVAL, 0);
        return;
    }
    files_job_t *job = job_new(FILES_OPERATION);
    if (!job) {
        show_error(ENOMEM, 0);
        return;
    }
    int error = file_ops_join(s_path, name, job->destination, sizeof job->destination);
    if (error) {
        free(job);
        show_error(error, 0);
        return;
    }
    if (!s_new_folder && !strcmp(job->destination, s_menu_path)) {
        free(job);
        os_modal_close();
        return;
    }
    job->operation = s_new_folder ? FILES_MKDIR : FILES_RENAME;
    if (!s_new_folder) {
        job->sources = heap_caps_calloc(1, sizeof *job->sources, MALLOC_CAP_SPIRAM);
        if (!job->sources) {
            free(job);
            show_error(ENOMEM, 0);
            return;
        }
        strlcpy(job->sources[0], s_menu_path, sizeof job->sources[0]);
        job->count = 1;
    }
    start_operation(job);
}
static void name_cb(lv_event_t *event)
{
    s_new_folder = lv_event_get_user_data(event) != NULL;
    lv_obj_t *card = os_modal_open(OS_MODAL_CENTRE);
    label(card, T(s_new_folder ? T_NEW_FOLDER : T_RENAME), &aether_font_32, 0xe6edf3);
    s_name_input = lv_textarea_create(card);
    lv_obj_set_width(s_name_input, LV_PCT(100));
    lv_obj_set_height(s_name_input, OS_ROW_MIN);
    lv_textarea_set_one_line(s_name_input, true);
    lv_textarea_set_max_length(s_name_input, 255);
    lv_textarea_set_placeholder_text(s_name_input, T(T_NAME));
    lv_obj_set_style_text_font(s_name_input, &aether_font_26, 0);
    if (!s_new_folder) {
        const char *leaf = strrchr(s_menu_path, '/');
        lv_textarea_set_text(s_name_input, leaf ? leaf + 1 : s_menu_path);
    }
    os_input_bind(s_name_input);
    menu_button(card, T(s_new_folder ? T_CREATE : T_SAVE), save_name_cb, NULL, false);
    menu_button(card, T(T_CANCEL), close_modal, NULL, false);
}
static void show_item_menu(int index)
{
    if (index < 0 || index >= s_count) {
        return;
    }
    int error = full_path(index, s_menu_path);
    if (error) {
        show_error(error, 0);
        return;
    }
    lv_obj_t *card = os_modal_open(OS_MODAL_SHEET);
    char name[OS_DIR_NAME_MAX];
    os_text_label(s_entries[index].name, name, sizeof name);
    lv_obj_t *title = label(card, name, &aether_font_26, 0xe6edf3);
    lv_obj_set_width(title, LV_PCT(100));
    lv_label_set_long_mode(title, LV_LABEL_LONG_MODE_WRAP);
    menu_button(card, T(T_RENAME), name_cb, NULL, false);
    menu_button(card, T(T_COPY), clipboard_cb, NULL, false);
    menu_button(card, T(T_MOVE), clipboard_cb, (void *)1, false);
    menu_button(card, T(T_DELETE), delete_cb, NULL, true);
    menu_button(card, T(T_CANCEL), close_modal, NULL, false);
}

static void select_cb(lv_event_t *event)
{
    (void)event;
    if (s_busy || s_loading) {
        return;
    }
    s_selecting = !s_selecting;
    s_selected = 0;
    for (int i = 0; i < s_count; i++) {
        s_entries[i].selected = false;
    }
    os_modal_close();
    build_browser();
}
static void global_menu_cb(lv_event_t *event)
{
    (void)event;
    if (s_busy || s_loading) {
        return;
    }
    lv_obj_t *card = os_modal_open(OS_MODAL_SHEET);
    menu_button(card, T(T_SELECT), select_cb, NULL, false);
    menu_button(card, T(T_NEW_FOLDER), name_cb, (void *)1, false);
    if (s_clip_count) {
        menu_button(card, T(T_PASTE), paste_cb, NULL, false);
    }
    menu_button(card, T(T_CANCEL), close_modal, NULL, false);
}
static void sort_set_cb(lv_event_t *event)
{
    s_sort = (sort_t)(intptr_t)lv_event_get_user_data(event);
    os_modal_close();
    if (s_count > 1) {
        qsort(s_entries, (size_t)s_count, sizeof *s_entries, compare_entries);
    }
    s_scroll = 0;
    s_list = NULL;
    build_browser();
}
/* The sort button's label: the order the list is in. */
static const char *sort_label(void)
{
    if (s_sort == SORT_RECENT) {
        return T(T_SORT_RECENT);
    }
    if (s_sort == SORT_SIZE) {
        return T(T_SORT_SIZE);
    }
    return T(T_SORT_NAME);
}

static void sort_cb(lv_event_t *event)
{
    (void)event;
    if (s_loading || s_busy) {
        return;
    }
    lv_obj_t *card = os_modal_open(OS_MODAL_SHEET);
    menu_button(card, T(T_SORT_NAME), sort_set_cb, (void *)SORT_NAME, false);
    menu_button(card, T(T_SORT_RECENT), sort_set_cb, (void *)SORT_RECENT, false);
    menu_button(card, T(T_SORT_SIZE), sort_set_cb, (void *)SORT_SIZE, false);
    menu_button(card, T(T_CANCEL), close_modal, NULL, false);
}
static void search_changed(lv_event_t *event)
{
    strlcpy(s_query, lv_textarea_get_text(lv_event_get_target(event)), sizeof s_query);
    filter_entries(false);
}
static void search_cb(lv_event_t *event)
{
    (void)event;
    if (s_busy || s_loading) {
        return;
    }
    s_searching = !s_searching;
    if (!s_searching) {
        s_query[0] = 0;
        os_input_hide();
    }
    build_browser();
    if (s_searching && s_search) {
        os_input_focus(s_search);
    }
}
static void cancel_operation_cb(lv_event_t *event)
{
    files_worker_cancel_operation();
    if (event) {
        lv_obj_add_state(lv_event_get_target(event), LV_STATE_DISABLED);
    }
}
static void build_browser(void)
{
    if (!s_root) {
        return;
    }
    bool editing = s_search && lv_obj_has_state(s_search, LV_STATE_FOCUSED);
    int32_t scroll = s_list ? lv_obj_get_scroll_y(s_list) : s_scroll;
    preview_clear();
    s_inspector = NULL;
    if (!os_modal_is_open()) {
        os_input_hide();
    }
    s_list = s_search = s_title = s_count_label = s_progress = s_subtitle = NULL;
    lv_obj_clean(s_root);
    s_wide = lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL);
    lv_obj_set_flex_flow(s_root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_hor(s_root, s_wide ? 32 : 24, 0);
    lv_obj_set_style_pad_ver(s_root, 16, 0);
    lv_obj_set_style_pad_row(s_root, 16, 0);
    lv_obj_set_style_text_font(s_root, &aether_font_26, 0);
    lv_obj_t *head = lv_obj_create(s_root);
    plain(head);
    lv_obj_set_size(head, LV_PCT(100), OS_ROW_MIN);
    lv_obj_set_flex_flow(head, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(head, 16, 0);
    lv_obj_set_flex_align(head, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *titles = lv_obj_create(head);
    plain(titles);
    lv_obj_set_width(titles, 0);
    lv_obj_set_flex_grow(titles, 1);
    lv_obj_set_height(titles, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(titles, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(titles, 6, 0);
    s_title = label(titles, T(T_FILES), &aether_font_32, 0xe6edf3);
    lv_obj_set_width(s_title, LV_PCT(100));
    lv_label_set_long_mode(s_title, LV_LABEL_LONG_MODE_DOTS);
    char path[FILE_OPS_PATH_MAX];
    path_caption(path, sizeof path);
    s_subtitle = label(titles, path, &aether_font_20, 0x9caab5);
    lv_obj_set_width(s_subtitle, LV_PCT(100));
    lv_label_set_long_mode(s_subtitle, LV_LABEL_LONG_MODE_DOTS);
    if (s_selecting) {
        icon_button(head, AETHER_SYM_CLOSE, true, select_cb, NULL);
    } else if (!s_busy) {
        if (s_wide) {
            lv_obj_t *sort = menu_button(head, sort_label(), sort_cb, NULL, false);
            lv_obj_set_size(sort, 176, OS_ROW_MIN);
        }
        icon_button(head, AETHER_SYM_SEARCH, true, search_cb, NULL);
        icon_button(head, "…", false, global_menu_cb, NULL);
    }
    if (s_searching && !s_selecting && !s_busy) {
        s_search = lv_textarea_create(s_root);
        lv_obj_set_size(s_search, LV_PCT(100), OS_ROW_MIN);
        lv_textarea_set_one_line(s_search, true);
        lv_textarea_set_max_length(s_search, QUERY_MAX - 1);
        lv_textarea_set_placeholder_text(s_search, T(T_SEARCH));
        lv_textarea_set_text(s_search, s_query);
        lv_obj_set_style_text_font(s_search, &aether_font_26, 0);
        os_input_bind(s_search);
        lv_obj_add_event_cb(s_search, search_changed, LV_EVENT_VALUE_CHANGED, NULL);
    }
    if (s_busy) {
        lv_obj_t *busy = lv_obj_create(s_root);
        plain(busy);
        lv_obj_set_width(busy, LV_PCT(100));
        lv_obj_set_flex_grow(busy, 1);
        lv_obj_set_flex_flow(busy, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_row(busy, 16, 0);
        lv_obj_set_flex_align(busy, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        label(busy, T(T_OPERATION), &aether_font_32, 0xe6edf3);
        s_progress = label(busy, "", &aether_font_26, 0x9caab5);
        menu_button(busy, T(T_CANCEL), cancel_operation_cb, NULL, false);
        update_count();
        return;
    }
    if (!s_wide) {
        lv_obj_t *bar = lv_obj_create(s_root);
        plain(bar);
        lv_obj_set_size(bar, LV_PCT(100), OS_TOUCH_FLOOR);
        lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(bar, 16, 0);
        s_count_label = label(bar, "", &aether_font_20, 0x9caab5);
        lv_obj_set_width(s_count_label, 0);
        lv_obj_set_flex_grow(s_count_label, 1);
        lv_label_set_long_mode(s_count_label, LV_LABEL_LONG_MODE_DOTS);
        if (!s_selecting) {
            lv_obj_t *sort = menu_button(bar, sort_label(), sort_cb, NULL, false);
            lv_obj_set_size(sort, 176, OS_TOUCH_FLOOR);
        }
    }
    lv_obj_t *body = lv_obj_create(s_root);
    plain(body);
    lv_obj_set_width(body, LV_PCT(100));
    lv_obj_set_flex_grow(body, 1);
    lv_obj_set_flex_flow(body, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(body, 16, 0);
    s_list = os_list_create(body);
    lv_obj_set_width(s_list, 0);
    lv_obj_set_height(s_list, LV_PCT(100));
    lv_obj_set_flex_grow(s_list, 1);
    os_list_set_virtual(s_list, row_height());
    if (s_loading) {
        os_empty(s_list, T(T_LOADING), NULL);
    } else if (s_read_error) {
        os_empty(s_list, T(T_READERROR), NULL);
    } else {
        filter_entries(false);
        lv_obj_update_layout(s_list);
        lv_obj_scroll_to_y(s_list, scroll, LV_ANIM_OFF);
    }
    if (s_wide && !s_selecting && !s_searching && !s_loading && !s_read_error) {
        s_inspector = lv_obj_create(body);
        lv_obj_set_size(s_inspector, LV_PCT(37), LV_PCT(100));
        lv_obj_set_style_bg_color(s_inspector, lv_color_hex(surface()), 0);
        lv_obj_set_style_border_width(s_inspector, 0, 0);
        lv_obj_set_style_pad_all(s_inspector, 16, 0);
        lv_obj_set_style_pad_row(s_inspector, 12, 0);
        lv_obj_set_style_radius(s_inspector, 16, 0);
        lv_obj_set_scrollable(s_inspector, false);
        lv_obj_set_clickable(s_inspector, false);
        lv_obj_set_flex_flow(s_inspector, LV_FLEX_FLOW_COLUMN);
        request_preview();
    }
    if (s_selecting) {
        lv_obj_t *actions = lv_obj_create(s_root);
        plain(actions);
        lv_obj_set_size(actions, LV_PCT(100), OS_ROW_MIN);
        lv_obj_set_flex_flow(actions, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_column(actions, 16, 0);
        lv_obj_t *copy = menu_button(actions, T(T_COPY), clipboard_cb, NULL, false);
        lv_obj_set_width(copy, 0);
        lv_obj_set_flex_grow(copy, 1);
        lv_obj_t *move = menu_button(actions, T(T_MOVE), clipboard_cb, (void *)1, false);
        lv_obj_set_width(move, 0);
        lv_obj_set_flex_grow(move, 1);
        lv_obj_t *del = menu_button(actions, T(T_DELETE), delete_cb, NULL, true);
        lv_obj_set_width(del, 0);
        lv_obj_set_flex_grow(del, 1);
    }
    update_count();
    if (editing && s_search) {
        os_input_focus(s_search);
    }
}
static void request_scan(void)
{
    if (!s_root) {
        return;
    }
    files_job_t *job = job_new(FILES_SCAN);
    if (job) {
        strlcpy(job->path, s_path, sizeof job->path);
    }
    s_loading = files_worker_submit(job);
    s_read_error = s_loading ? 0 : ENOMEM;
    s_selected = 0;
    s_selecting = false;
    s_list = NULL;
    build_browser();
}
static void apply_text(files_result_t *result)
{
    lv_obj_t *body = NULL;
    if (s_detail_body && !strcmp(result->path, s_detail_path)) {
        body = s_detail_body;
    } else if (s_preview_label && !s_preview_image && !strcmp(result->path, s_preview_path)) {
        body = s_preview_label;
    }
    if (!body) {
        return;
    }
    if (result->error) {
        lv_label_set_text(body, T(T_READERROR));
    } else if (result->binary) {
        lv_label_set_text(body, T(T_BINARY));
    } else {
        lv_label_set_text_fmt(body, "%s%s%s", result->text ? result->text : "", result->truncated ? "\n" : "",
            result->truncated ? T(T_TRUNC) : "");
    }
}
/* A folder listing arrived: it becomes the browser. */
static void scan_done(files_result_t *result)
{
    if (s_list) {
        os_list_set(s_list, 0, build_row, NULL);
    }
    free(s_entries);
    free(s_visible);
    s_entries = result->entries;
    s_count = result->count;
    result->entries = NULL;
    s_visible_count = 0;
    s_visible = heap_caps_malloc((size_t)(s_count ? s_count : 1) * sizeof *s_visible, MALLOC_CAP_SPIRAM);
    if (result->error) {
        s_read_error = result->error;
    } else if (s_visible) {
        s_read_error = 0;
    } else {
        s_read_error = ENOMEM;
    }
    s_loading = false;
    if (s_count > 1) {
        qsort(s_entries, (size_t)s_count, sizeof *s_entries, compare_entries);
    }
    if (focus_index() < 0) {
        s_focus[0] = 0;
        for (int i = 0; i < s_count; i++) {
            if (!s_entries[i].directory) {
                strlcpy(s_focus, s_entries[i].name, sizeof s_focus);
                break;
            }
        }
    }
    files_worker_clear(result);
    s_list = NULL;
    build_browser();
    if (s_return_error) {
        s_return_error = false;
        show_error(EIO, 0);
    }
}

/* A copy, move or delete finished: the clipboard drops what it moved. */
static void operation_done(files_result_t *result)
{
    s_busy = false;
    if ((s_operation == FILES_COPY || s_operation == FILES_MOVE) && result->completed > 0) {
        int n = result->completed < s_clip_count ? result->completed : s_clip_count;
        s_clip_count -= n;
        if (s_clip_count) {
            memmove(s_clipboard, s_clipboard + n, (size_t)s_clip_count * sizeof *s_clipboard);
        } else {
            free(s_clipboard);
            s_clipboard = NULL;
        }
    }
    int error = result->error;
    int completed = result->completed;
    files_worker_clear(result);
    for (int i = 0; i < CACHE_SLOTS; i++) {
        if (!s_thumbs[i].pins) {
            thumb_clear(&s_thumbs[i]);
        }
    }
    request_scan();
    if (error) {
        show_error(error, completed);
    }
}

static void poll(lv_timer_t *timer)
{
    (void)timer;
    files_result_t result = {0};
    if (files_worker_take(FILES_SCAN, &result)) {
        scan_done(&result);
    }
    if (files_worker_take(FILES_TEXT, &result)) {
        apply_text(&result);
        files_worker_clear(&result);
    }
    if (files_worker_take(FILES_OPERATION, &result)) {
        operation_done(&result);
    }
    if (s_busy && s_progress) {
        char bytes[32];
        os_storage_format_bytes(files_worker_bytes(), bytes, sizeof bytes);
        lv_label_set_text_fmt(s_progress, T(T_PROGRESS), files_worker_completed(), s_operation_count, bytes);
    }
    thumb_retry();
}
static void resize_later(lv_timer_t *timer)
{
    (void)timer;
    s_resize = NULL;
    if (s_detail_root) {
        return;
    }
    if (s_list) {
        s_scroll = lv_obj_get_scroll_y(s_list);
    }
    os_modal_close();
    build_browser();
}
static void resized(lv_event_t *event)
{
    if (lv_event_get_target(event) != s_root) {
        return;
    }
    bool wide = lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL);
    if (wide != s_wide && !s_resize) {
        s_resize = lv_timer_create(resize_later, 0, NULL);
        lv_timer_set_repeat_count(s_resize, 1);
    }
}
static bool on_back(void)
{
    if (s_busy) {
        files_worker_cancel_operation();
        return true;
    }
    if (s_selecting) {
        select_cb(NULL);
        return true;
    }
    if (s_searching) {
        s_searching = false;
        s_query[0] = 0;
        os_input_hide();
        build_browser();
        return true;
    }
    if (!strcmp(s_path, OS_SD_ROOT)) {
        return false;
    }
    if (s_history_count) {
        visit_t *visit = &s_history[--s_history_count];
        strlcpy(s_path, visit->path, sizeof s_path);
        strlcpy(s_query, visit->query, sizeof s_query);
        s_scroll = visit->scroll;
        s_searching = s_query[0] != 0;
    } else {
        char *slash = strrchr(s_path, '/');
        if (slash) {
            *slash = 0;
        }
        if (strlen(s_path) < strlen(OS_SD_ROOT)) {
            strlcpy(s_path, OS_SD_ROOT, sizeof s_path);
        }
        s_scroll = 0;
        s_query[0] = 0;
    }
    s_focus[0] = 0;
    request_scan();
    return true;
}
static void on_create(lv_obj_t *root)
{
    s_root = root;
    s_handoff = false;
    s_busy = s_selecting = false;
    s_read_error = 0;
    s_selected = 0;
    if (!s_restore) {
        strlcpy(s_path, OS_SD_ROOT, sizeof s_path);
        s_query[0] = s_focus[0] = 0;
        s_scroll = 0;
        s_history_count = 0;
        s_searching = false;
    }
    s_restore = false;
    s_poll = lv_timer_create(poll, 40, NULL);
    lv_obj_add_event_cb(root, resized, LV_EVENT_SIZE_CHANGED, NULL);
    request_scan();
}
static void on_resume(void)
{
    bool wide = lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL);
    if (wide != s_wide) {
        build_browser();
    } else if (s_wide) {
        request_preview(); /* Reading did not mutate or reset the list. */
    }
}
static void on_destroy(void)
{
    os_modal_close();
    preview_clear();
    files_worker_cancel_all();
    if (s_poll) {
        lv_timer_delete(s_poll);
        s_poll = NULL;
    }
    if (s_resize) {
        lv_timer_delete(s_resize);
        s_resize = NULL;
    }
    if (s_root) {
        lv_obj_clean(s_root); /* Release descriptor bindings before the cache. */
    }
    for (int i = 0; i < CACHE_SLOTS; i++) {
        thumb_clear(&s_thumbs[i]);
    }
    free(s_entries);
    free(s_visible);
    s_entries = NULL;
    s_visible = NULL;
    s_count = s_visible_count = 0;
    s_root = s_list = s_search = s_inspector = s_progress = s_title = s_subtitle = s_count_label = NULL;
    s_detail_root = s_detail_body = NULL;
    s_loading = s_busy = false;
    if (!s_handoff) {
        free(s_clipboard);
        s_clipboard = NULL;
        s_clip_count = 0;
    }
}
static const os_app_t FILES_APP = {
    .id = "files",
    .name = files_name,
    .icon = AETHER_SYM_FILES,
    .color = 0x2f9e44,
    .needs_sd = true,
    .on_create = on_create,
    .on_back = on_back,
    .on_destroy = on_destroy,
    .on_resume = on_resume,
};
void app_files_register(void)
{
    files_worker_init();
    os_app_register(&FILES_APP);
}
