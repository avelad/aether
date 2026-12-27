#include "os_list.h"

#include <stdlib.h>
#include <stdint.h>

#include "os_i18n.h"
#include "os_metrics.h"
#include "os_palette.h"
#include "os_ui.h"

#define DEFAULT_PAGE         60
#define ROW_GAP              8
#define OVERSCAN_ROWS        8
#define SCROLL_TAP_SETTLE_MS 120

#include "os_list_i18n_T.inc"

static const char *T(int id)
{
    const char *s = T_STR[os_i18n_lang()][id];
    return s ? s : T_STR[OS_LANG_EN][id];
}

typedef struct {
    lv_obj_t *obj;
    int index;
} mounted_row_t;

typedef struct {
    int total;
    int shown;
    int page;
    int virtual_height;
    mounted_row_t *mounted;
    int mounted_n;
    int mounted_cap;
    bool updating;
    bool has_scrolled;
    uint32_t last_scroll_tick;
    lv_obj_t *blocked_press_obj;
    lv_timer_t *resize_timer;   /* a SIZE_CHANGED waiting for the layout to settle */
    os_list_row_cb row;
    void *user;
} list_state_t;

static void render(lv_obj_t *list);
static void virtual_update(lv_obj_t *list);

static void free_state_cb(lv_event_t *e)
{
    list_state_t *st = lv_event_get_user_data(e);
    if (st->resize_timer) {
        lv_timer_delete(st->resize_timer);
    }
    free(st->mounted);
    free(st);
}

static bool virtual_available(const list_state_t *st)
{
    return st->virtual_height > 0 && st->total >= 0 &&
           (int64_t)st->total * ((int64_t)st->virtual_height + ROW_GAP) < LV_COORD_MAX;
}

static bool contains_active(lv_obj_t *list, lv_obj_t *row)
{
    lv_obj_t *obj = lv_indev_get_active_obj();
    while (obj && obj != list) {
        if (obj == row) {
            return true;
        }
        obj = lv_obj_get_parent(obj);
    }
    return false;
}

static void resize_settled_cb(lv_timer_t *t)
{
    lv_obj_t *list = lv_timer_get_user_data(t);
    list_state_t *st = lv_obj_get_user_data(list);
    st->resize_timer = NULL;          /* one-shot: LVGL deletes it after this */
    if (virtual_available(st)) {
        virtual_update(list);
    }
}

/* A RESIZE IS ANSWERED AFTER THE LAYOUT, NEVER INSIDE IT.
 *
 * SIZE_CHANGED arrives in the middle of lv_obj_update_layout(), and answering
 * it there by mounting rows made the layout chase itself. Creating any widget
 * calls lv_obj_refresh_self_size(), and a button is born LV_SIZE_CONTENT, so
 * every new row cleared the list's h_layout: on the next pass the list fell
 * back to its own style height (130 px, LVGL's default), the flex grew it back
 * to the viewport, and each of those two sizes fired SIZE_CHANGED again --
 * the short one unmounting rows, the tall one mounting them, which cleared
 * h_layout once more. LVGL gives up after LV_OBJ_LAYOUT_UPDATE_MAX_PASSES and
 * says nothing (its assert is off), so it looked like nothing at all: just
 * every relayout of a screen holding a list longer than the overscan window
 * costing ~0.8 s on the P4, measured on V1, with the clock
 * ticking over enough to trigger one. All 0.8 s under the UI lock.
 *
 * By the time a zero-period timer runs, the size has settled; mounting then
 * costs one more pass, and the next resize finds nothing to change. */
static void virtual_scroll_cb(lv_event_t *e)
{
    lv_obj_t *list = lv_event_get_target(e);
    list_state_t *st = lv_obj_get_user_data(list);
    if (!st) {
        return;
    }
    if (lv_event_get_code(e) == LV_EVENT_SIZE_CHANGED) {
        if (!st->resize_timer && virtual_available(st)) {
            st->resize_timer = lv_timer_create(resize_settled_cb, 0, list);
            if (st->resize_timer) {
                lv_timer_set_repeat_count(st->resize_timer, 1);
            }
        }
        return;
    }
    if (!st->updating) {
        st->last_scroll_tick = lv_tick_get();
        st->has_scrolled = true;
    }
    if (virtual_available(st)) {
        virtual_update(list);
    }
}

static void row_press_cb(lv_event_t *e)
{
    lv_obj_t *list = lv_event_get_user_data(e);
    list_state_t *st = lv_obj_get_user_data(list);
    if (!st) {
        return;
    }
    st->blocked_press_obj =
        (lv_obj_is_scrolling(list) ||
            (st->has_scrolled && lv_tick_elaps(st->last_scroll_tick) < SCROLL_TAP_SETTLE_MS))
            ? lv_event_get_target(e)
            : NULL;
}

