/* Control-center composition. The configuration retains every stable ID,
 * including controls temporarily unavailable on the attached hardware. */
#include "settings_internal.h"
#include "os_ctrl.h"
#include "os_notify.h"
#include "os_palette.h"
#include "os_ui.h"
#include "os_metrics.h"
#include "aether_font.h"
#include "aether_icons.h"
#include <stdint.h>
#include <string.h>
#include "app_settings_i18n_C.inc"

static const char *C(int id)
{
    const char *s = C_STR[os_i18n_lang()][id];
    return s ? s : C_STR[OS_LANG_EN][id];
}

typedef struct {
    lv_obj_t *root, *body, *extra, *list, *drag;
    int selected, drag_from;
    lv_point_t press;
    bool expanded, moved, error;
} control_editor_t;

static void render(void *data);
static void schedule(control_editor_t *editor)
{
    lv_async_call_cancel(render, editor);
    lv_async_call(render, editor);
}
static int position(os_ctrl_item_t id)
{
    const os_ctrl_layout_t *layout = os_ctrl_layout();
    for (int i = 0; i < OS_CTRL_COUNT; ++i) {
        if (layout->order[i] == id) {
            return i;
        }
    }
    return -1;
}
static void gone(lv_event_t *event)
{
    control_editor_t *editor = lv_event_get_user_data(event);
    lv_async_call_cancel(render, editor);
    lv_free(editor);
}
static void preview(lv_event_t *event)
{
    (void)event;
    os_notify_open_shade();
}
static void toggle(lv_event_t *event)
{
    control_editor_t *editor = lv_event_get_user_data(event);
    lv_obj_t *checkbox = lv_event_get_target(event);
    int id = (int)(uintptr_t)lv_obj_get_user_data(checkbox) - 1;
    bool checked = lv_obj_has_state(checkbox, LV_STATE_CHECKED);
    if (id < OS_CTRL_COUNT) {
        editor->error = !os_ctrl_set_visible((os_ctrl_item_t)id, checked);
    } else {
        editor->error = !os_ctrl_set_block((os_ctrl_block_t)(id - OS_CTRL_COUNT), checked);
    }
    editor->selected = -1;
    schedule(editor);
}
static void add(lv_event_t *event)
{
    control_editor_t *editor = lv_event_get_user_data(event);
    editor->expanded = !editor->expanded;
    schedule(editor);
}
static void reset(lv_event_t *event)
{
    control_editor_t *editor = lv_event_get_user_data(event);
    editor->error = !os_ctrl_reset_layout();
    editor->selected = -1;
    schedule(editor);
}
static void move(lv_event_t *event)
{
    control_editor_t *editor = lv_event_get_user_data(event);
    int direction = (int)(intptr_t)lv_obj_get_user_data(lv_event_get_target(event));
    const os_ctrl_layout_t *layout = os_ctrl_layout();
    int target = position((os_ctrl_item_t)editor->selected) + direction;
    while (target >= 0 && target < OS_CTRL_COUNT && !(layout->visible & (1u << layout->order[target]))) {
        target += direction;
    }
    if (target >= 0 && target < OS_CTRL_COUNT) {
        editor->error = !os_ctrl_move((os_ctrl_item_t)editor->selected, target);
    }
    schedule(editor);
}

/* Moves the dragged row under the finger, scrolling near the edges. */
static void handle_drag(control_editor_t *editor, lv_obj_t *row)
{
    lv_indev_t *input = lv_indev_active();
    if (!input) {
        return;
    }
    lv_point_t point;
    lv_indev_get_point(input, &point);
    if (!editor->moved && LV_ABS(point.y - editor->press.y) < 12 && LV_ABS(point.x - editor->press.x) < 12) {
        return;
    }
    editor->moved = true;
    for (uint32_t i = 0; i < lv_obj_get_child_count(editor->list); ++i) {
        lv_obj_t *candidate = lv_obj_get_child(editor->list, i);
        if (!lv_obj_get_user_data(candidate)) {
            continue;
        }
        lv_area_t bounds;
        lv_obj_get_coords(candidate, &bounds);
        if (point.y >= bounds.y1 && point.y <= bounds.y2 && candidate != row) {
            lv_obj_move_to_index(row, (int32_t)i);
            editor->moved = true;
            break;
        }
    }
    /* Scroll the editor near its edges so every visible row is reachable. */
    lv_area_t bounds;
    lv_obj_get_content_coords(editor->root, &bounds);
    if (point.y < bounds.y1 + 48) {
        lv_obj_scroll_by(editor->root, 0, 12, LV_ANIM_OFF);
    }
    if (point.y > bounds.y2 - 48) {
        lv_obj_scroll_by(editor->root, 0, -12, LV_ANIM_OFF);
    }
}

