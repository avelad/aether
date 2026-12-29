/* AIR only. Layout primitives are the existing Sub-GHz workbench helpers;
 * hardware, codecs and every SD operation belong to the service worker. */
#include "esp_timer.h"
#include "app_infrared.h"
#include "svc_infrared.h"
#include "../app_subghz/subghz_ui.h"
#include "aether_icons.h"
#include "os_box.h"
#include "os_button.h"
#include "os_chips.h"
#include "os_confirm.h"
#include "os_empty.h"
#include "os_field.h"
#include "os_fmt.h"
#include "os_i18n.h"
#include "os_input.h"
#include "os_item.h"
#include "os_label.h"
#include "os_loading.h"
#include "os_modal.h"
#include "os_palette.h"
#include "os_power.h"
#include "os_switch.h"
#include "os_tabs.h"
#include "os_words.h"
#include "esp_heap_caps.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "app_infrared_i18n_T.inc"

static const char *T(int id)
{
    if (id >= OS_W_FIRST) {
        return os_word(id);
    }
    const char *s = T_STR[os_i18n_lang()][id];
    return s ? s : T_STR[OS_LANG_EN][id];
}
typedef enum {
    P_MANDOS,
    P_CAPTURE,
    P_LISTEN,
    P_RECORD,
    P_REVIEW,
    P_FILES,
    P_FILE,
    P_RAW,
    P_UNIVERSALS,
    P_UNIVERSAL,
    P_SEARCH,
    P_MATCH
} page_t;
enum {
    A_MANDOS = 1,
    A_CAPTURE,
    A_FILES,
    A_ADD_REMOTE,
    A_REMOTE,
    A_ADD_BUTTON,
    A_LISTEN,
    A_RECORD,
    A_STOP,
    A_DISCARD,
    A_SEND_BUTTON,
    A_SEND_PENDING,
    A_NEW_REMOTE,
    A_CHOOSE,
    A_SAVE_REMOTE,
    A_SAVE,
    A_CLOSE,
    A_SEARCH,
    A_SEARCH_SAVE,
    A_ALL,
    A_FAVORITES,
    A_DETAILS,
    A_EDIT_REMOTE,
    A_REMOTE_SAVE,
    A_REMOTE_REMOVE,
    A_EDIT_BUTTON,
    A_BUTTON_SAVE,
    A_BUTTON_REMOVE,
    A_FILE,
    A_FILE_SEND,
    A_FILE_CHOOSE,
    A_RAW,
    A_ZOOM_IN,
    A_ZOOM_OUT,
    A_DECODE,
    A_UNIVERSALS,
    A_DEVICE,
    A_COMMAND,
    A_PAUSE,
    A_RESPONDED,
    A_USTOP,
    A_CONTINUE,
    A_MATCH_SAVE,
    A_LIB_DOWNLOAD,
    A_LIB_CANCEL
};
typedef enum {
    M_NONE,
    M_CHOOSE,
    M_SAVE,
    M_SEARCH,
    M_DETAILS,
    M_REMOTE,
    M_BUTTON,
    M_NOTICE
} modal_t;
static lv_obj_t *root, *body, *status_label, *count_label, *progress_ring, *wave, *graph, *axis_end;
static lv_obj_t *remote_field, *button_field, *favorite_switch;
static lv_obj_t *lib_wait; /* the libraries' download */
static lv_timer_t *timer;
static ir_model_t *model, *fresh;
static uint32_t *timings;
static lv_point_precise_t *points;
static size_t timing_count;
static page_t page, next_page;
static uint32_t selected_remote, wizard_remote, save_request, seen_completion, sent_until;
static bool remote_detail, favorites, dirty, was_wide, wake_held;
static unsigned device, zoom = 1;
static size_t selected_button, selected_file, file_button;
static char filter[SG_REMOTE_NAME], save_default[SG_BUTTON_NAME], sent_text[96];
static modal_t modal_kind;
static uint32_t form_remote;
static size_t form_button;
static char notice_text[160];
static uint32_t recording_started;
static const int category_names[] = {T_TV, T_AUDIO, T_PROJECTOR, T_AIR};
typedef struct {
    const char *key;
    int label;
} universal_command_t;
static const universal_command_t tv_commands[] = {{"Power", T_POWER}, {"Vol_up", T_VOL_UP},
    {"Vol_dn", T_VOL_DOWN}, {"Mute", T_MUTE}, {"Ch_next", T_CH_UP}, {"Ch_prev", T_CH_DOWN}};
static const universal_command_t audio_commands[] = {{"Power", T_POWER}, {"Vol_up", T_VOL_UP},
    {"Vol_dn", T_VOL_DOWN}, {"Mute", T_MUTE}, {"Next", T_NEXT}, {"Prev", T_PREVIOUS}, {"Pause", T_PAUSE},
    {"Play", T_PLAY}};
static const universal_command_t projector_commands[] = {
    {"Power", T_POWER}, {"Vol_up", T_VOL_UP}, {"Vol_dn", T_VOL_DOWN}, {"Mute", T_MUTE}};
static const universal_command_t ac_commands[] = {{"Off", T_OFF}, {"Cool_hi", T_COOL_HIGH},
    {"Cool_lo", T_COOL_LOW}, {"Heat_hi", T_HEAT_HIGH}, {"Heat_lo", T_HEAT_LOW}, {"Dh", T_DRY}};