static void guard_row_tree(lv_obj_t *obj, lv_obj_t *list)
{
    if (lv_obj_is_clickable(obj)) {
        lv_obj_add_event_cb(obj, row_press_cb, LV_EVENT_PRESSED, list);
    }
    uint32_t n = lv_obj_get_child_count(obj);
    for (uint32_t i = 0; i < n; i++) {
        guard_row_tree(lv_obj_get_child(obj, i), list);
    }
}

static bool virtual_add(lv_obj_t *list, list_state_t *st, int index)
{
    uint32_t before = lv_obj_get_child_count(list);
    st->row(list, index, st->user);
    if (lv_obj_get_child_count(list) != before + 1) {
        while (lv_obj_get_child_count(list) > before) {
            lv_obj_delete(lv_obj_get_child(list, -1));
        }
        LV_LOG_WARN("os_list virtual row must create one direct child");
        return false;
    }

    lv_obj_t *obj = lv_obj_get_child(list, -1);
    guard_row_tree(obj, list);
    lv_obj_set_y(obj, index * (st->virtual_height + ROW_GAP));
    st->mounted[st->mounted_n++] = (mounted_row_t){obj, index};
    return true;
}

/* The first child is a transparent extent. It keeps the scrollbar tied to the
 * whole data set even though only nearby rows have LVGL objects. */