/* The layout slot the dropped row's position among visible rows stands for. */
static int drop_target(const control_editor_t *editor, lv_obj_t *row)
{
    int index = 0;
    for (int i = 0; i < lv_obj_get_index(row); ++i) {
        if (lv_obj_get_user_data(lv_obj_get_child(editor->list, i))) {
            ++index;
        }
    }
    const os_ctrl_layout_t *layout = os_ctrl_layout();
    int visible_index = 0;
    int target = editor->drag_from;
    for (int i = 0; i < OS_CTRL_COUNT; ++i) {
        if (!(layout->visible & (1u << layout->order[i]))) {
            continue;
        }
        if (visible_index++ == index) {
            target = i;
            break;
        }
    }
    return target;
}

/* A handle owns the drag from press to release. It does not share the scroll
 * chain or downward gesture with the shade. The list is committed on release,
 * never from SIZE_CHANGED, and a completed drag consumes its final click. */
static void handle_event(lv_event_t *event)
{
    control_editor_t *editor = lv_event_get_user_data(event);
    lv_obj_t *handle = lv_event_get_target(event);
    lv_obj_t *row = lv_obj_get_parent(handle);
    int id = (int)(uintptr_t)lv_obj_get_user_data(row) - 1;
    lv_event_code_t code = lv_event_get_code(event);
    if (code == LV_EVENT_PRESSED) {
        editor->drag = row;
        editor->drag_from = position((os_ctrl_item_t)id);
        editor->moved = false;
        lv_indev_t *input = lv_indev_active();
        if (input) {
            lv_indev_get_point(input, &editor->press);
        }
        lv_obj_set_scrollable(editor->root, false);
    } else if (code == LV_EVENT_PRESSING && editor->drag) {
        handle_drag(editor, row);
    } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        if (!editor->drag) {
            return;
        }
        if (editor->moved && code == LV_EVENT_RELEASED) {
            int target = drop_target(editor, row);
            editor->error = !os_ctrl_move((os_ctrl_item_t)id, target);
        }
        editor->drag = NULL;
        lv_obj_set_scrollable(editor->root, true);
        if (editor->moved) {
            schedule(editor);
        }
    } else if (code == LV_EVENT_CLICKED) {
        if (editor->moved) {
            editor->moved = false;
            return;
        }
        editor->selected = editor->selected == id ? -1 : id;
        schedule(editor);
    }
}

