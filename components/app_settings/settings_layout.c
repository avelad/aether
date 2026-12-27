/* Settings owns its page composition; widgets and drafts survive rotation. */
#include "settings_internal.h"
#include "aether_font.h"
#include "aether_icons.h"
#include "os_metrics.h"
#include "os_palette.h"
#include "os_ui.h"
#include <stdlib.h>
#include <string.h>

typedef struct settings_page {
    lv_obj_t *root, *grid, *group, *heading, *card, *feedback;
    lv_timer_t *feedback_timer, *arm_timer;
    lv_obj_t *armed;
    char *arm_text;
    bool pending, ready;
    struct settings_page *next;
} settings_page_t;
#include "app_settings_i18n_Q.inc"
const char *settings_q(int id)
{
    const char *s = Q_STR[os_i18n_lang()][id];
    return s ? s : Q_STR[OS_LANG_EN][id];
}
static settings_page_t *s_pages;
static void prepare(void *data);
static void row_layout(lv_obj_t *row);

static settings_page_t *page_for(lv_obj_t *o)
{
    for (; o; o = lv_obj_get_parent(o)) {
        for (settings_page_t *p = s_pages; p; p = p->next) {
            if (p->root == o) {
                return p;
            }
        }
    }
    return NULL;
}
static settings_page_t *page_root(lv_obj_t *o)
{
    settings_page_t *p = page_for(o);
    return p && p->root == o ? p : NULL;
}
static lv_obj_t *plain(lv_obj_t *parent)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(o, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_clickable(o, false);
    lv_obj_set_scrollable(o, false);
    return o;
}
static lv_obj_t *label(lv_obj_t *parent, const char *text, const lv_font_t *font)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, text);
    lv_obj_set_width(l, LV_PCT(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(OS_C_TEXT), 0);
    return l;
}
static void schedule(settings_page_t *p)
{
    if (p && !p->pending) {
        p->pending = true;
        lv_async_call(prepare, p);
    }
}
static void new_group(settings_page_t *p)
{
    p->group = plain(p->grid);
    lv_obj_set_style_pad_row(p->group, 16, 0);
    p->heading = p->card = NULL;
}
lv_obj_t *settings_page_parent(lv_obj_t *root)
{
    settings_page_t *p = page_root(root);
    return p ? p->group : root;
}
lv_obj_t *settings_note_create(lv_obj_t *parent)
{
    lv_obj_t *l = label(settings_page_parent(parent), "", &aether_font_26);
    lv_obj_set_style_text_color(l, lv_color_hex(OS_C_DIM), 0);
    return l;
}
void settings_hint(lv_obj_t *parent, const char *text)
{
    lv_label_set_text(settings_note_create(parent), text);
}
lv_obj_t *settings_group_head(lv_obj_t *root, const char *text)
{
    settings_page_t *p = page_root(root);
    lv_obj_t *parent = root;
    if (p) {
        if (p->heading || (p->card && lv_obj_get_child_count(p->card))) {
            new_group(p);
        }
        parent = p->group;
    }
    lv_obj_t *h = label(parent, text, &aether_font_20);
    lv_obj_set_style_text_color(h, lv_color_hex(OS_C_DIM), 0);
    if (p) {
        p->heading = h;
        lv_obj_move_to_index(h, 0);
        schedule(p);
    }
    return h;
}
lv_obj_t *settings_card(lv_obj_t *root)
{
    settings_page_t *p = page_root(root);
    if (p) {
        if (p->card) {
            new_group(p);
        }
        root = p->group;
    }
    lv_obj_t *c = plain(root);
    bool detail = page_for(c) != NULL;
    lv_obj_set_style_text_font(c, &aether_font_20, 0);
    uint32_t color;
    if (detail) {
        if (os_ui_panel_amoled()) {
            color = 0x0e161e;
        } else {
            color = 0x101820;
        }
    } else {
        color = OS_C_CARD;
    }
    lv_obj_set_style_bg_color(c, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(c, detail ? 16 : 14, 0);
    lv_obj_set_style_pad_hor(c, detail ? 24 : 14, 0);
    lv_obj_set_style_pad_ver(c, detail ? 16 : 4, 0);
    lv_obj_set_style_pad_row(c, detail ? 16 : 2, 0);
    if (p) {
        p->card = c;
    }
    schedule(page_for(c));
    return c;
}
static void page_layout(settings_page_t *p)
{
    if (!p->ready) {
        return;
    }
    int32_t w = lv_obj_get_content_width(p->root);
    if (w < 1) {
        return;
    }
    bool wide = lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL);
    uint32_t n = lv_obj_get_child_count(p->grid);
    uint32_t visible = 0;
    for (uint32_t i = 0; i < n; ++i) {
        lv_obj_t *g = lv_obj_get_child(p->grid, i);
        if (!lv_obj_is_hidden(g)) {
            visible++;
        }
    }
    lv_obj_set_flex_flow(p->grid, wide ? LV_FLEX_FLOW_ROW_WRAP : LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_column(p->grid, 24, 0);
    lv_obj_set_style_pad_row(p->grid, wide ? 24 : 48, 0);
    for (uint32_t i = 0; i < n; ++i) {
        lv_obj_t *g = lv_obj_get_child(p->grid, i);
        int32_t width;
        if (wide) {
            if (visible > 1) {
                width = (w - 24) / 2;
            } else {
                width = LV_MIN(w, 640);
            }
        } else {
            width = w;
        }
        lv_obj_set_width(g, width);
    }
    if (p->feedback) {
        lv_obj_set_width(p->feedback, LV_MIN(w, 640));
        lv_obj_align(p->feedback, LV_ALIGN_BOTTOM_MID, 0, -16);
    }
}
static void resized(lv_event_t *e)
{
    schedule(lv_event_get_user_data(e));
}
static void page_gone(lv_event_t *e)
{
    settings_page_t *p = lv_event_get_user_data(e);
    lv_obj_remove_event_cb(p->root, resized);
    lv_async_call_cancel(prepare, p);
    if (p->feedback_timer) {
        lv_timer_delete(p->feedback_timer);
    }
    if (p->arm_timer) {
        lv_timer_delete(p->arm_timer);
    }
    free(p->arm_text);
    settings_page_t **at = &s_pages;
    while (*at && *at != p) {
        at = &(*at)->next;
    }
    if (*at) {
        *at = p->next;
    }
    free(p);
}
lv_obj_t *settings_detail_root(lv_obj_t *root, const char *title)
{
    settings_page_t *p = calloc(1, sizeof *p);
    if (!p) {
        return settings_card(root);
    }
    p->root = root;
    p->next = s_pages;
    s_pages = p;
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_hor(root, 32, 0);
    lv_obj_set_style_pad_ver(root, 24, 0);
    lv_obj_set_style_pad_row(root, 24, 0);
    lv_obj_set_scrollable(root, true);
    lv_obj_set_scroll_dir(root, LV_DIR_VER);
    label(root, title, &aether_font_32);
    p->grid = plain(root);
    lv_obj_set_flex_align(p->grid, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    new_group(p);
    lv_obj_add_event_cb(root, page_gone, LV_EVENT_DELETE, p);
    lv_obj_add_event_cb(root, resized, LV_EVENT_SIZE_CHANGED, p);
    schedule(p);
    return settings_card(root);
}
static int32_t text_height(lv_obj_t *o, int32_t width)
{
    if (!lv_obj_check_type(o, &lv_label_class)) {
        return lv_obj_get_height(o);
    }
    lv_point_t size;
    lv_text_get_size(&size, lv_label_get_text(o), lv_obj_get_style_text_font(o, 0), 0, 0, LV_MAX(width, 1),
        LV_TEXT_FLAG_NONE);
    return size.y;
}
static void row_resized(lv_event_t *e)
{
    row_layout(lv_event_get_current_target(e));
}
static void row_layout(lv_obj_t *r)
{
    if (lv_obj_get_child_count(r) < 2) {
        return;
    }
    lv_obj_t *key = lv_obj_get_child(r, 0);
    if (!lv_obj_check_type(key, &lv_label_class)) {
        return;
    }
    int32_t width = lv_obj_get_content_width(r);
    if (width < OS_TOUCH_FLOOR) {
        return;
    }
    uint32_t count = lv_obj_get_child_count(r);
    bool input = false;
    int32_t controls = 0;
    for (uint32_t i = 1; i < count; ++i) {
        lv_obj_t *o = lv_obj_get_child(r, i);
        if (lv_obj_is_ignore_layout(o)) {
            continue;
        }
        input |= lv_obj_check_type(o, &lv_textarea_class);
        if (lv_obj_check_type(o, &lv_label_class) && count == 2) {
            lv_obj_set_width(o, width * 45 / 100);
        }
        if (!lv_obj_check_type(o, &lv_textarea_class)) {
            controls += lv_obj_get_width(o) + 16;
        }
    }
    int32_t available = LV_MAX(1, width - controls - 16);
    int32_t key_height = text_height(key, available);
    bool stacked = input || controls > width * 65 / 100 ||
                   key_height > 2 * lv_obj_get_style_text_font(key, 0)->line_height;
    lv_obj_set_flex_flow(r, stacked ? LV_FLEX_FLOW_ROW_WRAP : LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_gap(r, 16, 0);
    lv_obj_set_width(key, stacked ? LV_PCT(100) : 0);
    lv_obj_set_flex_grow(key, stacked ? 0 : 1);
    lv_label_set_long_mode(key, LV_LABEL_LONG_MODE_WRAP);
    int32_t h = text_height(key, stacked ? width : LV_MAX(88, width - controls));
    if (stacked) {
        int32_t max_h = OS_ROW_MIN;
        for (uint32_t i = 1; i < count; ++i) {
            lv_obj_t *o = lv_obj_get_child(r, i);
            if (lv_obj_is_ignore_layout(o)) {
                continue;
            }
            if (lv_obj_check_type(o, &lv_textarea_class)) {
                lv_obj_set_width(o, 0);
                lv_obj_set_flex_grow(o, 1);
                lv_obj_set_style_min_width(o, 96, 0);
            } else if (lv_obj_get_width(o) > width) {
                lv_obj_set_width(o, width);
            }
            max_h = LV_MAX(max_h, lv_obj_get_height(o));
        }
        h += 16 + max_h;
    } else {
        for (uint32_t i = 1; i < count; ++i) {
            lv_obj_t *o = lv_obj_get_child(r, i);
            if (lv_obj_check_type(o, &lv_label_class)) {
                h = LV_MAX(h, text_height(o, width * 45 / 100));
            }
        }
    }
    lv_obj_set_height(r, LV_MAX(OS_ROW_MIN, h + 32));
}
lv_obj_t *settings_row(lv_obj_t *parent, const char *text)
{
    lv_obj_t *r = plain(parent);
    lv_obj_set_height(r, OS_ROW_MIN);
    lv_obj_set_clickable(r, true);
    lv_obj_set_style_pad_ver(r, 16, 0);
    lv_obj_set_style_pad_column(r, 16, 0);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *l = label(r, text, &aether_font_26);
    lv_obj_set_width(l, LV_SIZE_CONTENT);
    lv_obj_add_event_cb(r, row_resized, LV_EVENT_SIZE_CHANGED, NULL);
    return r;
}
lv_obj_t *settings_stacked(lv_obj_t *parent, const char *text)
{
    lv_obj_t *r = plain(parent);
    lv_obj_set_style_min_height(r, OS_ROW_MIN, 0);
    lv_obj_set_style_pad_ver(r, 16, 0);
    lv_obj_set_style_pad_row(r, 8, 0);
    label(r, text, &aether_font_26);
    return r;
}
lv_obj_t *settings_value_row(lv_obj_t *card, const char *key, const char *value)
{
    lv_obj_t *r = settings_row(card, key);
    lv_obj_t *v = label(r, value, &aether_font_20);
    lv_obj_set_style_text_color(v, lv_color_hex(OS_C_DIM), 0);
    lv_obj_set_style_text_align(v, LV_TEXT_ALIGN_RIGHT, 0);
    return v;
}
void settings_info_row(lv_obj_t *card, const char *k, const char *v)
{
    (void)settings_value_row(card, k, v);
}
void settings_style_button(lv_obj_t *b)
{
    int32_t h = lv_obj_get_style_height(b, 0);
    /* Compact selectors retain their drawing and the existing extended target. */
    if (h == OS_CHIP_H) {
        return;
    }
    if (h < OS_TOUCH_FLOOR || h == LV_SIZE_CONTENT) {
        h = OS_ROW_MIN;
    }
    lv_obj_set_height(b, h);
    lv_obj_set_style_min_width(b, OS_TOUCH_FLOOR, 0);
    lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_pad_hor(b, 24, 0);
    for (uint32_t i = 0; i < lv_obj_get_child_count(b); ++i) {
        lv_obj_t *l = lv_obj_get_child(b, i);
        if (!lv_obj_check_type(l, &lv_label_class)) {
            continue;
        }
        const lv_font_t *font = lv_obj_get_style_text_font(l, 0);
        if (font != &aether_icons_20 && font != &aether_icons_28) {
            lv_obj_set_style_text_font(l, &aether_font_26, 0);
        }
        lv_obj_set_width(l, LV_PCT(100));
        lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_center(l);
    }
}
static void style_tree(lv_obj_t *o)
{
    if (lv_obj_check_type(o, &lv_button_class)) {
        settings_style_button(o);
    }
    if (lv_obj_check_type(o, &lv_switch_class)) {
        lv_obj_set_size(o, 52, 30);
        os_touch_reach(o, 52, 30);
    }
    if (lv_obj_check_type(o, &lv_dropdown_class)) {
        lv_obj_set_height(o, OS_ROW_MIN);
        lv_obj_set_style_text_font(o, &aether_font_20, 0);
        lv_obj_set_style_radius(o, 12, 0);
    }
    if (lv_obj_check_type(o, &lv_textarea_class)) {
        lv_obj_set_height(o, OS_ROW_MIN);
        lv_obj_set_style_text_font(o, &aether_font_26, 0);
        lv_obj_set_style_radius(o, 12, 0);
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); ++i) {
        style_tree(lv_obj_get_child(o, i));
    }
    /* Only rows made here carry this callback. */
    for (uint32_t i = 0; i < lv_obj_get_event_count(o); ++i) {
        lv_event_dsc_t *d = lv_obj_get_event_dsc(o, i);
        if (lv_event_dsc_get_cb(d) == row_resized) {
            row_layout(o);
            break;
        }
    }
}
static void prepare(void *data)
{
    settings_page_t *p = data;
    p->pending = false;
    p->ready = true;
    page_layout(p);
    style_tree(p->grid);
}
static void feedback_expired(lv_timer_t *t)
{
    settings_page_t *p = lv_timer_get_user_data(t);
    p->feedback_timer = NULL;
    lv_obj_set_hidden(p->feedback, true);
}
void settings_feedback(lv_obj_t *origin, const char *text, bool error)
{
    settings_page_t *p = page_for(origin);
    if (!p) {
        return;
    }
    if (!p->feedback) {
        p->feedback = plain(p->root);
        lv_obj_set_floating(p->feedback, true);
        lv_obj_set_style_bg_opa(p->feedback, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(p->feedback, 16, 0);
        lv_obj_set_style_pad_all(p->feedback, 24, 0);
        label(p->feedback, text, &aether_font_26);
    } else {
        lv_label_set_text(lv_obj_get_child(p->feedback, 0), text);
    }
    lv_obj_set_style_bg_color(p->feedback, lv_color_hex(error ? 0x41252a : 0x24302d), 0);
    lv_obj_set_hidden(p->feedback, false);
    lv_obj_move_foreground(p->feedback);
    if (p->feedback_timer) {
        lv_timer_delete(p->feedback_timer);
        p->feedback_timer = NULL;
    }
    if (!error) {
        p->feedback_timer = lv_timer_create(feedback_expired, 3000, p);
        lv_timer_set_repeat_count(p->feedback_timer, 1);
    }
    page_layout(p);
}
void settings_refresh(lv_obj_t *origin)
{
    schedule(page_for(origin));
}

void settings_confirm_reset(lv_obj_t *origin)
{
    settings_page_t *p = page_for(origin);
    if (!p) {
        return;
    }
    if (p->arm_timer) {
        lv_timer_delete(p->arm_timer);
        p->arm_timer = NULL;
    }
    if (p->armed) {
        lv_obj_remove_state(p->armed, LV_STATE_USER_1);
        lv_obj_t *l = lv_obj_get_child(p->armed, 0);
        if (l && p->arm_text) {
            lv_label_set_text(l, p->arm_text);
        }
    }
    p->armed = NULL;
    free(p->arm_text);
    p->arm_text = NULL;
}
static void arm_expired(lv_timer_t *timer)
{
    settings_page_t *p = lv_timer_get_user_data(timer);
    p->arm_timer = NULL;
    settings_confirm_reset(p->root);
}
bool settings_confirm_action(lv_obj_t *button, const char *normal, const char *confirm)
{
    settings_page_t *p = page_for(button);
    if (!p) {
        return false;
    }
    bool confirmed = p->armed == button && lv_obj_has_state(button, LV_STATE_USER_1);
    settings_confirm_reset(button);
    if (confirmed) {
        return true;
    }
    p->armed = button;
    p->arm_text = strdup(normal);
    lv_obj_add_state(button, LV_STATE_USER_1);
    lv_label_set_text(lv_obj_get_child(button, 0), confirm);
    p->arm_timer = lv_timer_create(arm_expired, 5000, p);
    lv_timer_set_repeat_count(p->arm_timer, 1);
    return false;
}

void settings_group_visible(lv_obj_t *card, bool visible)
{
    settings_page_t *p = page_for(card);
    lv_obj_t *group = card ? lv_obj_get_parent(card) : NULL;
    if (!p || !group || lv_obj_get_parent(group) != p->grid) {
        return;
    }
    if (lv_obj_is_hidden(group) == !visible) {
        return;
    }
    lv_obj_set_hidden(group, !visible);
    schedule(p);
}