static void virtual_render(lv_obj_t *list, int32_t scroll_y)
{
    list_state_t *st = lv_obj_get_user_data(list);
    st->updating = true;
    lv_obj_clean(list);
    st->mounted_n = 0;
    st->blocked_press_obj = NULL;

    lv_obj_t *extent = lv_obj_create(list);
    int64_t height = (int64_t)st->total * (st->virtual_height + ROW_GAP);
    if (height > 0) {
        height -= ROW_GAP;
    }
    lv_obj_set_size(extent, 1, (int32_t)height);
    lv_obj_set_style_bg_opa(extent, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(extent, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(extent, 0, LV_PART_MAIN);
    lv_obj_set_clickable(extent, false);
    lv_obj_set_scrollable(extent, false);

    lv_obj_update_layout(list);
    lv_obj_scroll_to_y(list, scroll_y, LV_ANIM_OFF);
    st->updating = false;
    virtual_update(list);
}

static void virtual_update(lv_obj_t *list)
{
    list_state_t *st = lv_obj_get_user_data(list);
    if (!st || st->updating || !st->row || st->total <= 0) {
        return;
    }
    st->updating = true;

    const int pitch = st->virtual_height + ROW_GAP;
    int32_t y = lv_obj_get_scroll_y(list);
    if (y < 0) {
        y = 0;
    }
    int32_t viewport = lv_obj_get_height(list);
    if (viewport < st->virtual_height) {
        viewport = st->virtual_height;
    }
    int first = y / pitch - OVERSCAN_ROWS;
    if (first < 0) {
        first = 0;
    }
    int last = (int)(((int64_t)y + viewport + pitch - 1) / pitch) + OVERSCAN_ROWS;
    if (last > st->total) {
        last = st->total;
    }
    if (first > last) {
        first = last;
    }

    int missing = 0;
    for (int i = first; i < last; i++) {
        bool found = false;
        for (int j = 0; j < st->mounted_n; j++) {
            if (st->mounted[j].index == i) {
                found = true;
                break;
            }
        }
        if (!found) {
            missing++;
        }
    }
    int required = st->mounted_n + missing;
    if (required > st->mounted_cap) {
        mounted_row_t *rows = realloc(st->mounted, (size_t)required * sizeof(*rows));
        if (!rows) {
            st->updating = false;
            return;
        }
        st->mounted = rows;
        st->mounted_cap = required;
    }

    for (int j = st->mounted_n - 1; j >= 0; j--) {
        mounted_row_t row = st->mounted[j];
        if ((row.index >= first && row.index < last) || contains_active(list, row.obj)) {
            continue;
        }
        lv_obj_delete(row.obj);
        st->mounted[j] = st->mounted[--st->mounted_n];
    }
    for (int i = first; i < last; i++) {
        bool found = false;
        for (int j = 0; j < st->mounted_n; j++) {
            if (st->mounted[j].index == i) {
                found = true;
                break;
            }
        }
        if (!found && !virtual_add(list, st, i)) {
            break;
        }
    }
    st->updating = false;
}

static void more_cb(lv_event_t *e)
{
    lv_obj_t *list = (lv_obj_t *)lv_event_get_user_data(e);
    list_state_t *st = lv_obj_get_user_data(list);
    if (!st) {
        return;
    }
    st->shown += st->page;
    render(list);
}

static void render(lv_obj_t *list)
{
    list_state_t *st = lv_obj_get_user_data(list);
    if (!st || !st->row) {
        return;
    }

    if (virtual_available(st)) {
        lv_obj_set_layout(list, LV_LAYOUT_NONE);
        virtual_render(list, 0);
        return;
    }
    if (st->virtual_height > 0) {
        lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
    }

    lv_obj_clean(list);

    int upto = st->total < st->shown ? st->total : st->shown;
    for (int i = 0; i < upto; i++) {
        uint32_t before = lv_obj_get_child_count(list);
        st->row(list, i, st->user);
        for (uint32_t j = before; j < lv_obj_get_child_count(list); j++) {
            guard_row_tree(lv_obj_get_child(list, (int32_t)j), list);
        }
    }

    if (st->total > upto) {
        lv_obj_t *more = lv_button_create(list);
        lv_obj_set_width(more, LV_PCT(100));
        lv_obj_set_style_bg_color(more, lv_color_hex(OS_C_BTN), LV_PART_MAIN);
        lv_obj_set_style_radius(more, 10, LV_PART_MAIN);
        lv_obj_set_style_shadow_width(more, 0, LV_PART_MAIN);
        lv_obj_add_event_cb(more, more_cb, LV_EVENT_CLICKED, list);
        lv_obj_t *l = lv_label_create(more);
        const char *txt = T(T_MORE);
        lv_label_set_text_fmt(l, "%s  (%d/%d)", txt, upto, st->total);
        lv_obj_center(l);
    }
}

lv_obj_t *os_list_create(lv_obj_t *parent)
{
    lv_obj_t *list = lv_obj_create(parent);
    lv_obj_set_width(list, LV_PCT(100));
    lv_obj_set_flex_grow(list, 1);
    lv_obj_set_style_bg_opa(list, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(list, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(list, 0, LV_PART_MAIN);
    os_corner_list_end(list, 0);
    lv_obj_set_style_pad_row(list, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scroll_dir(list, LV_DIR_VER);
    lv_obj_add_event_cb(list, virtual_scroll_cb, LV_EVENT_SCROLL, NULL);
    lv_obj_add_event_cb(list, virtual_scroll_cb, LV_EVENT_SIZE_CHANGED, NULL);

    list_state_t *st = calloc(1, sizeof(list_state_t));
    if (st) {
        st->page = DEFAULT_PAGE;
        lv_obj_set_user_data(list, st);
        lv_obj_add_event_cb(list, free_state_cb, LV_EVENT_DELETE, st);
    }
    return list;
}

void os_list_set(lv_obj_t *list, int total, os_list_row_cb row, void *user)
{
    list_state_t *st = lv_obj_get_user_data(list);
    if (!st) {
        return;
    }
    st->total = total;
    st->row = row;
    st->user = user;
    st->shown = st->page;
    render(list);
}

void os_list_update(lv_obj_t *list, int total, os_list_row_cb row, void *user)
{
    list_state_t *st = lv_obj_get_user_data(list);
    if (!st) {
        return;
    }
    const int32_t y = lv_obj_get_scroll_y(list);
    st->total = total;
    st->row = row;
    st->user = user;
    if (st->shown < st->page) {
        st->shown = st->page;
    }
    if (virtual_available(st)) {
        lv_obj_set_layout(list, LV_LAYOUT_NONE);
        virtual_render(list, y);
        return;
    }
    render(list);
    lv_obj_update_layout(list);
    lv_obj_scroll_to_y(list, y, LV_ANIM_OFF);
}

void os_list_refresh(lv_obj_t *list)
{
    list_state_t *st = lv_obj_get_user_data(list);
    if (!st) {
        return;
    }
    if (st->shown < st->page) {
        st->shown = st->page;
    }
    if (virtual_available(st)) {
        virtual_render(list, lv_obj_get_scroll_y(list));
    } else {
        render(list);
    }
}

void os_list_set_page_size(lv_obj_t *list, int rows)
{
    list_state_t *st = lv_obj_get_user_data(list);
    if (st && rows > 0) {
        st->page = rows;
    }
}

void os_list_set_virtual(lv_obj_t *list, int row_height)
{
    list_state_t *st = lv_obj_get_user_data(list);
    if (!st || row_height <= 0 || row_height >= LV_COORD_MAX - ROW_GAP) {
        return;
    }
    st->virtual_height = row_height;
    lv_obj_set_layout(list, LV_LAYOUT_NONE);
}

bool os_list_click_blocked(lv_obj_t *list, lv_event_t *event)
{
    if (!list || !event) {
        return false;
    }
    if (!lv_indev_active()) {
        return false;
    }
    list_state_t *st = lv_obj_get_user_data(list);
    if (!st) {
        return false;
    }
    lv_obj_t *target = lv_event_get_target(event);
    bool blocked = st->blocked_press_obj == target;
    if (blocked) {
        st->blocked_press_obj = NULL;
    }
    return blocked || os_ui_was_drag() ||
           (st->has_scrolled && lv_tick_elaps(st->last_scroll_tick) < SCROLL_TAP_SETTLE_MS);
}