static const universal_command_t *commands(size_t *count)
{
    const universal_command_t *sets[] = {tv_commands, audio_commands, projector_commands, ac_commands};
    const size_t sizes[] = {6, 8, 4, 6};
    *count = sizes[device];
    return sets[device];
}
static void build(void);
static void action(lv_event_t *event);
static void modal_build(modal_t kind, const char *remote_name, const char *button_name, bool favorite);
static uintptr_t token(int a, size_t i)
{
    return ((uintptr_t)a << 16) | (i & 65535);
}
static lv_obj_t *label(lv_obj_t *parent, const char *text, const lv_font_t *font, uint32_t color)
{
    return sg_prose(parent, text, font, color);
}
static void row_buttons(lv_obj_t *parent, const char *left, int la, const char *right, int ra)
{
    lv_obj_t *row = sg_row(parent, OS_ROW_MIN);
    lv_obj_set_style_pad_column(row, 32, 0);
    os_button(row, left, action, (void *)token(la, 0));
    os_button(row, right, action, (void *)token(ra, 0));
}
static uint32_t submit(ir_request_t request)
{
    return svc_ir_submit(&request);
}
static void notice(const char *text)
{
    snprintf(notice_text, sizeof(notice_text), "%s", text);
    modal_build(M_NOTICE, NULL, NULL, false);
}
static void close_modal(void)
{
    os_input_hide();
    os_modal_close();
    modal_kind = M_NONE;
    remote_field = button_field = favorite_switch = NULL;
}
static sg_remote_t *remote(uint32_t id)
{
    for (size_t i = 0; i < model->library.remote_count; i++) {
        if (model->library.remotes[i].id == id) {
            return &model->library.remotes[i];
        }
    }
    return NULL;
}
static bool matches(const char *name)
{
    if (!*filter) {
        return true;
    }
    for (; *name; name++) {
        size_t i = 0;
        while (filter[i] && name[i] && tolower((unsigned char)filter[i]) == tolower((unsigned char)name[i])) {
            i++;
        }
        if (!filter[i]) {
            return true;
        }
    }
    return false;
}
static void count_text(size_t n, char *out, size_t capacity)
{
    if (n == 1) {
        snprintf(out, capacity, "%s", T(T_ONE_BUTTON));
    } else {
        snprintf(out, capacity, T(T_BUTTONS_COUNT), (unsigned)n);
    }
}
static void go(page_t target, bool cancel)
{
    if (cancel) {
        submit((ir_request_t){.command = IR_CANCEL});
    }
    close_modal();
    next_page = target;
    dirty = true;
}
static void receive(bool raw)
{
    save_default[0] = 0;
    recording_started = lv_tick_get();
    if (!submit((ir_request_t){.command = IR_RECEIVE, .raw = raw})) {
        notice(T(T_BUSY));
        return;
    }
    go(raw ? P_RECORD : P_LISTEN, false);
}
static void chrome(void)
{
    bool capture = page == P_CAPTURE || page == P_LISTEN || page == P_RECORD || page == P_REVIEW;
    int section;
    if (capture) {
        section = 1;
    } else if (page == P_FILES || page == P_FILE || page == P_RAW) {
        section = 2;
    } else {
        section = 0;
    }
    lv_obj_t *nav = sg_row(root, 96);
    lv_obj_set_style_pad_column(nav, 32, 0);
    lv_obj_t *tabs = os_tabs(nav, SG_ACCENT);
    lv_obj_set_width(tabs, os_wide() ? LV_PCT(60) : LV_PCT(100));
    os_tab(tabs, T(T_MANDOS), section == 0, action, (void *)token(A_MANDOS, 0));
    os_tab(tabs, T(T_CAPTURE), section == 1, action, (void *)token(A_CAPTURE, 0));
    os_tab(tabs, T(T_FILES), section == 2, action, (void *)token(A_FILES, 0));
    if (os_wide()) {
        lv_obj_t *gap = sg_box(nav, LV_FLEX_FLOW_COLUMN, false);
        sg_grow(gap);
        os_chip(nav, T(T_ADD_REMOTE), true, SG_ACCENT, action, (void *)token(A_ADD_REMOTE, 0));
    }
}
static void panes(lv_obj_t **left, lv_obj_t **right, int percent, int portrait_bottom)
{
    lv_obj_set_flex_flow(body, os_wide() ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN);
    *left = sg_box(body, LV_FLEX_FLOW_COLUMN, false);
    *right = sg_box(body, LV_FLEX_FLOW_COLUMN, false);
    if (os_wide()) {
        lv_obj_set_size(*left, LV_PCT(percent), LV_PCT(100));
        lv_obj_set_size(*right, 0, LV_PCT(100));
        sg_grow(*right);
    } else {
        lv_obj_set_height(*left, 0);
        lv_obj_set_flex_grow(*left, 1);
        lv_obj_set_height(*right, portrait_bottom);
    }
}
static void remote_swiped(lv_event_t *event);
static lv_obj_t *item(
    lv_obj_t *parent, const char *title, const char *meta, int a, size_t index, bool selected, bool favorite)
{
    lv_obj_t *r = os_item(parent, &(os_item_t){.icon = AETHER_SYM_INFRARED,
                                      .tint = SG_LILAC,
                                      .title = title,
                                      .note = meta,
                                      .chosen = selected,
                                      .clicked = action,
                                      .deleted = a == A_REMOTE ? remote_swiped : NULL,
                                      .user_data = (void *)token(a, index)});
    if (favorite) {
        os_label(r, AETHER_SYM_STAR, &aether_icons_28, SG_LILAC);
    }
    os_item_arrow(r);
    return r;
}
static lv_obj_t *key_grid(lv_obj_t *parent, size_t count)
{
    lv_obj_t *grid = sg_scroll(parent);
    if (!os_wide()) {
        size_t rows = (count + 1) / 2;
        lv_obj_set_flex_grow(grid, 0);
        int32_t grid_h;
        if (rows) {
            if (rows > 2) {
                grid_h = 304;
            } else {
                grid_h = (int)rows * 160 - 16;
            }
        } else {
            grid_h = 0;
        }
        lv_obj_set_height(grid, grid_h);
    }
    return grid;
}
static void key(lv_obj_t *grid, lv_obj_t **row, size_t n, const char *name, int a, size_t data)
{
    int height = os_wide() ? OS_ROW_MIN : 144;
    if (!(n & 1)) {
        *row = sg_row(grid, height);
    }
    lv_obj_t *b = os_button_main(*row, name, SG_TINT, action, (void *)token(a, data));
    lv_obj_set_height(b, height);
    lv_obj_t *l = lv_obj_get_child(b, 0);
    lv_obj_set_width(l, LV_PCT(100));
    os_label_scroll(l);
}
static void remote_controls(lv_obj_t *parent)
{
    sg_remote_t *r = remote(selected_remote);
    if (!r) {
        /* ui-ok(empty): the capture button or the search box is on the same screen */
        os_empty(parent, T(T_NO_REMOTES), NULL);
        return;
    }
    lv_obj_t *panel = sg_box(parent, LV_FLEX_FLOW_COLUMN, true);
    lv_obj_set_style_pad_row(panel, 8, 0);
    if (os_wide()) {
        lv_obj_set_height(panel, 0);
        lv_obj_set_flex_grow(panel, 1);
    }
    label(panel, r->name, &aether_font_32, OS_C_TEXT);
    status_label = label(panel, lv_tick_get() < sent_until ? sent_text : "", &aether_font_20, OS_C_DIM);
    lv_obj_t *grid = key_grid(panel, sg_library_button_count(&model->library, r->id));
    lv_obj_t *row = NULL;
    size_t n = 0;
    for (size_t i = 0; i < model->library.button_count; i++) {
        if (model->library.buttons[i].remote == r->id) {
            key(grid, &row, n++, model->library.buttons[i].name, A_SEND_BUTTON, i);
        }
    }
    row = sg_row(panel, OS_ROW_MIN);
    lv_obj_set_style_pad_column(row, 32, 0);
    os_button_main(row, T(T_ADD_BUTTON), SG_ACCENT, action, (void *)token(A_ADD_BUTTON, 0));
    os_button(row, T(T_DETAILS), action, (void *)token(A_DETAILS, 0));
    if (!os_wide()) {
        os_button(parent, T(T_EDIT_REMOTE), action, (void *)token(A_EDIT_REMOTE, 0));
    }
}
/* The first remote the list shows, favourites first; `shown` says whether
 * the selected remote is among those listed. 0 when the list is empty. */
static uint32_t first_listed(bool *shown)
{
    uint32_t first = 0;
    for (int fav = 1; fav >= 0; fav--) {
        for (size_t i = 0; i < model->library.remote_count; i++) {
            const sg_remote_t *r = &model->library.remotes[i];
            if (r->favorite != fav || (favorites && !r->favorite) || !matches(r->name)) {
                continue;
            }
            if (!first) {
                first = r->id;
            }
            if (selected_remote == r->id) {
                *shown = true;
            }
        }
    }
    return first;
}

/* The universals button and the list of remotes, favourites first. */
static void remote_list(lv_obj_t *left, uint32_t first)
{
    char text[128];
    os_button(left, T(T_UNIVERSALS), action, (void *)token(A_UNIVERSALS, 0));
    lv_obj_t *list = sg_scroll(left);
    os_corner_list_end(list, 0);
    lv_obj_set_style_pad_row(list, 0, 0);
    for (int fav = 1; fav >= 0; fav--) {
        for (size_t i = 0; i < model->library.remote_count; i++) {
            sg_remote_t *r = &model->library.remotes[i];
            if (r->favorite != fav || (favorites && !r->favorite) || !matches(r->name)) {
                continue;
            }
            count_text(sg_library_button_count(&model->library, r->id), text, sizeof(text));
            item(list, r->name, text, A_REMOTE, r->id, os_wide() && r->id == selected_remote, r->favorite);
        }
    }
    if (!first) {
        /* ui-ok(empty): the capture button or the search box is on the same screen */
        os_empty(list, T(*filter ? T_NO_MATCH : T_NO_REMOTES), NULL);
    }
}