static lv_obj_t *plain(lv_obj_t *parent, int height)
{
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_set_size(obj, LV_PCT(100), height);
    lv_obj_set_scrollable(obj, false);
    lv_obj_set_clickable(obj, false);
    return obj;
}
static lv_obj_t *button(lv_obj_t *parent, const char *text, lv_event_cb_t callback, control_editor_t *editor)
{
    lv_obj_t *obj = lv_button_create(parent);
    lv_obj_set_size(obj, LV_PCT(100), OS_ROW_MIN);
    lv_obj_set_style_bg_color(obj, lv_color_hex(OS_C_BTN), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(obj, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(obj, 16, LV_PART_MAIN);
    if (callback) {
        lv_obj_add_event_cb(obj, callback, LV_EVENT_CLICKED, editor);
    }
    lv_obj_t *label = lv_label_create(obj);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_font(label, &aether_font_26, LV_PART_MAIN);
    lv_obj_set_width(label, LV_PCT(100));
    lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_center(label);
    return obj;
}
static lv_obj_t *checkbox(lv_obj_t *row, const char *name, int id, bool checked, control_editor_t *editor)
{
    lv_obj_t *cb = lv_checkbox_create(row);
    lv_checkbox_set_text(cb, name);
    lv_obj_set_user_data(cb, (void *)(uintptr_t)(id + 1));
    lv_obj_set_size(cb, 0, OS_ROW_MIN);
    lv_obj_set_flex_grow(cb, 1);
    lv_obj_set_style_pad_ver(cb, 28, LV_PART_MAIN);
    lv_obj_set_style_pad_column(cb, 16, LV_PART_MAIN);
    lv_obj_set_style_text_font(cb, &aether_font_26, LV_PART_MAIN);
    if (checked) {
        lv_obj_add_state(cb, LV_STATE_CHECKED);
    }
    lv_obj_add_event_cb(cb, toggle, LV_EVENT_VALUE_CHANGED, editor);
    return cb;
}
static void item_row(lv_obj_t *list, os_ctrl_item_t id, bool checked, control_editor_t *editor)
{
    lv_obj_t *row = plain(list, OS_ROW_MIN);
    lv_obj_set_user_data(row, (void *)(uintptr_t)(id + 1));
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, OS_TOUCH_GAP, LV_PART_MAIN);
    lv_obj_set_style_border_width(row, 1, LV_PART_MAIN);
    lv_obj_set_style_border_side(row, LV_BORDER_SIDE_BOTTOM, LV_PART_MAIN);
    lv_obj_set_style_border_color(row, lv_color_hex(OS_C_BTN), LV_PART_MAIN);
    lv_obj_t *cb = checkbox(row, os_ctrl_item_name(id), id, checked, editor);
    /* Reserve space between the native indicator and caption for the exact
     * same glyph as the shade. The whole checkbox, including the glyph and
     * caption, remains one touch and keyboard target. */
    lv_obj_set_style_pad_column(cb, 64, LV_PART_MAIN);
    lv_obj_t *icon = lv_label_create(cb);
    lv_label_set_text(icon, os_ctrl_item_icon(id));
    lv_obj_set_style_text_font(icon, &aether_icons_28, LV_PART_MAIN);
    lv_obj_set_style_text_color(icon, lv_color_hex(OS_C_DIM), LV_PART_MAIN);
    lv_obj_align(icon, LV_ALIGN_LEFT_MID, 52, 0);
    if (checked) {
        lv_obj_t *handle = button(row, "", NULL, editor);
        lv_obj_clean(handle);
        lv_obj_set_style_bg_opa(handle, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_bg_opa(handle, LV_OPA_10, LV_STATE_PRESSED);
        /* A neutral six-dot grip: decorative children never take the tap. */
        for (int dot = 0; dot < 6; ++dot) {
            lv_obj_t *mark = lv_obj_create(handle);
            lv_obj_remove_style_all(mark);
            lv_obj_set_size(mark, 5, 5);
            lv_obj_set_style_radius(mark, LV_RADIUS_CIRCLE, LV_PART_MAIN);
            lv_obj_set_style_bg_opa(mark, LV_OPA_COVER, LV_PART_MAIN);
            lv_obj_set_style_bg_color(
                mark, lv_color_hex(editor->selected == (int)id ? OS_C_BLUE : OS_C_DIM), LV_PART_MAIN);
            lv_obj_align(mark, LV_ALIGN_CENTER, (dot % 2) * 12 - 6, (dot / 2) * 12 - 12);
            lv_obj_set_clickable(mark, false);
            lv_obj_set_scrollable(mark, false);
        }
        lv_obj_set_size(handle, OS_TOUCH_FLOOR, OS_TOUCH_FLOOR);
        lv_obj_set_scroll_chain(handle, false);
        lv_obj_set_gesture_bubble(handle, false);
        lv_obj_add_event_cb(handle, handle_event, LV_EVENT_ALL, editor);
    }
}
static void move_actions(lv_obj_t *parent, control_editor_t *editor)
{
    const os_ctrl_layout_t *layout = os_ctrl_layout();
    lv_obj_t *actions = plain(parent, OS_ROW_MIN);
    lv_obj_set_flex_flow(actions, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(actions, OS_TOUCH_GAP, LV_PART_MAIN);
    for (int direction = -1; direction <= 1; direction += 2) {
        lv_obj_t *obj = button(actions, C(direction < 0 ? C_UP : C_DOWN), move, editor);
        lv_obj_set_width(obj, 0);
        lv_obj_set_flex_grow(obj, 1);
        lv_obj_set_user_data(obj, (void *)(intptr_t)direction);
        int target = position((os_ctrl_item_t)editor->selected) + direction;
        while (target >= 0 && target < OS_CTRL_COUNT && !(layout->visible & (1u << layout->order[target]))) {
            target += direction;
        }
        if (target < 0 || target >= OS_CTRL_COUNT) {
            lv_obj_add_state(obj, LV_STATE_DISABLED);
        }
    }
}

static void render(void *data)
{
    control_editor_t *editor = data;
    int scroll = lv_obj_get_scroll_y(editor->root);
    lv_obj_clean(editor->body);
    lv_obj_clean(editor->extra);
    lv_obj_t *header = plain(editor->body, OS_ROW_MIN);
    lv_obj_set_flex_flow(header, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(header, OS_TOUCH_GAP, LV_PART_MAIN);
    lv_obj_set_flex_align(header, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *view = button(header, C(C_PREVIEW), preview, editor);
    lv_obj_set_width(view, LV_PCT(100));
    lv_obj_set_style_bg_opa(view, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_text_color(view, lv_color_hex(OS_C_LINK), LV_PART_MAIN);
    settings_hint(editor->body, C(C_HINT));
    if (editor->error) {
        settings_hint(editor->body, C(C_ERROR));
    }
    editor->list = plain(editor->body, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(editor->list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(editor->list, 8, LV_PART_MAIN);
    const os_ctrl_layout_t *layout = os_ctrl_layout();
    int visible = 0;
    for (int i = 0; i < OS_CTRL_COUNT; ++i) {
        os_ctrl_item_t id = (os_ctrl_item_t)layout->order[i];
        if (layout->visible & (1u << id)) {
            item_row(editor->list, id, true, editor);
            if (editor->selected == (int)id) {
                move_actions(editor->list, editor);
            }
            ++visible;
        }
    }
    if (!visible) {
        settings_hint(editor->list, C(C_EMPTY));
    }
    lv_obj_t *add_button = button(editor->body, C(C_ADD), add, editor);
    lv_obj_set_style_bg_opa(add_button, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_text_color(add_button, lv_color_hex(OS_C_LINK), LV_PART_MAIN);
    lv_obj_t *add_label = lv_obj_get_child(add_button, 0);
    lv_obj_set_style_text_align(add_label, LV_TEXT_ALIGN_LEFT, LV_PART_MAIN);
    if (editor->expanded) {
        lv_obj_t *available = plain(editor->body, LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(available, LV_FLEX_FLOW_COLUMN);
        for (int i = 0; i < OS_CTRL_COUNT; ++i) {
            os_ctrl_item_t id = (os_ctrl_item_t)layout->order[i];
            if (!(layout->visible & (1u << id))) {
                item_row(available, id, false, editor);
            }
        }
        if (visible == OS_CTRL_COUNT) {
            settings_hint(available, C(C_ALL));
        }
        settings_hint(available, C(C_AVAILABILITY));
    }
    const int names[] = {C_BRIGHTNESS, C_VOLUME, C_MEDIA};
    for (int i = 0; i < OS_CTRL_BLOCK_COUNT; ++i) {
        if (!os_ctrl_block_available((os_ctrl_block_t)i)) {
            continue;
        }
        lv_obj_t *row = plain(editor->extra, OS_ROW_MIN);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_t *cb =
            checkbox(row, C(names[i]), OS_CTRL_COUNT + i, (layout->blocks & (1u << i)) != 0, editor);
        lv_obj_set_style_pad_column(cb, 64, LV_PART_MAIN);
        lv_obj_t *icon = lv_label_create(cb);
        const char *icons[] = {LV_SYMBOL_EYE_OPEN, LV_SYMBOL_VOLUME_MAX, AETHER_SYM_MUSIC};
        lv_label_set_text(icon, icons[i]);
        lv_obj_set_style_text_font(
            icon, i == OS_CTRL_MEDIA ? &aether_icons_28 : &aether_font_26, LV_PART_MAIN);
        lv_obj_set_style_text_color(icon, lv_color_hex(OS_C_DIM), LV_PART_MAIN);
        lv_obj_align(icon, LV_ALIGN_LEFT_MID, 52, 0);
    }
    settings_hint(editor->extra, C(C_MEDIA_HINT));
    button(editor->extra, C(C_RESET), reset, editor);
    settings_hint(editor->extra, C(C_HIDE_HINT));
    settings_refresh(editor->body);
    lv_obj_update_layout(editor->root);
    lv_obj_scroll_to_y(editor->root, scroll, LV_ANIM_OFF);
}

void settings_control_detail(lv_obj_t *root)
{
    control_editor_t *editor = lv_malloc_zeroed(sizeof *editor);
    if (!editor) {
        return;
    }
    editor->root = root;
    editor->selected = -1;
    editor->body = settings_detail_root(root, C(C_TITLE));
    settings_group_head(root, C(C_VISIBLE));
    settings_group_head(root, C(C_BLOCKS));
    editor->extra = settings_card(root);
    lv_obj_add_event_cb(root, gone, LV_EVENT_DELETE, editor);
    render(editor);
}