static void library_view(void)
{
    bool shown = false;
    const uint32_t first = first_listed(&shown);
    if (!shown) {
        selected_remote = first;
        remote_detail = false;
    }
    bool controls = !os_wide() && remote_detail && first;
    lv_obj_t *left;
    lv_obj_t *right = NULL;
    if (os_wide()) {
        panes(&left, &right, 37, 0);
    } else {
        left = sg_box(body, LV_FLEX_FLOW_COLUMN, false);
        lv_obj_set_height(left, 0);
        lv_obj_set_flex_grow(left, 1);
    }
    int32_t head_h;
    if (controls) {
        head_h = 64;
    } else if (os_wide()) {
        head_h = 72;
    } else {
        head_h = 96;
    }
    lv_obj_t *h = sg_row(left, head_h);
    char text[128];
    if (controls) {
        snprintf(text, sizeof(text), "%s / %s", T(T_MANDOS), remote(selected_remote)->name);
    }
    lv_obj_t *title = sg_label(h, controls ? text : T(T_MY_REMOTES),
        controls ? &aether_font_20 : &aether_font_32, controls ? OS_C_DIM : OS_C_TEXT);
    sg_grow(title);
    os_label_scroll(title);
    if (!controls) {
        os_chip(h, T(os_wide() ? OS_W_SEARCH : T_ADD), !os_wide(), SG_ACCENT, action,
            (void *)token(os_wide() ? A_SEARCH : A_ADD_REMOTE, 0));
    }
    if (!controls && !os_wide()) {
        os_button(left, os_word(OS_W_SEARCH), action, (void *)token(A_SEARCH, 0));
        h = os_chips(left);
        os_chip(h, T(T_ALL), !favorites, SG_ACCENT, action, (void *)token(A_ALL, 0));
        os_chip(h, T(T_FAVORITES), favorites, SG_ACCENT, action, (void *)token(A_FAVORITES, 0));
    }
    if (!controls) {
        remote_list(left, first);
    } else {
        right = left;
    }
    if (right) {
        remote_controls(right);
    }
}
static void signal_info(lv_obj_t *parent)
{
    lv_obj_t *panel = sg_box(parent, LV_FLEX_FLOW_COLUMN, true);
    lv_obj_set_height(panel, 0);
    lv_obj_set_flex_grow(panel, 1);
    label(panel, model->protocol, &aether_font_32, OS_C_TEXT);
    char text[128];
    snprintf(text, sizeof(text), "%lu kHz", (unsigned long)(model->frequency / 1000));
    label(panel, text, &aether_font_20, OS_C_DIM);
    if (!strcmp(model->protocol, "RAW")) {
        snprintf(text, sizeof(text), T(T_PULSES_COUNT), (unsigned)model->pulses);
        label(panel, text, &aether_font_20, OS_C_DIM);
    } else {
        lv_obj_t *row = sg_box(panel, LV_FLEX_FLOW_ROW, false);
        const int ids[] = {T_ADDRESS, T_COMMAND};
        const uint32_t values[] = {model->address, model->command};
        for (int i = 0; i < 2; i++) {
            lv_obj_t *c = sg_box(row, LV_FLEX_FLOW_COLUMN, false);
            sg_grow(c);
            label(c, T(ids[i]), &aether_font_20, OS_C_DIM);
            snprintf(text, sizeof(text), "0x%lX", (unsigned long)values[i]);
            label(c, text, &aether_font_32, OS_C_TEXT);
        }
    }
}
static void capture_view(void)
{
    lv_obj_t *left;
    lv_obj_t *right;
    panes(&left, &right, 48, 256);
    if (!os_wide()) {
        lv_obj_set_height(left, LV_SIZE_CONTENT);
        lv_obj_set_flex_grow(left, 0);
        lv_obj_set_height(right, 0);
        lv_obj_set_flex_grow(right, 1);
    }
    lv_obj_t *card = sg_box(left, LV_FLEX_FLOW_COLUMN, true);
    label(card, T(T_CAPTURE_BUTTON), &aether_font_32, OS_C_TEXT);
    label(card, T(T_POINT_REMOTE), &aether_font_20, OS_C_DIM);
    os_button_main(card, T(T_LISTEN), SG_ACCENT, action, (void *)token(A_LISTEN, 0));
    card = sg_box(right, LV_FLEX_FLOW_COLUMN, true);
    label(card, "RAW", &aether_font_32, OS_C_TEXT);
    os_button(card, T(T_RECORD_RAW), action, (void *)token(A_RECORD, 0));
}
static void wave_create(lv_obj_t *parent)
{
    graph = sg_box(parent, LV_FLEX_FLOW_COLUMN, true);
    lv_obj_set_height(graph, 0);
    lv_obj_set_flex_grow(graph, 1);
    wave = lv_line_create(graph);
    lv_obj_set_ignore_layout(wave, true);
    lv_obj_set_pos(wave, 16, 16);
    lv_obj_set_style_line_color(wave, lv_color_hex(SG_LILAC), 0);
    lv_obj_set_style_line_width(wave, 2, 0);
    lv_obj_t *axis = sg_row(parent, 28);
    sg_label(axis, "0 ms", &aether_font_20, OS_C_DIM);
    lv_obj_t *gap = sg_box(axis, LV_FLEX_FLOW_COLUMN, false);
    sg_grow(gap);
    axis_end = sg_label(axis, "", &aether_font_20, OS_C_DIM);
}
static void draw_wave(void)
{
    if (!wave || !graph) {
        return;
    }
    timing_count = svc_ir_trace(timings, IR_TIMINGS_MAX);
    if (!timing_count) {
        return;
    }
    int width = lv_obj_get_content_width(graph);
    int height = lv_obj_get_content_height(graph);
    if (width < 2 || height < 40) {
        return;
    }
    uint64_t total = 0;
    for (size_t i = 0; i < timing_count; i++) {
        total += timings[i];
    }
    uint64_t window = total / zoom;
    if (!window) {
        return;
    }
    uint64_t at = 0;
    size_t n = 0;
    int last_x = -1;
    for (size_t i = 0; i < timing_count && at < window; i++) {
        uint64_t next = at + timings[i];
        uint64_t end = next < window ? next : window;
        int x = (int)(at * (width - 1) / window);
        int x2 = (int)(end * (width - 1) / window);
        int y = (i & 1) ? height - 16 : 16;
        if (x2 > last_x && n + 2 <= 2466) {
            points[n++] = (lv_point_precise_t){x, y};
            points[n++] = (lv_point_precise_t){x2, y};
            last_x = x2;
        }
        at = next;
    }
    if (n) {
        lv_line_set_points(wave, points, n);
    }
    char text[40];
    snprintf(text, sizeof(text), "%llu.%02llu ms", (unsigned long long)(window / 1000),
        (unsigned long long)(window % 1000 / 10));
    lv_label_set_text(axis_end, text);
}
static void receiving_view(void)
{
    lv_obj_t *left;
    lv_obj_t *right;
    panes(&left, &right, 48, 336);
    label(left, T(page == P_RECORD ? T_RECORD_RAW : T_CAPTURE_BUTTON), &aether_font_32, OS_C_TEXT);
    if (page == P_RECORD) {
        wave_create(left);
    } else {
        label(left, T(T_PRESS_BUTTON), &aether_font_20, OS_C_DIM);
    }
    lv_obj_t *card = sg_box(right, LV_FLEX_FLOW_COLUMN, true);
    lv_obj_set_height(card, 0);
    lv_obj_set_flex_grow(card, 1);
    label(card, T(page == P_RECORD ? T_RECORDING : T_WAITING), &aether_font_32, OS_C_TEXT);
    if (page == P_RECORD) {
        count_label = label(card, "00:00", &aether_display_48, OS_C_TEXT);
        status_label = label(card, "", &aether_font_20, OS_C_DIM);
        row_buttons(right, os_word(OS_W_STOP), A_STOP, T(T_DISCARD), A_DISCARD);
    } else {
        os_button(right, os_word(OS_W_CANCEL), action, (void *)token(A_DISCARD, 0));
    }
}
static void review_view(void)
{
    lv_obj_t *left;
    lv_obj_t *right;
    panes(&left, &right, 47, 432);
    signal_info(left);
    label(right, T(page == P_MATCH ? T_SELECTED_CODE : T_SAVE_BUTTON), &aether_font_32, OS_C_TEXT);
    lv_obj_t *actions = sg_scroll(right);
    if (page == P_MATCH) {
        os_button(actions, T(T_TEST_AGAIN), action, (void *)token(A_SEND_PENDING, 0));
        os_button(actions, T(T_CONTINUE_SEARCH), action, (void *)token(A_CONTINUE, 0));
        os_button_main(right, T(T_SAVE_BUTTON), SG_ACCENT, action, (void *)token(A_MATCH_SAVE, 0));
    } else {
        if (wizard_remote && remote(wizard_remote)) {
            char text[96];
            snprintf(text, sizeof(text), T(T_ADD_TO), remote(wizard_remote)->name);
            os_button_main(actions, text, SG_ACCENT, action, (void *)token(A_SAVE_REMOTE, wizard_remote));
        } else {
            os_button_main(actions, T(T_NEW_REMOTE), SG_ACCENT, action, (void *)token(A_NEW_REMOTE, 0));
            os_button(actions, T(T_TO_REMOTE), action, (void *)token(A_CHOOSE, 0));
        }
        row_buttons(right, T(T_REPEAT), !strcmp(model->protocol, "RAW") ? A_RECORD : A_LISTEN, T(T_SEND),
            A_SEND_PENDING);
    }
}
static void file_controls(lv_obj_t *parent)
{
    if (selected_file >= model->file_count) {
        return;
    }
    lv_obj_t *panel = sg_box(parent, LV_FLEX_FLOW_COLUMN, true);
    lv_obj_set_height(panel, 0);
    lv_obj_set_flex_grow(panel, 1);
    label(panel, model->files[selected_file].name, &aether_font_32, OS_C_TEXT);
    status_label =
        label(panel, lv_tick_get() < sent_until ? sent_text : model->protocol, &aether_font_20, OS_C_DIM);
    lv_obj_t *grid = sg_scroll(panel);
    lv_obj_t *row = NULL;
    for (size_t i = 0; i < model->file_button_count; i++) {
        key(grid, &row, i, model->file_buttons[i].name, A_FILE_SEND, i);
    }
    row = sg_row(panel, OS_ROW_MIN);
    lv_obj_set_style_pad_column(row, 32, 0);
    os_button_main(row, T(T_TO_REMOTE), SG_ACCENT, action, (void *)token(A_FILE_CHOOSE, 0));
    os_button(row, !strcmp(model->protocol, "RAW") ? "RAW" : T(T_DETAILS), action,
        (void *)token(!strcmp(model->protocol, "RAW") ? A_RAW : A_DETAILS, 0));
}
static void files_view(void)
{
    if (page == P_FILE) {
        file_controls(body);
        return;
    }
    lv_obj_t *left;
    lv_obj_t *right = NULL;
    if (os_wide()) {
        panes(&left, &right, 37, 0);
    } else {
        left = sg_box(body, LV_FLEX_FLOW_COLUMN, false);
        lv_obj_set_height(left, 0);
        lv_obj_set_flex_grow(left, 1);
    }
    label(left, T(T_IR_FILES), &aether_font_32, OS_C_TEXT);
    lv_obj_t *list = sg_scroll(left);
    os_corner_list_end(list, 0);
    lv_obj_set_style_pad_row(list, 0, 0);
    for (size_t i = 0; i < model->file_count; i++) {
        char text[48];
        count_text(model->files[i].buttons, text, sizeof(text));
        item(list, model->files[i].name, text, A_FILE, i, os_wide() && i == selected_file, false);
    }
    if (!model->file_count) {
        /* ui-ok(empty): the capture button or the search box is on the same screen */
        os_empty(list, T(T_NO_FILES), NULL);
    }
    if (right) {
        file_controls(right);
    }
}
static void raw_view(void)
{
    lv_obj_t *left;
    lv_obj_t *right;
    panes(&left, &right, 52, 336);
    label(left, "RAW", &aether_font_32, OS_C_TEXT);
    wave_create(left);
    row_buttons(left, T(T_ZOOM_IN), A_ZOOM_IN, T(T_ZOOM_OUT), A_ZOOM_OUT);
    signal_info(right);
    row_buttons(right, T(T_DECODE), A_DECODE, T(T_SEND), A_SEND_PENDING);
}
static bool device_ready(unsigned d)
{
    return (model->universals.ready & (1u << d)) != 0;
}
static os_fmt_rate_t lib_rate;
/* The download's bar, what is being fetched and how it goes. */
static void library_progress_paint(void)
{
    const ir_universals_t *u = &model->universals;
    if (lib_wait) {
        char text[128];
        const size_t n = strlen(T(category_names[u->current % IR_UNIVERSAL_COUNT]));
        snprintf(text, sizeof text, "%s\n", T(category_names[u->current % IR_UNIVERSAL_COUNT]));
        os_fmt_transfer(text + n + 1, sizeof text - n - 1, u->done, u->total,
            os_fmt_rate(&lib_rate, u->done, esp_timer_get_time()));
        os_loading_update(
            lib_wait, u->total ? (int)((uint64_t)u->done * 100 / u->total) : OS_LOADING_UNKNOWN, NULL, text);
    }
}
static int library_error(os_fetch_err_t error)
{
    switch (error) {
    case OS_FETCH_E_OFFLINE:
        return T_LIB_OFFLINE;
    case OS_FETCH_E_CARD:
        return OS_W_CARD_WRITE_FAILED;
    case OS_FETCH_E_CORRUPT:
        return T_LIB_CORRUPT;
    default:
        return T_LIB_HTTP;
    }
}
/* Missing libraries: what is missing, the download, or why it stopped. */
static void library_card(lv_obj_t *parent)
{
    const ir_universals_t *u = &model->universals;
    lv_obj_t *card = sg_box(parent, LV_FLEX_FLOW_COLUMN, true);
    lv_obj_set_style_pad_all(card, 20, 0);
    lv_obj_set_style_pad_row(card, 12, 0);
    if (u->state == IR_LIB_DOWNLOADING) {
        lib_wait = os_loading_row(card, T(T_LIB_DOWNLOADING), "", SG_ACCENT);
        os_button(card, os_word(OS_W_CANCEL), action, (void *)token(A_LIB_CANCEL, 0));
        library_progress_paint();
        return;
    }
    if (u->state == IR_LIB_FAILED) {
        label(card, T(library_error(u->error)), &aether_font_26, OS_C_TEXT);
        label(card, T(T_LIB_COPY), &aether_font_20, OS_C_DIM);
        os_button_main(card, os_word(OS_W_TRY_AGAIN), SG_ACCENT, action, (void *)token(A_LIB_DOWNLOAD, 0));
        return;
    }
    uint32_t missing = 0;
    for (unsigned i = 0; i < IR_UNIVERSAL_COUNT; i++) {
        if (!device_ready(i)) {
            missing += ir_universal_assets[i].size;
        }
    }
    char text[128];
    char size[24];
    os_fmt_bytes(size, sizeof size, missing);
    snprintf(text, sizeof(text), T(T_LIB_SIZE), size);
    label(card, T(T_LIB_MISSING), &aether_font_26, OS_C_TEXT);
    label(card, text, &aether_font_20, OS_C_DIM);
    os_button_main(card, T(T_DOWNLOAD), SG_ACCENT, action, (void *)token(A_LIB_DOWNLOAD, 0));
}
static bool library_shown(void)
{
    return model->universals.state != IR_LIB_IDLE || model->universals.ready != IR_LIB_ALL;
}
static void universal_controls(lv_obj_t *parent)
{
    lv_obj_t *panel = sg_box(parent, LV_FLEX_FLOW_COLUMN, true);
    lv_obj_set_style_pad_row(panel, 8, 0);
    if (os_wide()) {
        lv_obj_set_height(panel, 0);
        lv_obj_set_flex_grow(panel, 1);
    }
    label(panel, T(category_names[device]), &aether_font_32, OS_C_TEXT);
    size_t count;
    const universal_command_t *cmd = commands(&count);
    lv_obj_t *grid = key_grid(panel, count);
    lv_obj_t *row = NULL;
    for (size_t i = 0; i < count; i++) {
        key(grid, &row, i, T(cmd[i].label), A_COMMAND, i);
    }
}
static void universals_view(void)
{
    if (page == P_UNIVERSAL) {
        label(body, T(T_UNIVERSALS), &aether_font_20, OS_C_DIM);
        if (device_ready(device) && model->universals.state == IR_LIB_IDLE) {
            universal_controls(body);
        } else {
            library_card(body);
        }
        return;
    }
    lv_obj_t *left;
    lv_obj_t *right = NULL;
    if (os_wide()) {
        panes(&left, &right, 37, 0);
    } else {
        left = sg_box(body, LV_FLEX_FLOW_COLUMN, false);
        lv_obj_set_height(left, 0);
        lv_obj_set_flex_grow(left, 1);
    }
    label(left, T(T_UNIVERSALS), &aether_font_32, OS_C_TEXT);
    /* Portrait puts the card above the list; landscape in the right pane. */
    if (!right && library_shown()) {
        library_card(left);
    }
    lv_obj_t *list = sg_scroll(left);
    os_corner_list_end(list, 0);
    lv_obj_set_style_pad_row(list, 0, 0);
    for (unsigned i = 0; i < IR_UNIVERSAL_COUNT; i++) {
        item(list, T(category_names[i]), device_ready(i) ? NULL : T(T_NOT_DOWNLOADED), A_DEVICE, i,
            os_wide() && device == i, false);
    }
    if (right) {
        if (device_ready(device) && model->universals.state == IR_LIB_IDLE) {
            universal_controls(right);
        } else {
            library_card(right);
        }
    }
}
static int universal_label(void)
{
    size_t count;
    const universal_command_t *c = commands(&count);
    for (size_t i = 0; i < count; i++) {
        if (!strcmp(c[i].key, model->universal_key)) {
            return c[i].label;
        }
    }
    return T_COMMAND;
}
static void search_view(void)
{
    lv_obj_t *left;
    lv_obj_t *right;
    panes(&left, &right, 48, 336);
    char title[96];
    snprintf(title, sizeof(title), "%s · %s", T(category_names[device]), T(universal_label()));
    label(left, title, &aether_font_32, OS_C_TEXT);
    lv_obj_t *panel = sg_box(left, LV_FLEX_FLOW_COLUMN, true);
    lv_obj_set_height(panel, 0);
    lv_obj_set_flex_grow(panel, 1);
    status_label = label(panel, T(model->paused ? OS_W_PAUSED : T_TRYING), &aether_font_32, OS_C_TEXT);
    count_label = label(panel, "", &aether_display_48, OS_C_TEXT);
    progress_ring = os_loading(panel, OS_LOADING_MEDIUM, SG_ACCENT);
    panel = sg_box(right, LV_FLEX_FLOW_COLUMN, true);
    lv_obj_set_height(panel, 0);
    lv_obj_set_flex_grow(panel, 1);
    label(panel, T(T_POINT_DEVICE), &aether_font_20, OS_C_DIM);
    os_button_main(panel, T(T_RESPONDED), SG_ACCENT, action, (void *)token(A_RESPONDED, 0));
    row_buttons(right, T(model->paused ? T_CONTINUE : T_PAUSE), A_PAUSE, os_word(OS_W_STOP), A_USTOP);
}
static void build(void)
{
    if (!root) {
        return;
    }
    page = next_page;
    status_label = count_label = progress_ring = wave = graph = axis_end = NULL;
    lib_wait = NULL;
    lv_obj_clean(root);
    sg_root_style(root);
    chrome();
    body = sg_box(root, LV_FLEX_FLOW_COLUMN, false);
    lv_obj_set_height(body, 0);
    lv_obj_set_flex_grow(body, 1);
    lv_obj_set_style_pad_column(body, 24, 0);
    if (!model->ready) {
        if (model->state == IR_FAILED) {
            label(body, T(T_ERROR), &aether_font_26, OS_C_DIM);
        } else {
            os_loading_page(body, os_word(OS_W_LOADING), NULL, SG_ACCENT);
        }
        return;
    }
    switch (page) {
    case P_MANDOS:
        library_view();
        break;
    case P_CAPTURE:
        capture_view();
        break;
    case P_LISTEN:
    case P_RECORD:
        receiving_view();
        break;
    case P_REVIEW:
    case P_MATCH:
        review_view();
        break;
    case P_FILES:
    case P_FILE:
        files_view();
        break;
    case P_RAW:
        raw_view();
        break;
    case P_UNIVERSALS:
    case P_UNIVERSAL:
        universals_view();
        break;
    case P_SEARCH:
        search_view();
        break;
    }
    lv_obj_update_layout(root);
    draw_wave();
}
static lv_obj_t *field(lv_obj_t *parent, const char *name, const char *value, size_t maximum)
{
    return os_field(
        parent, name, modal_kind == M_SEARCH ? OS_FIELD_TEXT : OS_FIELD_NAME, value, maximum - 1, SG_ACCENT);
}
/* Under the field it is about; the button's name is the last one asked. */
static void form_error(int why)
{
    lv_obj_t *about = button_field ? button_field : remote_field;
    if (why == T_NAME_ERROR && remote_field && !*lv_textarea_get_text(remote_field)) {
        about = remote_field;
    }
    os_field_error(about, T(why));
}
static void choose_content(lv_obj_t *content)
{
    os_button_main(content, T(T_NEW_REMOTE), SG_ACCENT, action, (void *)token(A_NEW_REMOTE, 0));
    for (size_t i = 0; i < model->library.remote_count; i++) {
        char text[96];
        snprintf(text, sizeof(text), T(T_ADD_TO), model->library.remotes[i].name);
        os_button(content, text, action, (void *)token(A_SAVE_REMOTE, model->library.remotes[i].id));
    }
}

static void save_content(lv_obj_t *content, const char *remote_name, const char *button_name)
{
    if (form_remote && remote(form_remote)) {
        label(content, remote(form_remote)->name, &aether_font_26, OS_C_DIM);
    }
    lv_obj_t *fields = sg_box(content, os_wide() ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN, false);
    if (!form_remote) {
        lv_obj_t *column = sg_box(fields, LV_FLEX_FLOW_COLUMN, false);
        if (os_wide()) {
            sg_grow(column);
        }
        remote_field = field(column, T(T_REMOTE_NAME), remote_name, SG_REMOTE_NAME);
    }
    lv_obj_t *column = sg_box(fields, LV_FLEX_FLOW_COLUMN, false);
    if (os_wide()) {
        sg_grow(column);
    }
    const char *initial;
    if (button_name) {
        initial = button_name;
    } else if (*save_default) {
        initial = save_default;
    } else {
        initial = "A";
    }
    button_field = field(column, T(T_BUTTON_NAME), initial, SG_BUTTON_NAME);
}

/* False when the remote is gone. */
static bool remote_content(lv_obj_t *content, const char *remote_name, bool favorite)
{
    sg_remote_t *r = remote(selected_remote);
    if (!r) {
        return false;
    }
    remote_field = field(content, T(T_REMOTE_NAME), remote_name ? remote_name : r->name, SG_REMOTE_NAME);
    favorite_switch = os_switch_row(
        content, T(T_FAVORITE), NULL, remote_name ? favorite : r->favorite, SG_ACCENT, NULL, NULL);
    os_button_danger(content, T(T_REMOVE_REMOTE), action, (void *)token(A_REMOTE_REMOVE, 0));
    return true;
}

/* False when the button is gone. */
static bool button_content(lv_obj_t *content, const char *button_name)
{
    if (form_button >= model->library.button_count) {
        return false;
    }
    button_field = field(content, T(T_BUTTON_NAME),
        button_name ? button_name : model->library.buttons[form_button].name, SG_BUTTON_NAME);
    os_button_danger(content, T(T_REMOVE_BUTTON), action, (void *)token(A_BUTTON_REMOVE, 0));
    label(content, T(T_FILE_KEPT), &aether_font_20, OS_C_DIM);
    return true;
}

static void details_content(lv_obj_t *content)
{
    if (page == P_FILES || page == P_FILE) {
        label(content, model->protocol, &aether_font_32, OS_C_TEXT);
        char text[96];
        snprintf(text, sizeof(text), "0x%lX / 0x%lX", (unsigned long)model->address,
            (unsigned long)model->command);
        label(content, text, &aether_font_26, OS_C_DIM);
    } else {
        for (size_t i = 0; i < model->library.button_count; i++) {
            if (model->library.buttons[i].remote == selected_remote) {
                os_button(content, model->library.buttons[i].name, action, (void *)token(A_EDIT_BUTTON, i));
            }
        }
    }
}

/* The modal's confirming button, when it has one. */
static void commit_button(lv_obj_t *row, modal_t kind)
{
    int commit;
    if (kind == M_SAVE) {
        commit = A_SAVE;
    } else if (kind == M_SEARCH) {
        commit = A_SEARCH_SAVE;
    } else if (kind == M_REMOTE) {
        commit = A_REMOTE_SAVE;
    } else if (kind == M_BUTTON) {
        commit = A_BUTTON_SAVE;
    } else if (kind == M_DETAILS && page == P_MANDOS) {
        commit = A_EDIT_REMOTE;
    } else {
        commit = 0;
    }
    if (commit) {
        int commit_label;
        if (kind == M_SEARCH) {
            commit_label = OS_W_SEARCH;
        } else if (kind == M_DETAILS) {
            commit_label = OS_W_EDIT;
        } else {
            commit_label = OS_W_SAVE;
        }
        os_button_main(row, T(commit_label), SG_ACCENT, action, (void *)token(commit, 0));
    }
}

static void modal_build(modal_t kind, const char *remote_name, const char *button_name, bool favorite)
{
    os_input_hide();
    lv_obj_t *card = os_modal_open(OS_MODAL_CENTRE);
    modal_kind = kind;
    lv_obj_set_height(card, os_wide() ? lv_display_get_vertical_resolution(NULL) - 32 : 780);
    lv_obj_set_style_pad_all(card, 24, 0);
    lv_obj_set_style_pad_row(card, 16, 0);
    lv_obj_set_scrollable(card, false);
    remote_field = button_field = favorite_switch = NULL;
    int title;
    if (kind == M_CHOOSE || kind == M_SAVE) {
        title = T_SAVE_BUTTON;
    } else if (kind == M_SEARCH) {
        title = OS_W_SEARCH;
    } else if (kind == M_DETAILS) {
        title = T_DETAILS;
    } else if (kind == M_REMOTE) {
        title = T_EDIT_REMOTE;
    } else if (kind == M_BUTTON) {
        title = T_EDIT_BUTTON;
    } else {
        title = T_ERROR;
    }
    label(card, T(title), &aether_font_32, OS_C_TEXT);
    lv_obj_t *content = sg_scroll(card);
    if (kind == M_CHOOSE) {
        choose_content(content);
    } else if (kind == M_SAVE) {
        save_content(content, remote_name, button_name);
    } else if (kind == M_SEARCH) {
        remote_field = field(content, T(T_REMOTE_NAME), remote_name ? remote_name : filter, sizeof(filter));
    } else if (kind == M_REMOTE) {
        if (!remote_content(content, remote_name, favorite)) {
            return;
        }
    } else if (kind == M_BUTTON) {
        if (!button_content(content, button_name)) {
            return;
        }
    } else if (kind == M_DETAILS) {
        details_content(content);
    } else {
        label(content, notice_text, &aether_font_26, OS_C_TEXT);
    }
    lv_obj_t *row = sg_row(card, OS_ROW_MIN);
    lv_obj_set_style_pad_column(row, 32, 0);
    os_button(row, T(kind == M_NOTICE || kind == M_DETAILS ? OS_W_CLOSE : OS_W_CANCEL), action,
        (void *)token(A_CLOSE, 0));
    commit_button(row, kind);
}
static void save_form(uint32_t id)
{
    form_remote = id;
    modal_build(M_SAVE, NULL, NULL, false);
}
static void remote_remove_yes(void *arg)
{
    (void)arg;
    save_request = submit((ir_request_t){.command = IR_REMOVE_REMOTE, .id = selected_remote});
}
static void button_remove_yes(void *arg)
{
    (void)arg;
    save_request = submit((ir_request_t){.command = IR_REMOVE_BUTTON, .index = form_button});
}
/* The form the question replaces took its error label with it. */
static void remove_ask(bool whole)
{
    const sg_remote_t *r = remote(selected_remote);
    if (whole ? !r : form_button >= model->library.button_count) {
        return;
    }
    os_confirm(&(os_confirm_t){.question = T(whole ? T_REMOVE_REMOTE_ASK : T_REMOVE_BUTTON_ASK),
        .name = whole ? r->name : model->library.buttons[form_button].name,
        .detail = whole ? NULL : T(T_FILE_KEPT),
        .verb = OS_CONFIRM_REMOVE,
        .yes = whole ? remote_remove_yes : button_remove_yes});
}
/* A remote's row, swiped aside. */
static void remote_swiped(lv_event_t *event)
{
    if (!save_request) {
        selected_remote = (uint32_t)((uintptr_t)lv_event_get_user_data(event) & 65535);
        remote_remove_yes(NULL);
    }
}
static void action(lv_event_t *event)
{
    uintptr_t data = (uintptr_t)lv_event_get_user_data(event);
    int a = (int)(data >> 16);
    size_t index = data & 65535;
    ir_request_t request = {0};
    if (save_request && (a == A_SAVE || a == A_REMOTE_SAVE || a == A_BUTTON_SAVE || a == A_REMOTE_REMOVE ||
                            a == A_BUTTON_REMOVE)) {
        return;
    }
    switch (a) {
    case A_MANDOS:
        remote_detail = false;
        go(P_MANDOS, true);
        break;
    case A_CAPTURE:
        wizard_remote = 0;
        go(P_CAPTURE, true);
        break;
    case A_FILES:
        file_button = 0;
        go(P_FILES, true);
        if (model->file_count) {
            selected_file = 0;
            submit((ir_request_t){.command = IR_FILE_OPEN, .index = 0});
        }
        break;
    case A_ADD_REMOTE:
        wizard_remote = 0;
        receive(false);
        break;
    case A_REMOTE:
        selected_remote = (uint32_t)index;
        remote_detail = true;
        dirty = true;
        break;
    case A_ADD_BUTTON:
        wizard_remote = selected_remote;
        receive(false);
        break;
    case A_LISTEN:
        receive(false);
        break;
    case A_RECORD:
        receive(true);
        break;
    case A_STOP:
        submit((ir_request_t){.command = IR_STOP_RECEIVE});
        break;
    case A_DISCARD:
        go(P_CAPTURE, true);
        break;
    case A_SEND_BUTTON:
        selected_button = index;
        submit((ir_request_t){.command = IR_SEND_BUTTON, .index = index});
        break;
    case A_SEND_PENDING:
        submit((ir_request_t){.command = IR_SEND_PENDING});
        break;
    case A_NEW_REMOTE:
        save_form(0);
        break;
    case A_CHOOSE:
        modal_build(M_CHOOSE, NULL, NULL, false);
        break;
    case A_SAVE_REMOTE:
        save_form((uint32_t)index);
        break;
    case A_SAVE:
        request.command = IR_SAVE;
        request.id = form_remote;
        if (remote_field) {
            snprintf(request.name, sizeof(request.name), "%s", lv_textarea_get_text(remote_field));
        }
        snprintf(request.button, sizeof(request.button), "%s", lv_textarea_get_text(button_field));
        if (!*request.button || (!request.id && !*request.name)) {
            form_error(T_NAME_ERROR);
            break;
        }
        save_request = submit(request);
        if (!save_request) {
            form_error(T_BUSY);
        }
        break;
    case A_CLOSE:
        close_modal();
        break;
    case A_SEARCH:
        modal_build(M_SEARCH, NULL, NULL, false);
        break;
    case A_SEARCH_SAVE:
        snprintf(filter, sizeof(filter), "%s", lv_textarea_get_text(remote_field));
        close_modal();
        remote_detail = false;
        dirty = true;
        break;
    case A_ALL:
        favorites = false;
        remote_detail = false;
        dirty = true;
        break;
    case A_FAVORITES:
        favorites = true;
        remote_detail = false;
        dirty = true;
        break;
    case A_DETAILS:
        modal_build(M_DETAILS, NULL, NULL, false);
        break;
    case A_EDIT_REMOTE:
        modal_build(M_REMOTE, NULL, NULL, false);
        break;
    case A_REMOTE_SAVE:
        request.command = IR_EDIT_REMOTE;
        request.id = selected_remote;
        snprintf(request.name, sizeof(request.name), "%s", lv_textarea_get_text(remote_field));
        request.favorite = lv_obj_has_state(favorite_switch, LV_STATE_CHECKED);
        save_request = submit(request);
        break;
    case A_REMOTE_REMOVE:
        remove_ask(true);
        break;
    case A_EDIT_BUTTON:
        form_button = index;
        modal_build(M_BUTTON, NULL, NULL, false);
        break;
    case A_BUTTON_SAVE:
        request.command = IR_EDIT_BUTTON;
        request.index = form_button;
        snprintf(request.button, sizeof(request.button), "%s", lv_textarea_get_text(button_field));
        save_request = submit(request);
        break;
    case A_BUTTON_REMOVE:
        remove_ask(false);
        break;
    case A_FILE:
        selected_file = index;
        file_button = 0;
        submit((ir_request_t){.command = IR_FILE_OPEN, .index = index});
        if (!os_wide()) {
            go(P_FILE, false);
        }
        break;
    case A_FILE_SEND:
        file_button = index;
        submit((ir_request_t){.command = IR_FILE_SEND, .index = index});
        break;
    case A_FILE_CHOOSE:
        snprintf(save_default, sizeof(save_default), "%s", model->file_buttons[file_button].name);
        modal_build(M_CHOOSE, NULL, NULL, false);
        break;
    case A_RAW:
        zoom = 1;
        go(P_RAW, false);
        break;
    case A_ZOOM_IN:
        if (zoom < 8) {
            zoom *= 2;
        }
        draw_wave();
        break;
    case A_ZOOM_OUT:
        if (zoom > 1) {
            zoom /= 2;
        }
        draw_wave();
        break;
    case A_DECODE:
        submit((ir_request_t){.command = IR_DECODE});
        break;
    case A_UNIVERSALS:
        go(P_UNIVERSALS, true);
        break;
    case A_LIB_DOWNLOAD:
        if (!svc_ir_universals_download()) {
            notice(T(T_BUSY));
        }
        break;
    case A_LIB_CANCEL:
        svc_ir_universals_cancel();
        break;
    case A_DEVICE:
        device = (unsigned)index;
        if (!os_wide()) {
            go(P_UNIVERSAL, false);
        } else {
            dirty = true;
        }
        break;
    case A_COMMAND: {
        size_t count;
        const universal_command_t *cmd = commands(&count);
        if (index >= count) {
            break;
        }
        request.command = IR_UNIVERSAL_START;
        request.device = (int)device;
        snprintf(request.key, sizeof(request.key), "%s", cmd[index].key);
        snprintf(save_default, sizeof(save_default), "%s", T(cmd[index].label));
        submit(request);
        go(P_SEARCH, false);
        break;
    }
    case A_PAUSE:
        submit((ir_request_t){.command = IR_UNIVERSAL_PAUSE});
        break;
    case A_RESPONDED:
        submit((ir_request_t){.command = IR_UNIVERSAL_FOUND});
        break;
    case A_USTOP:
        submit((ir_request_t){.command = IR_UNIVERSAL_STOP});
        go(P_UNIVERSAL, false);
        break;
    case A_CONTINUE:
        submit((ir_request_t){.command = IR_UNIVERSAL_CONTINUE});
        go(P_SEARCH, false);
        break;
    case A_MATCH_SAVE:
        modal_build(M_CHOOSE, NULL, NULL, false);
        break;
    }
}
static void resize(lv_event_t *event)
{
    (void)event;
    if (root && os_wide() != was_wide) {
        dirty = true;
    }
}
/* The worker finished a command: follow its result. */
static void completion_handle(uint32_t previous_sent)
{
    seen_completion = model->completed;
    if (model->last_command == IR_STOP_RECEIVE && model->state == IR_IDLE) {
        next_page = P_CAPTURE;
        dirty = true;
        notice(T(T_NO_SIGNAL));
    }
    if (save_request && seen_completion == save_request) {
        save_request = 0;
        if (model->ok) {
            close_modal();
            selected_remote = model->selected_remote ? model->selected_remote : selected_remote;
            remote_detail = true;
            filter[0] = 0;
            favorites = false;
            next_page = P_MANDOS;
            dirty = true;
        } else if ((remote_field || button_field) && os_modal_is_open()) {
            form_error(model->name_error ? T_NAME_ERROR : T_ERROR);
        } else {
            notice(T(T_ERROR));
        }
    } else if (!model->ok) {
        notice(T(model->last_command == IR_DECODE ? T_NOT_DECODED : T_ERROR));
    }
    if (model->sent != previous_sent) {
        const char *name = page == P_MANDOS && selected_button < model->library.button_count
                               ? model->library.buttons[selected_button].name
                               : model->signal_name;
        snprintf(sent_text, sizeof(sent_text), "%s · %s", T(T_SENT), name);
        sent_until = lv_tick_get() + 1600;
        if (status_label && page != P_SEARCH) {
            lv_label_set_text(status_label, sent_text);
            lv_obj_set_style_text_color(status_label, lv_color_hex(OS_C_GOOD), 0);
        }
    }
}

static void page_follow_state(bool state_changed, bool completed)
{
    page_t intended = dirty ? next_page : page;
    if ((intended == P_LISTEN || intended == P_RECORD) && model->state == IR_CAPTURED) {
        next_page = P_REVIEW;
        dirty = true;
    }
    if (intended == P_SEARCH && model->state == IR_MATCH) {
        next_page = P_MATCH;
        dirty = true;
    }
    if (state_changed && model->state == IR_FAILED) {
        if (intended == P_LISTEN || intended == P_RECORD) {
            next_page = P_CAPTURE;
            dirty = true;
        } else if (intended == P_SEARCH) {
            next_page = P_UNIVERSAL;
            dirty = true;
        }
        if (!completed) {
            notice(T(T_ERROR));
        }
    }
}

/* Rebuilds the page, and an open modal with what was typed into it. */
static void rebuild(bool wide_changed)
{
    char rn[SG_REMOTE_NAME] = {0};
    char bn[SG_BUTTON_NAME] = {0};
    bool fav = false;
    modal_t m = modal_kind;
    if (wide_changed && os_modal_is_open()) {
        if (remote_field) {
            snprintf(rn, sizeof(rn), "%s", lv_textarea_get_text(remote_field));
        }
        if (button_field) {
            snprintf(bn, sizeof(bn), "%s", lv_textarea_get_text(button_field));
        }
        fav = favorite_switch && lv_obj_has_state(favorite_switch, LV_STATE_CHECKED);
    }
    dirty = false;
    was_wide = os_wide();
    build();
    if (wide_changed && os_modal_is_open()) {
        modal_build(m, rn, bn, fav);
    }
}

/* The universal search's count, bar and status. */
static void search_progress_paint(void)
{
    char text[64];
    if (model->state == IR_LOADING) {
        snprintf(text, sizeof(text), "…");
    } else {
        snprintf(text, sizeof(text), "%u / %u", (unsigned)model->universal_current,
            (unsigned)model->universal_total);
    }
    lv_label_set_text(count_label, text);
    os_loading_set(progress_ring, model->state == IR_LOADING || !model->universal_total
                                      ? OS_LOADING_UNKNOWN
                                      : (int)(model->universal_progress * 100 / model->universal_total));
    int status_id;
    if (model->state == IR_LOADING) {
        status_id = OS_W_LOADING;
    } else if (model->paused && model->universal_progress >= model->universal_total) {
        status_id = T_FINISHED;
    } else if (model->paused) {
        status_id = OS_W_PAUSED;
    } else {
        status_id = T_TRYING;
    }
    lv_label_set_text(status_label, T(status_id));
}

static void tick(lv_timer_t *unused)
{
    (void)unused;
    if (!root || !svc_ir_get(fresh)) {
        return;
    }
    bool changed = fresh->generation != model->generation, completed = fresh->completed != seen_completion;
    bool ready_changed = fresh->ready != model->ready, state_changed = fresh->state != model->state,
         paused_changed = fresh->paused != model->paused;
    uint32_t previous_sent = model->sent;
    bool library_changed = fresh->universals.ready != model->universals.ready ||
                           fresh->universals.state != model->universals.state;
    *model = *fresh;
    if (completed) {
        completion_handle(previous_sent);
    }
    /* A worker can finish/fail before the next UI tick builds a requested page. */
    page_follow_state(state_changed, completed);
    if (ready_changed || (library_changed && (page == P_UNIVERSALS || page == P_UNIVERSAL)) ||
        (completed && (page == P_FILES || page == P_FILE || page == P_RAW)) ||
        (page == P_SEARCH && (state_changed || paused_changed))) {
        dirty = true;
    }
    bool wide_changed = was_wide != os_wide();
    if (dirty) {
        rebuild(wide_changed);
    }
    bool awake = page == P_LISTEN || page == P_RECORD || (page == P_SEARCH && !model->paused);
    if (awake && !wake_held) {
        os_power_wake_lock();
        wake_held = true;
    } else if (!awake && wake_held) {
        os_power_wake_unlock();
        wake_held = false;
    }
    if (lib_wait) {
        library_progress_paint();
    }
    if (page == P_SEARCH && count_label) {
        search_progress_paint();
    } else if (page == P_RECORD && count_label) {
        char text[64];
        unsigned seconds = (lv_tick_get() - recording_started) / 1000;
        snprintf(text, sizeof(text), "%02u:%02u", seconds / 60, seconds % 60);
        lv_label_set_text(count_label, text);
        snprintf(text, sizeof(text), T(T_PULSES_COUNT), (unsigned)model->pulses);
        lv_label_set_text(status_label, text);
    }
    if (changed && wave) {
        draw_wave();
    }
    if (status_label && page != P_SEARCH && page != P_RECORD && sent_until && lv_tick_get() >= sent_until) {
        sent_until = 0;
        lv_label_set_text(status_label, model->protocol);
        lv_obj_set_style_text_color(status_label, lv_color_hex(OS_C_DIM), 0);
    }
}
static bool on_back(void)
{
    if (os_modal_is_open()) {
        close_modal();
        return true;
    }
    switch (page) {
    case P_MANDOS:
        if (!os_wide() && remote_detail) {
            remote_detail = false;
            dirty = true;
            return true;
        }
        return false;
    case P_UNIVERSALS:
        go(P_MANDOS, true);
        break;
    case P_UNIVERSAL:
        go(P_UNIVERSALS, true);
        break;
    case P_SEARCH:
    case P_MATCH:
        go(P_UNIVERSAL, true);
        break;
    case P_FILE:
    case P_RAW:
        go(P_FILES, true);
        break;
    case P_LISTEN:
    case P_RECORD:
    case P_REVIEW:
        go(P_CAPTURE, true);
        break;
    default:
        go(P_MANDOS, true);
        break;
    }
    return true;
}
static void on_create(lv_obj_t *parent)
{
    root = parent;
    page = next_page = P_MANDOS;
    filter[0] = 0;
    dirty = true;
    was_wide = os_wide();
    model = heap_caps_calloc(1, sizeof(*model), MALLOC_CAP_SPIRAM);
    fresh = heap_caps_calloc(1, sizeof(*fresh), MALLOC_CAP_SPIRAM);
    timings = heap_caps_malloc(IR_TIMINGS_MAX * sizeof(*timings), MALLOC_CAP_SPIRAM);
    points = heap_caps_malloc(2466 * sizeof(*points), MALLOC_CAP_SPIRAM);
    sg_root_style(root);
    lv_obj_add_event_cb(root, resize, LV_EVENT_SIZE_CHANGED, NULL);
    if (!model || !fresh || !timings || !points || !svc_ir_start()) {
        label(root, T(T_ERROR), &aether_font_26, OS_C_DIM);
        return;
    }
    submit((ir_request_t){.command = IR_OPEN});
    timer = lv_timer_create(tick, 100, NULL);
    build();
}
static void on_destroy(void)
{
    if (timer) {
        lv_timer_delete(timer);
        timer = NULL;
    }
    svc_ir_close();
    close_modal();
    if (wake_held) {
        os_power_wake_unlock();
        wake_held = false;
    }
    free(model);
    free(fresh);
    free(timings);
    free(points);
    model = fresh = NULL;
    timings = NULL;
    points = NULL;
    root = body = status_label = count_label = progress_ring = wave = graph = axis_end = NULL;
    save_request = seen_completion = sent_until = 0;
    remote_detail = false;
    wizard_remote = 0;
}
static const char *name(void)
{
    return T(T_NAME);
}
static const os_app_t APP = {.id = "infrared",
    .name = name,
    .icon = AETHER_SYM_INFRARED,
    .color = 0xf5a120,
    .needs_sd = true,
    .on_create = on_create,
    .on_destroy = on_destroy,
    .on_back = on_back};
void app_infrared_register(void)
{
    os_app_register(&APP);
}
