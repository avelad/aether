/* Remote library, guided detection and offline timing inspection.
 * Only the UI timer touches LVGL. Offline decoding owns its input and decoder
 * instances on a separate worker; closing a view cancels without waiting. */
#include "subghz_workbench.h"
#include "subghz_ui.h"
#include "subghz_detection.h"
#include "subghz_library.h"
#include "flipper_subghz.h"
#include "aether_font.h"
#include "aether_icons.h"
#include "os_chips.h"
#include "os_confirm.h"
#include "os_core.h"
#include "os_empty.h"
#include "os_i18n.h"
#include "os_input.h"
#include "os_modal.h"
#include "os_palette.h"
#include "os_power.h"
#include "os_fmt.h"
#include "os_label.h"
#include "os_loading.h"
#include "os_words.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <ctype.h>
#include <limits.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "app_subghz_i18n_W.inc"
static const char *W(int id)
{
    const char *s = W_STR[os_i18n_lang()][id];
    return s ? s : W_STR[OS_LANG_EN][id];
}
#define SG_DIR      "/sdcard/subghz"
#define INDEX       SG_DIR "/library.tsv"
#define RUNS_MAX    16384
#define RESULTS_MAX 8
/* Two points per display column, including the widest shipping panel. */
#define TRACE_POINTS_MAX 2466
#define CARD             OS_C_CARD
#define MUTED            OS_C_DIM
#define BLUE             SG_ACCENT
#define GREEN            OS_C_GOOD
static const char *const PRESETS[] = {"AM650", "AM270", "FM238", "FM476"};
static subghz_workbench_port_t port;
static sg_library_t *library;
static bool library_ready;
static lv_obj_t *lib_root, *lib_list, *lib_detail;
static uint32_t selected_remote;
static bool library_embedded, remote_detail, favorites_only;
static lv_obj_t *send_status;
static uint32_t send_status_until, wizard_remote;
static char filter[SG_REMOTE_NAME];
static board_subghz_signal_t pending_signal;
static int32_t *pending_pulses;
static size_t pending_count;
static char pending_file[SG_FILE_NAME];
static bool modal_transition;
/* Borrowed from the signal-detail view; clicking copies into the save form. */
static const board_subghz_signal_t *choice_signal;
static const int32_t *choice_pulses;
static size_t choice_count;
static lv_obj_t *remote_field, *button_field, *form_error, *favorite_switch;
static uint32_t form_remote;
static size_t form_button;
static void library_build(void);
static void tool_build(void);
static void workbench_tick(lv_timer_t *t);
static void wizard_open(lv_event_t *e);
static void library_edit(lv_event_t *e);
static void show_result(lv_obj_t *p, const board_subghz_signal_t *sig);

static bool wide(void)
{
    return lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL);
}
static lv_obj_t *box(lv_obj_t *p, lv_flex_flow_t flow, bool solid)
{
    return sg_box(p, flow, solid);
}
static lv_obj_t *label(lv_obj_t *p, const char *s, const lv_font_t *font, uint32_t color)
{
    return sg_label(p, s, font, color);
}
static lv_obj_t *prose(lv_obj_t *p, const char *s, const lv_font_t *font, uint32_t color)
{
    lv_obj_t *l = label(p, s, font, color);
    lv_obj_set_width(l, LV_PCT(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    return l;
}
static lv_obj_t *button(
    lv_obj_t *p, const char *text, int height, uint32_t color, lv_event_cb_t cb, uintptr_t data)
{
    return sg_button(p, text, height, color, cb, data);
}
static lv_obj_t *full_button(lv_obj_t *p, const char *s, uint32_t color, lv_event_cb_t cb, uintptr_t data)
{
    lv_obj_t *b = button(p, s, OS_ROW_MIN, color, cb, data);
    lv_obj_set_width(b, LV_PCT(100));
    lv_obj_t *l = lv_obj_get_child(b, 0);
    lv_obj_set_width(l, LV_PCT(100));
    os_label_cut(l);
    return b;
}
static lv_obj_t *field(lv_obj_t *p, const char *hint, const char *value, size_t max)
{
    label(p, hint, &aether_font_20, MUTED);
    lv_obj_t *t = lv_textarea_create(p);
    lv_textarea_set_one_line(t, true);
    lv_obj_set_size(t, LV_PCT(100), OS_ROW_MIN);
    lv_textarea_set_max_length(t, max - 1);
    lv_obj_set_style_text_font(t, &aether_font_26, 0);
    lv_textarea_set_text(t, value ? value : "");
    os_input_bind(t);
    return t;
}
static void close_modal(lv_event_t *e)
{
    (void)e;
    os_input_hide();
    os_modal_close();
}
static void notice(const char *s)
{
    lv_obj_t *m = os_modal_open(OS_MODAL_CENTRE);
    prose(m, s, &aether_font_26, OS_C_WHITE);
    full_button(m, os_word(OS_W_CLOSE), OS_C_WELL, close_modal, 0);
}
static void radio_text(const board_subghz_signal_t *sig, char *out, size_t cap)
{
    char mhz[24];
    os_fmt_mhz(mhz, sizeof(mhz), sig->frequency, 2, 3);
    snprintf(out, cap, "%s · %s", mhz, PRESETS[sig->preset % 4]);
}
static void root_style(lv_obj_t *root)
{
    sg_root_style(root);
}
static void panes(lv_obj_t *root, lv_obj_t **left, lv_obj_t **right, int pct)
{
    lv_obj_t *body = box(root, wide() ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN, false);
    lv_obj_set_height(body, 0);
    lv_obj_set_flex_grow(body, 1);
    lv_obj_set_style_pad_column(body, 24, 0);
    *left = box(body, LV_FLEX_FLOW_COLUMN, false);
    *right = box(body, LV_FLEX_FLOW_COLUMN, false);
    if (wide()) {
        lv_obj_set_size(*left, LV_PCT(pct), LV_PCT(100));
        lv_obj_set_size(*right, 0, LV_PCT(100));
        sg_grow(*right);
    } else {
        lv_obj_set_height(*left, LV_SIZE_CONTENT);
        lv_obj_set_height(*right, 0);
        lv_obj_set_flex_grow(*right, 1);
    }
}
static sg_remote_t *remote(uint32_t id)
{
    if (library) {
        for (size_t i = 0; i < library->remote_count; i++) {
            if (library->remotes[i].id == id) {
                return &library->remotes[i];
            }
        }
    }
    return NULL;
}
static bool ensure_library(void)
{
    if (!library) {
        library = heap_caps_calloc(1, sizeof(*library), MALLOC_CAP_SPIRAM);
        if (library) {
            library_ready = sg_library_load(library, INDEX);
        }
    }
    return library && library_ready;
}
static bool persist(void)
{
    mkdir(SG_DIR, 0777);
    if (sg_library_save(library, INDEX)) {
        return true;
    }
    library_ready = sg_library_load(library, INDEX);
    return false;
}
static void pending_free(void)
{
    free(pending_pulses);
    pending_pulses = NULL;
    pending_count = 0;
    pending_file[0] = 0;
}
static void save_modal_deleted(lv_event_t *e)
{
    (void)e;
    if (!modal_transition) {
        pending_free();
    }
    remote_field = button_field = form_error = NULL;
}
static lv_obj_t *save_modal(void)
{
    modal_transition = true;
    os_input_hide();
    lv_obj_t *m = os_modal_open(OS_MODAL_CENTRE);
    modal_transition = false;
    lv_obj_add_event_cb(m, save_modal_deleted, LV_EVENT_DELETE, NULL);
    return m;
}
static void save_commit(lv_event_t *e)
{
    (void)e;
    const char *name = lv_textarea_get_text(button_field);
    uint32_t id = form_remote;
    if (!id) {
        id = sg_library_add_remote(library, lv_textarea_get_text(remote_field));
    }
    char file[SG_FILE_NAME];
    snprintf(file, sizeof(file), "%s", pending_file);
    /* Validate the metadata before writing a new signal. Failed changes are
     * reloaded so an error never leaves an unsaved remote in the UI. */
    if (!id || !sg_library_add_button(library, id, name, file[0] ? file : "pending")) {
        library_ready = sg_library_load(library, INDEX);
        lv_label_set_text(form_error, W(W_NAME_INVALID));
        return;
    }
    bool created = !file[0];
    if (created && !port.save(&pending_signal, pending_pulses, pending_count, file, sizeof(file))) {
        library_ready = sg_library_load(library, INDEX);
        lv_label_set_text(form_error, W(W_SAVE_ERROR));
        return;
    }
    snprintf(library->buttons[library->button_count - 1].file, SG_FILE_NAME, "%s", file);
    if (!persist()) {
        if (created) {
            char path[128];
            snprintf(path, sizeof(path), SG_DIR "/%s.sub", file);
            remove(path);
        }
        lv_label_set_text(form_error, W(W_SAVE_ERROR));
        return;
    }
    selected_remote = id;
    remote_detail = true;
    filter[0] = 0;
    favorites_only = false;
    os_input_hide();
    os_modal_close();
    if (lib_root) {
        library_build();
    }
    if (port.saved) {
        port.saved();
    }
}
static void save_form_for_remote(uint32_t id)
{
    form_remote = id;
    lv_obj_t *m = save_modal();
    lv_obj_set_height(m, wide() ? lv_display_get_vertical_resolution(NULL) - 32 : 608);
    lv_obj_set_style_pad_all(m, 24, 0);
    lv_obj_set_style_pad_row(m, 16, 0);
    lv_obj_set_scrollable(m, false);
    prose(m, W(W_SAVE_BUTTON), &aether_font_32, OS_C_TEXT);
    lv_obj_t *content = sg_scroll(m);
    if (form_remote) {
        prose(content, remote(form_remote)->name, &aether_font_26, MUTED);
    }
    lv_obj_t *fields = box(content, wide() ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN, false);
    if (!form_remote) {
        lv_obj_t *remote_box = box(fields, LV_FLEX_FLOW_COLUMN, false);
        if (wide()) {
            sg_grow(remote_box);
        }
        remote_field = field(remote_box, W(W_REMOTE_NAME), "", SG_REMOTE_NAME);
        os_input_set_autocap(remote_field, true);
    }
    lv_obj_t *button_box = box(fields, LV_FLEX_FLOW_COLUMN, false);
    if (wide()) {
        sg_grow(button_box);
    }
    char initial[32];
    for (size_t n = 0; n <= library->button_count; n++) {
        if (n < 26) {
            snprintf(initial, sizeof(initial), "%c", (int)('A' + n));
        } else {
            snprintf(initial, sizeof(initial), W(W_BUTTON_N), (unsigned)(n + 1));
        }
        bool taken = false;
        for (size_t i = 0; i < library->button_count; i++) {
            if (library->buttons[i].remote == form_remote && !strcmp(library->buttons[i].name, initial)) {
                taken = true;
                break;
            }
        }
        if (!taken) {
            break;
        }
    }
    button_field = field(button_box, W(W_BUTTON_NAME), initial, SG_BUTTON_NAME);
    os_input_set_autocap(button_field, true);
    form_error = prose(content, "", &aether_font_20, OS_C_BAD);
    lv_obj_t *row = sg_row(m, OS_ROW_MIN);
    sg_grow(button(row, os_word(OS_W_CANCEL), OS_ROW_MIN, OS_C_WELL, close_modal, 0));
    sg_grow(button(row, os_word(OS_W_SAVE), OS_ROW_MIN, BLUE, save_commit, 0));
}
static void save_form(lv_event_t *e)
{
    save_form_for_remote((uint32_t)(uintptr_t)lv_event_get_user_data(e));
}
static bool prepare_save(
    const board_subghz_signal_t *sig, const int32_t *pulses, size_t count, const char *existing)
{
    if (!ensure_library()) {
        notice(W(W_INDEX_ERROR));
        return false;
    }
    pending_free();
    pending_signal = *sig;
    if (count) {
        pending_pulses = heap_caps_malloc(count * sizeof(int32_t), MALLOC_CAP_SPIRAM);
        if (!pending_pulses) {
            notice(os_word(OS_W_NO_MEMORY));
            return false;
        }
        memcpy(pending_pulses, pulses, count * sizeof(int32_t));
        pending_count = count;
    }
    if (existing) {
        snprintf(pending_file, sizeof(pending_file), "%s", existing);
    }
    return true;
}
void subghz_workbench_save(
    const board_subghz_signal_t *sig, const int32_t *pulses, size_t count, const char *existing)
{
    if (!prepare_save(sig, pulses, count, existing)) {
        return;
    }
    lv_obj_t *m = save_modal();
    lv_obj_set_height(m, wide() ? lv_display_get_vertical_resolution(NULL) - 32 : 608);
    lv_obj_set_style_pad_all(m, 24, 0);
    lv_obj_set_style_pad_row(m, 16, 0);
    lv_obj_set_scrollable(m, false);
    sg_heading(m, W(W_SAVE_BUTTON), W(W_GROUP_HINT));
    full_button(m, W(W_NEW_REMOTE), BLUE, save_form, 0);
    lv_obj_t *choices = sg_scroll(m);
    for (size_t i = 0; i < library->remote_count; i++) {
        char name[96];
        snprintf(name, sizeof(name), W(W_ADD_TO), library->remotes[i].name);
        full_button(choices, name, OS_C_WELL, save_form, library->remotes[i].id);
    }
    full_button(m, os_word(OS_W_CANCEL), OS_C_WELL, close_modal, 0);
}
static void save_choice(lv_event_t *e)
{
    uint32_t id = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    if (prepare_save(choice_signal, choice_pulses, choice_count, NULL)) {
        save_form_for_remote(id);
    }
}
static void save_other_remote(lv_event_t *e)
{
    (void)e;
    subghz_workbench_save(choice_signal, choice_pulses, choice_count, NULL);
}
void subghz_workbench_save_choices(
    lv_obj_t *p, const board_subghz_signal_t *sig, const int32_t *pulses, size_t count)
{
    choice_signal = sig;
    choice_pulses = pulses;
    choice_count = count;
    sg_heading(p, W(W_SAVE_BUTTON), W(W_GROUP_HINT));
    if (!ensure_library()) {
        prose(p, W(W_INDEX_ERROR), &aether_font_26, MUTED);
        return;
    }
    lv_obj_t *row = sg_row(p, OS_ROW_MIN);
    sg_grow(button(row, W(W_NEW_REMOTE), OS_ROW_MIN, BLUE, save_choice, 0));
    sg_remote_t *selected = remote(selected_remote);
    if (selected) {
        char text[96];
        snprintf(text, sizeof(text), W(W_ADD_TO), selected->name);
        sg_grow(button(row, library->remote_count > 1 ? W(W_SAVE_REMOTE) : text, OS_ROW_MIN, OS_C_CARD,
            library->remote_count > 1 ? save_other_remote : save_choice, selected->id));
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(row); i++) {
        lv_obj_t *l = lv_obj_get_child(lv_obj_get_child(row, i), 0);
        lv_obj_set_width(l, LV_PCT(100));
        os_label_cut(l);
    }
}
void subghz_workbench_result_info(lv_obj_t *p, const board_subghz_signal_t *sig)
{
    show_result(p, sig);
}
static void send_button(lv_event_t *e)
{
    const size_t index = (uintptr_t)lv_event_get_user_data(e);
    if (!library || index >= library->button_count) {
        return;
    }
    int32_t *pulses = heap_caps_malloc(RUNS_MAX * sizeof(int32_t), MALLOC_CAP_SPIRAM);
    board_subghz_signal_t sig;
    size_t count = 0;
    bool loaded = pulses && port.load(library->buttons[index].file, &sig, pulses, RUNS_MAX, &count);
    if (loaded && sig.rolling) {
        notice(W(W_ROLLING_HINT));
    } else if (loaded && count) {
        bool ok = port.send(&sig, pulses, count);
        if (send_status) {
            char text[96];
            snprintf(
                text, sizeof(text), "%s · %s", W(ok ? W_SENT : W_SEND_ERROR), library->buttons[index].name);
            lv_label_set_text(send_status, text);
            lv_obj_set_style_text_color(send_status, lv_color_hex(ok ? GREEN : OS_C_BAD), 0);
            send_status_until = lv_tick_get() + 1600;
        }
    } else {
        notice(W(W_FILE_ERROR));
    }
    free(pulses);
}
static void select_remote(lv_event_t *e)
{
    selected_remote = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    remote_detail = true;
    library_build();
}
static bool matches(const char *s, const char *needle)
{
    if (!*needle) {
        return true;
    }
    for (; *s; s++) {
        size_t i = 0;
        while (needle[i] && s[i] && tolower((unsigned char)s[i]) == tolower((unsigned char)needle[i])) {
            i++;
        }
        if (!needle[i]) {
            return true;
        }
    }
    return false;
}
static void search_commit(lv_event_t *e)
{
    snprintf(filter, sizeof(filter), "%s", lv_textarea_get_text(remote_field));
    os_input_hide();
    os_modal_close();
    library_build();
}
static void search_open(lv_event_t *e)
{
    lv_obj_t *m = os_modal_open(OS_MODAL_CENTRE);
    label(m, os_word(OS_W_SEARCH), &aether_font_32, OS_C_WHITE);
    remote_field = field(m, W(W_REMOTE_NAME), filter, sizeof(filter));
    full_button(m, os_word(OS_W_SEARCH), BLUE, search_commit, 0);
    full_button(m, os_word(OS_W_CANCEL), OS_C_WELL, close_modal, 0);
}
static void button_edit_save(lv_event_t *e)
{
    if (!sg_library_rename_button(library, form_button, lv_textarea_get_text(button_field))) {
        lv_label_set_text(form_error, W(W_NAME_INVALID));
        return;
    }
    if (!persist()) {
        lv_label_set_text(form_error, W(W_SAVE_ERROR));
        return;
    }
    close_modal(e);
    library_build();
}
static void button_unlink_yes(void *arg)
{
    (void)arg;
    sg_library_remove_button(library, form_button);
    if (!persist()) {
        os_confirm_failed(W(W_SAVE_ERROR), NULL);
        return;
    }
    library_build();
}
static void unlink_ask(int question, const char *name, void (*yes)(void *arg))
{
    os_confirm(&(os_confirm_t){.question = W(question),
        .name = name,
        .detail = W(W_UNLINK_HINT),
        .verb = OS_CONFIRM_REMOVE,
        .yes = yes});
}
static void button_unlink(lv_event_t *e)
{
    (void)e;
    if (form_button < library->button_count) {
        unlink_ask(W_UNLINK_ASK, library->buttons[form_button].name, button_unlink_yes);
    }
}
static void button_edit(lv_event_t *e)
{
    form_button = (uintptr_t)lv_event_get_user_data(e);
    if (form_button >= library->button_count) {
        return;
    }
    lv_obj_t *m = os_modal_open(OS_MODAL_CENTRE);
    label(m, W(W_EDIT_BUTTON), &aether_font_32, OS_C_WHITE);
    button_field = field(m, W(W_BUTTON_NAME), library->buttons[form_button].name, SG_BUTTON_NAME);
    os_input_set_autocap(button_field, true);
    prose(m, library->buttons[form_button].file, &aether_font_20, MUTED);
    form_error = prose(m, "", &aether_font_20, OS_C_BAD);
    full_button(m, os_word(OS_W_SAVE), BLUE, button_edit_save, 0);
    full_button(m, W(W_UNLINK), OS_C_WELL, button_unlink, 0);
    full_button(m, os_word(OS_W_CANCEL), OS_C_WELL, close_modal, 0);
}
static void remote_edit_save(lv_event_t *e)
{
    sg_remote_t *r = remote(selected_remote);
    if (!r) {
        return;
    }
    if (!sg_library_rename(library, r->id, lv_textarea_get_text(remote_field))) {
        lv_label_set_text(form_error, W(W_NAME_INVALID));
        return;
    }
    r->favorite = lv_obj_has_state(favorite_switch, LV_STATE_CHECKED);
    if (!persist()) {
        lv_label_set_text(form_error, W(W_SAVE_ERROR));
        return;
    }
    close_modal(e);
    library_build();
}
static void remote_unlink_yes(void *arg)
{
    (void)arg;
    sg_library_remove_remote(library, selected_remote);
    if (!persist()) {
        os_confirm_failed(W(W_SAVE_ERROR), NULL);
        return;
    }
    selected_remote = 0;
    library_build();
}
static void remote_unlink(lv_event_t *e)
{
    (void)e;
    const sg_remote_t *r = remote(selected_remote);
    if (r) {
        unlink_ask(W_REMOVE_REMOTE_ASK, r->name, remote_unlink_yes);
    }
}
static void library_edit(lv_event_t *e)
{
    sg_remote_t *r = remote(selected_remote);
    if (!r) {
        return;
    }
    lv_obj_t *m = os_modal_open(OS_MODAL_CENTRE);
    label(m, W(W_EDIT_REMOTE), &aether_font_32, OS_C_WHITE);
    remote_field = field(m, W(W_REMOTE_NAME), r->name, SG_REMOTE_NAME);
    os_input_set_autocap(remote_field, true);
    lv_obj_t *row = box(m, LV_FLEX_FLOW_ROW, false);
    lv_obj_set_height(row, OS_ROW_MIN);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    label(row, W(W_FAVORITE), &aether_font_26, OS_C_WHITE);
    favorite_switch = lv_switch_create(row);
    lv_obj_set_size(favorite_switch, 104, 56);
    lv_obj_set_ext_click_area(favorite_switch, 16);
    if (r->favorite) {
        lv_obj_add_state(favorite_switch, LV_STATE_CHECKED);
    }
    form_error = prose(m, "", &aether_font_20, OS_C_BAD);
    full_button(m, os_word(OS_W_SAVE), BLUE, remote_edit_save, 0);
    for (size_t i = 0; i < library->button_count; i++) {
        if (library->buttons[i].remote == r->id) {
            full_button(m, library->buttons[i].name, OS_C_WELL, button_edit, i);
        }
    }
    full_button(m, W(W_REMOVE_REMOTE), OS_C_WELL, remote_unlink, 0);
    full_button(m, os_word(OS_W_CANCEL), OS_C_WELL, close_modal, 0);
}
static void library_raw(lv_event_t *e)
{
    size_t index = (uintptr_t)lv_event_get_user_data(e);
    if (index >= library->button_count) {
        return;
    }
    int32_t *pulses = heap_caps_malloc(RUNS_MAX * sizeof(int32_t), MALLOC_CAP_SPIRAM);
    board_subghz_signal_t sig;
    size_t count = 0;
    if (!pulses || !port.load(library->buttons[index].file, &sig, pulses, RUNS_MAX, &count) || !count) {
        free(pulses);
        notice(W(W_FILE_ERROR));
        return;
    }
    close_modal(e);
    subghz_workbench_raw_open(&sig, pulses, count, library->buttons[index].file);
    free(pulses);
}
static void library_signals(lv_event_t *e)
{
    if (!remote(selected_remote)) {
        return;
    }
    lv_obj_t *m = os_modal_open(OS_MODAL_CENTRE);
    label(m, W(W_SIGNALS), &aether_font_32, OS_C_WHITE);
    for (size_t i = 0; i < library->button_count; i++) {
        if (library->buttons[i].remote == selected_remote) {
            lv_obj_t *card = box(m, LV_FLEX_FLOW_COLUMN, true);
            prose(card, library->buttons[i].name, &aether_font_26, OS_C_WHITE);
            board_subghz_signal_t sig;
            if (!port.load(library->buttons[i].file, &sig, NULL, 0, NULL)) {
                prose(card, W(W_FILE_ERROR), &aether_font_20, MUTED);
                continue;
            }
            char radio[64];
            radio_text(&sig, radio, sizeof(radio));
            if (sig.sub[0]) {
                show_result(card, &sig);
            } else {
                prose(card, sig.protocol, &aether_font_26, OS_C_WHITE);
                prose(card, radio, &aether_font_20, MUTED);
            }
            if (sig.rolling) {
                prose(card, W(W_ROLLING_HINT), &aether_font_20, MUTED);
            }
            if (!strcmp(sig.protocol, "RAW")) {
                full_button(card, W(W_RAW_LAB), BLUE, library_raw, i);
            }
        }
    }
    full_button(m, os_word(OS_W_EDIT), OS_C_WELL, library_edit, 0);
    full_button(m, os_word(OS_W_CLOSE), OS_C_WELL, close_modal, 0);
}
static void send_status_restore(void)
{
    if (!send_status) {
        return;
    }
    lv_label_set_text(send_status, "");
    lv_obj_set_style_text_color(send_status, lv_color_hex(MUTED), 0);
    for (size_t i = 0; i < library->button_count; i++) {
        if (library->buttons[i].remote == selected_remote) {
            board_subghz_signal_t sig;
            if (port.load(library->buttons[i].file, &sig, NULL, 0, NULL)) {
                char radio[64];
                radio_text(&sig, radio, sizeof(radio));
                lv_label_set_text(send_status, radio);
            }
            break;
        }
    }
}
static void favorites_changed(lv_event_t *e)
{
    favorites_only = (uintptr_t)lv_event_get_user_data(e) != 0;
    remote_detail = false;
    library_build();
}
static void add_button(lv_event_t *e)
{
    (void)e;
    subghz_workbench_detect(selected_remote);
}
/* Keeps the selection on a listed remote; returns the first one listed, 0 for none. */
static uint32_t library_select(void)
{
    uint32_t first = 0;
    bool shown = false;
    for (int favorite = 1; favorite >= 0; favorite--) {
        for (size_t i = 0; i < library->remote_count; i++) {
            sg_remote_t *r = &library->remotes[i];
            if (r->favorite != favorite || (favorites_only && !r->favorite) || !matches(r->name, filter)) {
                continue;
            }
            if (!first) {
                first = r->id;
            }
            if (r->id == selected_remote) {
                shown = true;
            }
        }
    }
    if (!shown) {
        selected_remote = first;
        remote_detail = false;
    }
    return first;
}

static void library_header(lv_obj_t *left, bool controls)
{
    int32_t head_h;
    if (controls) {
        head_h = 64;
    } else if (wide()) {
        head_h = 72;
    } else {
        head_h = 96;
    }
    lv_obj_t *h = sg_row(left, head_h);
    char breadcrumb[96];
    if (controls) {
        snprintf(breadcrumb, sizeof(breadcrumb), "%s / %s", W(W_LIBRARY), remote(selected_remote)->name);
    }
    lv_obj_t *title = label(h, controls ? breadcrumb : W(W_LIBRARY),
        controls ? &aether_font_20 : &aether_font_32, controls ? MUTED : OS_C_TEXT);
    sg_grow(title);
    os_label_scroll(title);
    if (!controls) {
        button(h, wide() ? os_word(OS_W_SEARCH) : W(W_ADD), OS_CHIP_H, wide() ? OS_C_CARD : BLUE,
            wide() ? search_open : wizard_open, 0);
    }
    if (!wide() && !controls) {
        full_button(left, os_word(OS_W_SEARCH), OS_C_WELL, search_open, 0);
        lv_obj_t *filters = os_chips(left);
        os_chip(filters, W(W_ALL), !favorites_only, SG_ACCENT, favorites_changed, (void *)0);
        os_chip(filters, W(W_FAVORITES), favorites_only, SG_ACCENT, favorites_changed, (void *)1);
    }
}

/* One remote in the list: name, button count and the protocol of its first button. */
static void remote_row(sg_remote_t *r)
{
    lv_obj_t *row = box(lib_list, LV_FLEX_FLOW_ROW, true);
    lv_obj_set_clickable(row, true);
    lv_obj_set_height(row, 112);
    lv_obj_set_style_pad_all(row, 20, 0);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_border_width(row, wide() && r->id == selected_remote ? 2 : 0, 0);
    lv_obj_set_style_border_color(row, lv_color_hex(BLUE), 0);
    label(row, AETHER_SYM_SUBGHZ, &aether_icons_40, r->favorite ? SG_LILAC : MUTED);
    lv_obj_t *g = box(row, LV_FLEX_FLOW_COLUMN, false);
    sg_grow(g);
    lv_obj_set_style_pad_row(g, 6, 0);
    lv_obj_t *name = prose(g, r->name, &aether_font_26, OS_C_TEXT);
    os_label_scroll(name);
    size_t buttons = sg_library_button_count(library, r->id);
    char meta[96];
    if (buttons == 1) {
        snprintf(meta, sizeof(meta), "%s", W(W_ONE_BUTTON));
    } else {
        snprintf(meta, sizeof(meta), W(W_BUTTONS_N), (unsigned)buttons);
    }
    for (size_t j = 0; j < library->button_count; j++) {
        if (library->buttons[j].remote == r->id) {
            board_subghz_signal_t sig;
            if (port.load(library->buttons[j].file, &sig, NULL, 0, NULL) && sig.protocol[0]) {
                size_t at = strlen(meta);
                snprintf(meta + at, sizeof(meta) - at, " · %s", sig.protocol);
            }
            break;
        }
    }
    lv_obj_t *count = prose(g, meta, &aether_font_20, MUTED);
    os_label_cut(count);
    label(row, r->favorite ? "FAV" : "›", &aether_font_26, SG_LILAC);
    lv_obj_add_event_cb(row, select_remote, LV_EVENT_CLICKED, (void *)(uintptr_t)r->id);
}

/* The selected remote: its buttons in a two-column grid, then its actions. */
static void remote_detail_build(lv_obj_t *right, sg_remote_t *r)
{
    lib_detail = box(right, LV_FLEX_FLOW_COLUMN, true);
    lv_obj_set_height(lib_detail, 0);
    lv_obj_set_flex_grow(lib_detail, 1);
    lv_obj_set_style_pad_row(lib_detail, 8, 0);
    lv_obj_t *head = box(lib_detail, LV_FLEX_FLOW_COLUMN, false);
    lv_obj_set_style_pad_row(head, 4, 0);
    prose(head, r->name, &aether_font_32, OS_C_TEXT);
    send_status = prose(head, "", &aether_font_20, MUTED);
    os_label_cut(send_status);
    send_status_restore();
    lv_obj_t *grid = sg_scroll(lib_detail);
    lv_obj_t *row = NULL;
    size_t n = 0;
    if (!wide()) {
        size_t rows = (sg_library_button_count(library, r->id) + 1) / 2;
        lv_obj_set_height(lib_detail, LV_SIZE_CONTENT);
        lv_obj_set_flex_grow(lib_detail, 0);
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
        lv_obj_set_flex_grow(grid, 0);
    }
    for (size_t i = 0; i < library->button_count; i++) {
        if (library->buttons[i].remote == r->id) {
            if (n % 2 == 0) {
                row = sg_row(grid, wide() ? OS_ROW_MIN : 144);
            }
            lv_obj_t *b =
                button(row, library->buttons[i].name, wide() ? OS_ROW_MIN : 144, SG_TINT, send_button, i);
            sg_grow(b);
            lv_obj_t *caption = lv_obj_get_child(b, 0);
            lv_obj_set_width(caption, LV_PCT(100));
            os_label_scroll(caption);
            board_subghz_signal_t sig;
            if (port.load(library->buttons[i].file, &sig, NULL, 0, NULL) && sig.rolling) {
                lv_obj_add_state(b, LV_STATE_DISABLED);
            }
            n++;
        }
    }
    row = sg_row(lib_detail, 96);
    lv_obj_set_style_pad_column(row, 32, 0);
    sg_grow(button(row, W(W_ADD_BUTTON), OS_CHIP_H, BLUE, add_button, 0));
    sg_grow(button(row, W(W_DETAILS), OS_CHIP_H, OS_C_WELL, library_signals, 0));
    if (!wide()) {
        full_button(right, W(W_EDIT_REMOTE), OS_C_WELL, library_edit, 0);
    }
}

static void library_build(void)
{
    if (!lib_root) {
        return;
    }
    send_status = NULL;
    send_status_until = 0;
    lv_obj_clean(lib_root);
    if (!library_embedded) {
        root_style(lib_root);
        if (port.chrome) {
            port.chrome(lib_root, SG_REMOTES);
        }
    }
    lv_obj_t *body = box(lib_root, wide() ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN, false);
    lv_obj_set_height(body, 0);
    lv_obj_set_flex_grow(body, 1);
    lv_obj_set_style_pad_column(body, 24, 0);
    lv_obj_t *left = box(body, LV_FLEX_FLOW_COLUMN, false);
    lv_obj_t *right = NULL;
    if (wide()) {
        lv_obj_set_size(left, LV_PCT(37), LV_PCT(100));
        right = box(body, LV_FLEX_FLOW_COLUMN, false);
        lv_obj_set_size(right, 0, LV_PCT(100));
        sg_grow(right);
    } else {
        lv_obj_set_height(left, 0);
        lv_obj_set_flex_grow(left, 1);
    }
    if (!ensure_library()) {
        prose(left, W(W_INDEX_ERROR), &aether_font_26, MUTED);
        return;
    }
    uint32_t first = library_select();
    const bool controls = !wide() && remote_detail && remote(selected_remote);
    library_header(left, controls);
    if (!controls) {
        lib_list = sg_scroll(left);
        for (int favorite = 1; favorite >= 0; favorite--) {
            for (size_t i = 0; i < library->remote_count; i++) {
                sg_remote_t *r = &library->remotes[i];
                if (r->favorite != favorite || (favorites_only && !r->favorite) ||
                    !matches(r->name, filter)) {
                    continue;
                }
                remote_row(r);
            }
        }
        if (!first) {
            /* ui-ok(empty): the capture button or the search box is on the same screen */
            os_empty(lib_list, W(*filter ? W_NO_MATCH : W_EMPTY_LIBRARY), NULL);
        }
        if (!wide()) {
            prose(left, W(W_REMOTE_FILES_HINT), &aether_font_20, MUTED);
        }
    } else {
        right = left;
    }
    if (!right) {
        return;
    }
    sg_remote_t *r = remote(selected_remote);
    if (!r) {
        prose(right, W(W_LIBRARY_HINT), &aether_font_26, MUTED);
        return;
    }
    remote_detail_build(right, r);
}
static lv_timer_t *workbench_timer;
static bool library_wide, tool_wide;
static void timer_start(void)
{
    if (!workbench_timer) {
        workbench_timer = lv_timer_create(workbench_tick, 200, NULL);
    }
}
static void library_create(lv_obj_t *root)
{
    library_embedded = false;
    lib_root = root;
    library_wide = wide();
    library_build();
    timer_start();
}
void subghz_workbench_library_unmount(void)
{
    lib_root = lib_list = lib_detail = send_status = NULL;
}
void subghz_workbench_library_mount(lv_obj_t *root)
{
    library_embedded = true;
    lib_root = root;
    library_wide = wide();
    library_build();
    timer_start();
}
bool subghz_workbench_library_back(void)
{
    if (!wide() && remote_detail) {
        remote_detail = false;
        library_build();
        return true;
    }
    return false;
}
static void library_destroy(void)
{
    os_input_hide();
    os_modal_close();
    subghz_workbench_library_unmount();
}
void subghz_workbench_library_open(void)
{
    port.pause();
    static const os_view_t v = {.on_create = library_create, .on_destroy = library_destroy};
    os_view_push(&v);
}
void subghz_workbench_init(const subghz_workbench_port_t *p)
{
    port = *p;
}

/* The view and worker hold separate references. A closed view never waits
 * for a worker, and a worker never dereferences a widget or a view's buffer. */
typedef struct {
    atomic_uint refs;
    atomic_bool cancel, done;
    atomic_size_t progress;
    int32_t *pulses;
    size_t count, found;
    uint32_t frequency;
    uint8_t preset;
    bool ok;
    flipper_subghz_decode_result_t results[RESULTS_MAX];
} decode_job_t;
static decode_job_t *job;
static void job_release(decode_job_t *j)
{
    if (j && atomic_fetch_sub_explicit(&j->refs, 1, memory_order_acq_rel) == 1) {
        free(j->pulses);
        free(j);
    }
}
static void job_cancel(void)
{
    if (job) {
        atomic_store(&job->cancel, true);
        job_release(job);
        job = NULL;
    }
}
static bool job_progress(size_t done, size_t total, void *ctx)
{
    decode_job_t *j = ctx;
    atomic_store(&j->progress, done);
    if (done < total) {
        vTaskDelay(pdMS_TO_TICKS(1));
    }
    return !atomic_load(&j->cancel);
}
static void decode_worker(void *ctx)
{
    decode_job_t *j = ctx;
    j->ok = flipper_subghz_decode_raw(
        j->pulses, j->count, j->frequency, j->preset, j->results, RESULTS_MAX, &j->found, job_progress, j);
    atomic_store_explicit(&j->done, true, memory_order_release);
    job_release(j);
    vTaskDelete(NULL);
}
static bool decode_start(const int32_t *pulses, size_t count, const board_subghz_signal_t *sig)
{
    job_cancel();
    if (!pulses || !count) {
        return false;
    }
    decode_job_t *j = heap_caps_calloc(1, sizeof(*j), MALLOC_CAP_SPIRAM);
    if (!j) {
        return false;
    }
    j->pulses = heap_caps_malloc(count * sizeof(int32_t), MALLOC_CAP_SPIRAM);
    if (!j->pulses) {
        free(j);
        return false;
    }
    memcpy(j->pulses, pulses, count * sizeof(int32_t));
    j->count = count;
    j->frequency = sig->frequency;
    j->preset = sig->preset;
    atomic_init(&j->refs, 2);
    atomic_init(&j->cancel, false);
    atomic_init(&j->done, false);
    atomic_init(&j->progress, 0);
    if (xTaskCreate(decode_worker, "subghz_decode", 8192, j, 3, NULL) != pdPASS) {
        free(j->pulses); /* no worker, so nobody else holds it */
        free(j);
        return false;
    }
    job = j;
    return true;
}
typedef enum {
    TOOL_WIZARD,
    TOOL_RAW
} tool_kind_t;
static tool_kind_t tool_kind;
static lv_obj_t *tool_root, *tool_left, *tool_right, *tool_status, *tool_aux, *tool_ring;
static lv_obj_t *trace, *graph, *axis_start, *axis_mid, *axis_end, *pan_slider, *decode_button;
static board_subghz_signal_t tool_signal;
static int32_t *tool_pulses;
static size_t tool_count, result_index;
static char tool_file[SG_FILE_NAME];
static bool tool_wake, raw_result_shown;
static int wizard_phase, wizard_preset, capture_preset;
static bool wizard_done, wizard_unknown, wizard_failed;
static uint32_t phase_started, candidate_hz;
static float candidate_floor;
static sg_detection_t detection;
static int64_t raw_total, raw_window, raw_start;
EXT_RAM_BSS_ATTR static lv_point_precise_t trace_points[TRACE_POINTS_MAX];
EXT_RAM_BSS_ATTR static board_subghz_signal_t wizard_signals[16];

static void tool_wake_set(bool want)
{
    if (tool_wake == want) {
        return;
    }
    tool_wake = want;
    if (want) {
        os_power_wake_lock();
    } else {
        os_power_wake_unlock();
    }
}
static void stop_capture(void)
{
    board_subghz_record_stop();
    board_subghz_analyse_stop();
    board_subghz_stop();
}
static void tool_cancel(lv_event_t *e)
{
    (void)e;
    os_view_pop();
}
static void take_recording(void)
{
    board_subghz_record_stop();
    size_t n = board_subghz_record_len();
    if (n && n > tool_count) {
        int32_t *p = heap_caps_malloc(RUNS_MAX * sizeof(int32_t), MALLOC_CAP_SPIRAM);
        if (p) {
            n = board_subghz_record_take(p, RUNS_MAX);
            if (n) {
                free(tool_pulses);
                tool_pulses = p;
                tool_count = n;
                capture_preset = wizard_preset;
            } else {
                free(p);
            }
        }
    }
}
static void wizard_start(void)
{
    stop_capture();
    job_cancel();
    free(tool_pulses);
    tool_pulses = NULL;
    tool_count = 0;
    memset(&tool_signal, 0, sizeof(tool_signal));
    wizard_phase = 1;
    wizard_preset = capture_preset = 0;
    wizard_done = wizard_unknown = false;
    candidate_hz = 0;
    candidate_floor = -95;
    sg_detection_begin(&detection, NULL, 0);
    phase_started = lv_tick_get();
    wizard_failed = !board_subghz_analyse_start_narrow();
    tool_wake_set(!wizard_failed);
    tool_build();
}
static void wizard_repeat(lv_event_t *e)
{
    (void)e;
    wizard_start();
}
static void wizard_save(lv_event_t *e)
{
    (void)e;
    if (wizard_remote && remote(wizard_remote)) {
        if (prepare_save(&tool_signal, tool_pulses, tool_count, NULL)) {
            save_form_for_remote(wizard_remote);
        }
    } else {
        subghz_workbench_save(&tool_signal, tool_pulses, tool_count, NULL);
    }
}
static void result_signal(board_subghz_signal_t *sig)
{
    *sig = tool_signal;
    if (tool_kind == TOOL_RAW && job && atomic_load_explicit(&job->done, memory_order_acquire) && job->ok &&
        result_index < job->found) {
        const flipper_subghz_decode_result_t *r = &job->results[result_index];
        memset(sig, 0, sizeof(*sig));
        snprintf(sig->protocol, sizeof(sig->protocol), "%s", r->decoded.protocol);
        snprintf(sig->text, sizeof(sig->text), "%s", r->decoded.text);
        snprintf(sig->sub, sizeof(sig->sub), "%s", r->decoded.sub);
        sig->frequency = tool_signal.frequency;
        sig->preset = tool_signal.preset;
        sig->rolling = r->decoded.rolling;
        sig->count = r->frames > UINT16_MAX ? UINT16_MAX : r->frames;
    }
}
static void show_result(lv_obj_t *p, const board_subghz_signal_t *sig)
{
    lv_obj_set_style_pad_row(p, 8, 0);
    lv_obj_t *h = box(p, LV_FLEX_FLOW_ROW, false);
    lv_obj_set_flex_align(h, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *protocol = label(h, sig->protocol, &aether_font_32, OS_C_WHITE);
    lv_obj_set_width(protocol, 0);
    lv_obj_set_flex_grow(protocol, 1);
    lv_label_set_long_mode(protocol, LV_LABEL_LONG_MODE_WRAP);
    label(h, W(W_RECOGNIZED), &aether_font_20, GREEN);
    const char *bit = strstr(sig->sub, "\nBit: ");
    unsigned bits = bit ? (unsigned)strtoul(bit + 6, NULL, 10) : 0;
    char value[96];
    if (bits) {
        snprintf(value, sizeof(value), W(W_CODE_BITS), W(sig->rolling ? W_ROLLING : W_FIXED), (unsigned)bits);
    } else {
        snprintf(value, sizeof(value), "%s", W(sig->rolling ? W_ROLLING : W_FIXED));
    }
    prose(p, value, &aether_font_26, OS_C_WHITE);
    radio_text(sig, value, sizeof(value));
    label(p, value, &aether_font_20, MUTED);
    const char *key = strstr(sig->sub, "\nKey: ");
    if (key) {
        char hex[17] = {0};
        size_t n = 0;
        key += 6;
        while (*key && *key != '\n' && *key != '\r' && n < 16) {
            if (*key != ' ') {
                hex[n++] = *key;
            }
            key++;
        }
        snprintf(value, sizeof(value), W(W_KEY), hex);
        prose(p, value, &aether_font_26, OS_C_WHITE);
    }
    if (sig->count) {
        snprintf(value, sizeof(value), W(W_FRAMES_N), (unsigned)sig->count);
        label(p, value, &aether_font_20, MUTED);
    }
}
static void wizard_build(void)
{
    panes(tool_root, &tool_left, &tool_right, 38);
    lv_obj_t *steps = box(tool_left, LV_FLEX_FLOW_COLUMN, true);
    lv_obj_set_style_pad_row(steps, 8, 0);
    prose(steps, W(wizard_remote ? W_ADD_BUTTON : W_DETECT), &aether_font_32, OS_C_TEXT);
    sg_remote_t *r = remote(wizard_remote);
    if (r) {
        prose(steps, r->name, &aether_font_20, MUTED);
    }
    const int titles[] = {W_STEP_NOISE, W_STEP_CHANNEL, W_STEP_PROTOCOL};
    for (int i = 0; i < 3; i++) {
        char text[96];
        snprintf(text, sizeof(text), "%d   %s", i + 1, W(titles[i]));
        prose(steps, text, &aether_font_26, i + 1 == wizard_phase ? SG_LILAC : MUTED);
    }
    lv_obj_t *content = sg_scroll(tool_right);
    lv_obj_t *actions = sg_row(tool_right, OS_ROW_MIN);
    if (wizard_failed) {
        prose(content, W(W_RADIO_ERROR), &aether_font_26, OS_C_TEXT);
        sg_grow(button(actions, W(W_REPEAT), OS_ROW_MIN, BLUE, wizard_repeat, 0));
        sg_grow(button(actions, os_word(OS_W_CANCEL), OS_ROW_MIN, OS_C_WELL, tool_cancel, 0));
    } else if (wizard_done) {
        show_result(content, &tool_signal);
        sg_grow(button(actions, W(W_REPEAT), OS_ROW_MIN, OS_C_WELL, wizard_repeat, 0));
        sg_grow(button(actions, W(W_SAVE_BUTTON), OS_ROW_MIN, BLUE, wizard_save, 0));
    } else if (wizard_unknown) {
        prose(content, W(W_NOT_RECOGNIZED), &aether_font_32, OS_C_TEXT);
        prose(content, W(W_UNKNOWN_HINT), &aether_font_20, MUTED);
        char radio[64];
        radio_text(&tool_signal, radio, sizeof(radio));
        prose(content, radio, &aether_font_20, MUTED);
        sg_grow(button(actions, W(W_REPEAT), OS_ROW_MIN, OS_C_WELL, wizard_repeat, 0));
        if (tool_count) {
            sg_grow(button(actions, W(W_SAVE_RAW), OS_ROW_MIN, BLUE, wizard_save, 0));
        }
    } else {
        if (wizard_phase == 1) {
            prose(content, W(W_DONT_PRESS), &aether_font_32, OS_C_TEXT);
            prose(content, W(W_MEASURING), &aether_font_20, MUTED);
            tool_ring = os_loading(content, OS_LOADING_MEDIUM, BLUE);
            tool_status = prose(content, "", &aether_font_26, OS_C_GOOD);
            prose(content, W(W_PRESS_LATER), &aether_font_20, MUTED);
        } else if (wizard_phase == 2) {
            int instruction;
            if (detection.phase == SG_RELEASE) {
                instruction = W_RELEASE_BUTTON;
            } else if (detection.phase == SG_PRESS_AGAIN) {
                instruction = W_PRESS_AGAIN;
            } else {
                instruction = W_HOLD_BUTTON;
            }
            prose(content, W(instruction), &aether_font_32, OS_C_TEXT);
            tool_status = prose(content, "", &aether_font_32, OS_C_TEXT);
            tool_aux = prose(content, W(W_WAIT_SIGNAL), &aether_font_20, GREEN);
            prose(content, W(detection.phase == SG_SEARCH ? W_SCAN_HINT : W_RELEASE_HINT), &aether_font_20,
                MUTED);
        } else {
            prose(content, W(W_KEEP_PRESSING), &aether_font_32, OS_C_TEXT);
            prose(content, W(W_ANALYZING), &aether_font_26, OS_C_TEXT);
            char radio[64];
            radio_text(&tool_signal, radio, sizeof(radio));
            prose(content, radio, &aether_font_20, MUTED);
            tool_status = prose(content, W(W_CHECKING_PROTOCOL), &aether_font_20, MUTED);
        }
        sg_grow(button(actions, os_word(OS_W_CANCEL), OS_ROW_MIN, OS_C_WELL, tool_cancel, 0));
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(actions); i++) {
        lv_obj_t *l = lv_obj_get_child(lv_obj_get_child(actions, i), 0);
        lv_obj_set_width(l, LV_PCT(100));
        os_label_cut(l);
    }
}
static uint8_t channel_observations(sg_observation_t *out)
{
    board_subghz_peak_t peaks[SG_DETECTION_CHANNELS];
    uint8_t n = board_subghz_analyse_peaks(peaks, SG_DETECTION_CHANNELS);
    for (uint8_t i = 0; i < n; i++) {
        out[i] = (sg_observation_t){.frequency = peaks[i].frequency,
            .samples = peaks[i].samples,
            .hits = peaks[i].hits,
            .age_ms = peaks[i].age_ms,
            .sample_age_ms = peaks[i].sample_age_ms,
            .rssi_dbm = peaks[i].rssi_dbm,
            .hit_dbm = peaks[i].hit_dbm,
            .floor_dbm = peaks[i].floor_dbm};
    }
    return n;
}
/* Phase 1: learn the noise floor before asking for a press. */
static void wizard_noise(uint32_t elapsed)
{
    float dbm = -127;
    uint32_t passes = 0;
    board_subghz_analyse_state(NULL, &dbm, NULL, NULL, &passes);
    if (tool_status) {
        char noise[64];
        snprintf(noise, sizeof(noise), W(W_NOISE_DBM), (int)dbm);
        lv_label_set_text(tool_status, noise);
    }
    if (tool_ring) {
        os_loading_set(tool_ring, elapsed < 2000 ? (int)(elapsed / 20) : 100);
    }
    if (elapsed >= 2000 && passes >= 2 && board_subghz_analyse_begin_search()) {
        sg_observation_t obs[SG_DETECTION_CHANNELS];
        uint8_t n = channel_observations(obs);
        sg_detection_begin(&detection, obs, n);
        wizard_phase = 2;
        phase_started = lv_tick_get();
        tool_build();
    }
    if (elapsed > 15000 && !passes) {
        wizard_failed = true;
        stop_capture();
        tool_wake_set(false);
        tool_build();
    }
}

/* Phase 2: find the channel the remote transmits on. */
static void wizard_search(uint32_t elapsed)
{
    sg_observation_t obs[SG_DETECTION_CHANNELS];
    uint8_t n = channel_observations(obs);
    sg_detection_phase_t previous = detection.phase;
    sg_detection_update(&detection, obs, n, lv_tick_get());
    if (previous != detection.phase) {
        tool_build();
    }
    candidate_hz = detection.frequency;
    candidate_floor = detection.floor_dbm;
    if (candidate_hz) {
        if (tool_status) {
            char f[64];
            os_fmt_mhz(f, sizeof(f), candidate_hz, 2, 3);
            lv_label_set_text(tool_status, f);
        }
        if (tool_aux) {
            char s[64];
            snprintf(s, sizeof(s), W(W_CANDIDATE_DBM), (int)detection.hit_dbm);
            lv_label_set_text(tool_aux, s);
        }
        if (detection.phase == SG_CHANNEL_READY) {
            board_subghz_analyse_stop();
            wizard_phase = 3;
            wizard_preset = 0;
            tool_signal.frequency = candidate_hz;
            tool_signal.preset = 0;
            wizard_failed = !board_subghz_start(candidate_hz, 0);
            if (!wizard_failed) {
                board_subghz_record_start_with_floor(candidate_floor);
            } else {
                tool_wake_set(false);
            }
            phase_started = lv_tick_get();
            tool_build();
        }
    }
    if (elapsed > 15000 && elapsed < 15400) {
        tool_build();
    }
}

/* Phase 3: on that channel, try each modulation preset until a signal decodes. */
static void wizard_capture(uint32_t elapsed)
{
    uint8_t n = board_subghz_signals(wizard_signals, 16);
    int best = -1;
    for (uint8_t i = 0; i < n; i++) {
        if (wizard_signals[i].count >= 2 &&
            (best < 0 || wizard_signals[i].count > wizard_signals[best].count)) {
            best = i;
        }
    }
    if (best >= 0) {
        tool_signal = wizard_signals[best];
        take_recording();
        stop_capture();
        if (!tool_pulses) {
            tool_pulses = heap_caps_malloc(RUNS_MAX * sizeof(int32_t), MALLOC_CAP_SPIRAM);
        }
        if (tool_pulses) {
            size_t count = board_subghz_encode(&tool_signal, tool_pulses, RUNS_MAX);
            if (count) {
                tool_count = count;
            }
        }
        wizard_done = true;
        tool_wake_set(false);
        tool_build();
        return;
    }
    if (elapsed >= 3000) {
        take_recording();
        board_subghz_stop();
        wizard_preset++;
        if (wizard_preset < 4) {
            tool_signal.preset = wizard_preset;
            wizard_failed = !board_subghz_start(candidate_hz, wizard_preset);
            if (!wizard_failed) {
                board_subghz_record_start_with_floor(candidate_floor);
            } else {
                tool_wake_set(false);
            }
            phase_started = lv_tick_get();
            tool_build();
        } else {
            tool_signal.preset = capture_preset;
            wizard_unknown = true;
            tool_wake_set(false);
            tool_build();
        }
    }
}

static void wizard_poll(void)
{
    if (wizard_done || wizard_unknown || wizard_failed) {
        return;
    }
    uint32_t elapsed = lv_tick_get() - phase_started;
    if (wizard_phase == 1) {
        wizard_noise(elapsed);
    } else if (wizard_phase == 2) {
        wizard_search(elapsed);
    } else {
        wizard_capture(elapsed);
    }
}

/* Plot actual run durations against time. At broad scales runs that land on
 * one display pixel are coalesced; zooming exposes their individual edges. */
static void raw_draw(void)
{
    if (!graph || !trace || !tool_pulses || raw_window <= 0) {
        return;
    }
    int w = lv_obj_get_content_width(graph);
    int h = lv_obj_get_content_height(graph);
    if (w < 2 || h < 2) {
        return;
    }
    int64_t at = 0;
    int64_t end = raw_start + raw_window;
    size_t points = 0;
    int last_x = -1;
    for (size_t i = 0; i < tool_count && at < end; i++) {
        int64_t duration = tool_pulses[i] < 0 ? -(int64_t)tool_pulses[i] : tool_pulses[i];
        int64_t next = at + duration;
        if (next > raw_start) {
            int64_t a = at > raw_start ? at : raw_start;
            int64_t b = next < end ? next : end;
            int x = (int)((a - raw_start) * (w - 1) / raw_window);
            int x2 = (int)((b - raw_start) * (w - 1) / raw_window);
            int y = tool_pulses[i] > 0 ? 16 : h - 16;
            if (x2 > last_x && points + 2 <= TRACE_POINTS_MAX) {
                trace_points[points++] = (lv_point_precise_t){x, y};
                trace_points[points++] = (lv_point_precise_t){x2, y};
                last_x = x2;
            }
        }
        at = next;
    }
    if (points) {
        lv_line_set_points(trace, trace_points, points);
    }
    lv_obj_invalidate(trace);
    char t[32];
    if (axis_start) {
        snprintf(t, sizeof(t), "%llu.%02llu ms", (unsigned long long)(raw_start / 1000),
            (unsigned long long)(raw_start % 1000 / 10));
        lv_label_set_text(axis_start, t);
    }
    if (axis_mid) {
        int64_t v = raw_start + raw_window / 2;
        snprintf(t, sizeof(t), "%llu.%02llu ms", (unsigned long long)(v / 1000),
            (unsigned long long)(v % 1000 / 10));
        lv_label_set_text(axis_mid, t);
    }
    if (axis_end) {
        int64_t v = raw_start + raw_window;
        snprintf(t, sizeof(t), "%llu.%02llu ms", (unsigned long long)(v / 1000),
            (unsigned long long)(v % 1000 / 10));
        lv_label_set_text(axis_end, t);
    }
}
static void raw_resized(lv_event_t *e)
{
    (void)e;
    raw_draw();
}
static void pan_changed(lv_event_t *e)
{
    raw_start = (raw_total - raw_window) * lv_slider_get_value(lv_event_get_target(e)) / 1000;
    raw_draw();
}
static void zoom_changed(lv_event_t *e)
{
    bool in = (uintptr_t)lv_event_get_user_data(e) != 0;
    int64_t next = in ? raw_window / 2 : raw_window * 2;
    if (next < 500) {
        next = 500;
    }
    if (next > raw_total) {
        next = raw_total;
    }
    raw_window = next;
    if (raw_start + next > raw_total) {
        raw_start = raw_total - next;
    }
    if (pan_slider) {
        lv_slider_set_value(pan_slider,
            raw_total > raw_window ? raw_start * 1000 / (raw_total - raw_window) : 0, LV_ANIM_OFF);
    }
    raw_draw();
}
static void raw_decode(lv_event_t *e)
{
    (void)e;
    raw_result_shown = false;
    result_index = 0;
    if (!decode_start(tool_pulses, tool_count, &tool_signal)) {
        notice(os_word(OS_W_NO_MEMORY));
        return;
    }
    tool_wake_set(true);
    tool_build();
}
static void raw_save(lv_event_t *e)
{
    board_subghz_signal_t sig;
    result_signal(&sig);
    bool decoded = job && atomic_load_explicit(&job->done, memory_order_acquire) && job->ok && job->found;
    subghz_workbench_save(&sig, tool_pulses, tool_count, decoded ? NULL : tool_file);
}
static void choose_result(lv_event_t *e)
{
    result_index = (uintptr_t)lv_event_get_user_data(e);
    close_modal(e);
    tool_build();
}
static void results_open(lv_event_t *e)
{
    if (!job || !atomic_load_explicit(&job->done, memory_order_acquire)) {
        return;
    }
    lv_obj_t *m = os_modal_open(OS_MODAL_CENTRE);
    label(m, W(W_RESULTS), &aether_font_32, OS_C_WHITE);
    for (size_t i = 0; i < job->found; i++) {
        const flipper_subghz_decode_result_t *r = &job->results[i];
        char title[96];
        snprintf(title, sizeof(title), "%s · %u", r->decoded.protocol, (unsigned)r->frames);
        full_button(m, title, i == result_index ? BLUE : OS_C_WELL, choose_result, i);
        prose(m, r->decoded.text, &aether_font_20, MUTED);
    }
    if (job->found == RESULTS_MAX) {
        prose(m, W(W_RESULT_LIMIT), &aether_font_20, MUTED);
    }
    full_button(m, os_word(OS_W_CLOSE), OS_C_WELL, close_modal, 0);
}
static void raw_keep(lv_event_t *e)
{
    (void)e;
    subghz_workbench_save(&tool_signal, tool_pulses, tool_count, tool_file[0] ? tool_file : NULL);
}
static void raw_build(void)
{
    panes(tool_root, &tool_left, &tool_right, 56);
    char radio[64];
    radio_text(&tool_signal, radio, sizeof(radio));
    sg_heading(tool_left, W(W_RAW_LAB), tool_file[0] ? tool_file : radio);
    graph = box(tool_left, LV_FLEX_FLOW_COLUMN, true);
    lv_obj_set_height(graph, 0);
    lv_obj_set_flex_grow(graph, 1);
    lv_obj_set_style_pad_all(graph, 16, 0);
    if (!wide()) {
        lv_obj_set_height(graph, 184);
        lv_obj_set_flex_grow(graph, 0);
    }
    trace = lv_line_create(graph);
    lv_obj_set_size(trace, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_line_width(trace, 2, 0);
    lv_obj_set_style_line_color(trace, lv_color_hex(SG_LILAC), 0);
    lv_obj_add_event_cb(graph, raw_resized, LV_EVENT_SIZE_CHANGED, NULL);
    lv_obj_t *axis = box(tool_left, LV_FLEX_FLOW_ROW, false);
    lv_obj_set_flex_align(axis, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    axis_start = label(axis, "", &aether_font_20, MUTED);
    axis_mid = NULL;
    axis_end = label(axis, "", &aether_font_20, MUTED);
    lv_obj_t *controls = sg_row(tool_left, 96);
    lv_obj_set_style_pad_column(controls, 32, 0);
    lv_obj_t *minus = button(controls, W(W_ZOOM_OUT), OS_CHIP_H, OS_C_CARD, zoom_changed, 0);
    lv_obj_set_width(minus, 128);
    lv_obj_t *pan = box(controls, LV_FLEX_FLOW_COLUMN, false);
    sg_grow(pan);
    lv_obj_set_height(pan, 64);
    lv_obj_set_style_pad_hor(pan, 16, 0);
    lv_obj_set_flex_align(pan, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    pan_slider = lv_slider_create(pan);
    lv_obj_set_size(pan_slider, LV_PCT(100), 12);
    lv_slider_set_range(pan_slider, 0, 1000);
    lv_obj_set_ext_click_area(pan_slider, 38);
    lv_slider_set_value(
        pan_slider, raw_total > raw_window ? raw_start * 1000 / (raw_total - raw_window) : 0, LV_ANIM_OFF);
    lv_obj_add_event_cb(pan_slider, pan_changed, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_t *plus = button(controls, W(W_ZOOM_IN), OS_CHIP_H, OS_C_CARD, zoom_changed, 1);
    lv_obj_set_width(plus, 128);
    lv_obj_t *content = sg_scroll(tool_right);
    bool busy = job && !atomic_load_explicit(&job->done, memory_order_acquire);
    bool decoded = job && !busy && job->ok && job->found;
    if (busy) {
        prose(content, W(W_ANALYZING), &aether_font_32, OS_C_TEXT);
        tool_ring = os_loading(content, OS_LOADING_MEDIUM, BLUE);
    } else if (decoded) {
        board_subghz_signal_t sig;
        result_signal(&sig);
        show_result(content, &sig);
    } else {
        sg_heading(
            content, job ? W(job->ok ? W_NOT_RECOGNIZED : W_DECODE_ERROR) : W(W_RAW_CAPTURE), W(W_RAW_HINT));
    }
    tool_status = prose(content, "", &aether_font_20, OS_C_GOOD);
    if (tool_count == RUNS_MAX) {
        prose(content, W(W_CAPTURE_LIMIT), &aether_font_20, MUTED);
    }
    lv_obj_t *row = sg_row(tool_right, OS_ROW_MIN);
    decode_button = button(
        row, W(decoded ? W_SAVE_REMOTE : W_DECODE), OS_ROW_MIN, BLUE, decoded ? raw_save : raw_decode, 0);
    sg_grow(decode_button);
    if (busy) {
        lv_obj_add_state(decode_button, LV_STATE_DISABLED);
    }
    sg_grow(button(row, W(decoded && job->found > 1 ? W_RESULTS : W_SAVE_RAW), OS_ROW_MIN, OS_C_WELL,
        decoded && job->found > 1 ? results_open : raw_keep, 0));

    for (uint32_t i = 0; i < lv_obj_get_child_count(row); i++) {
        lv_obj_t *l = lv_obj_get_child(lv_obj_get_child(row, i), 0);
        lv_obj_set_width(l, LV_PCT(100));
        os_label_cut(l);
    }
}
static void tool_build(void)
{
    if (!tool_root) {
        return;
    }
    trace = graph = axis_start = axis_mid = axis_end = pan_slider = decode_button = NULL;
    tool_status = tool_aux = tool_ring = NULL;
    lv_obj_clean(tool_root);
    root_style(tool_root);
    if (port.chrome) {
        port.chrome(tool_root, tool_kind == TOOL_WIZARD ? SG_CAPTURE : SG_FILES);
    }
    if (tool_kind == TOOL_WIZARD) {
        wizard_build();
    } else {
        raw_build();
    }
    lv_obj_update_layout(tool_root);
    if (tool_kind == TOOL_RAW) {
        raw_draw();
    }
}
static void tool_create(lv_obj_t *root)
{
    tool_root = root;
    tool_wide = wide();
    timer_start();
    if (tool_kind == TOOL_WIZARD) {
        wizard_start();
    } else {
        tool_build();
    }
}
static void tool_destroy(void)
{
    os_input_hide();
    os_modal_close();
    if (tool_kind == TOOL_WIZARD) {
        stop_capture();
    }
    tool_wake_set(false);
    job_cancel();
    free(tool_pulses);
    tool_pulses = NULL;
    tool_count = 0;
    tool_root = tool_left = tool_right = tool_status = tool_aux = tool_ring = NULL;
    trace = graph = pan_slider = NULL;
    if (lib_root) {
        library_build();
    }
}
static const os_view_t TOOL_VIEW = {.on_create = tool_create, .on_destroy = tool_destroy};
static void wizard_open(lv_event_t *e)
{
    (void)e;
    subghz_workbench_detect(0);
}
void subghz_workbench_detect(uint32_t remote_id)
{
    if (!ensure_library()) {
        notice(W(W_INDEX_ERROR));
        return;
    }
    wizard_remote = remote_id;
    port.pause();
    tool_kind = TOOL_WIZARD;
    tool_file[0] = 0;
    os_view_push(&TOOL_VIEW);
}
void subghz_workbench_raw_open(
    const board_subghz_signal_t *sig, const int32_t *pulses, size_t count, const char *name)
{
    if (!pulses || !count) {
        notice(W(W_FILE_ERROR));
        return;
    }
    int32_t *p = heap_caps_malloc(count * sizeof(int32_t), MALLOC_CAP_SPIRAM);
    if (!p) {
        notice(os_word(OS_W_NO_MEMORY));
        return;
    }
    memcpy(p, pulses, count * sizeof(int32_t));
    port.pause();
    tool_kind = TOOL_RAW;
    tool_signal = *sig;
    tool_pulses = p;
    tool_count = count;
    snprintf(tool_file, sizeof(tool_file), "%s", name ? name : "");
    raw_total = 0;
    for (size_t i = 0; i < count; i++) {
        raw_total += p[i] < 0 ? -(int64_t)p[i] : p[i];
    }
    raw_window = raw_total < 50000 ? raw_total : 50000;
    raw_start = 0;
    raw_result_shown = false;
    result_index = 0;
    os_view_push(&TOOL_VIEW);
}
static void workbench_tick(lv_timer_t *t)
{
    (void)t;
    if (send_status_until && (int32_t)(lv_tick_get() - send_status_until) >= 0) {
        send_status_until = 0;
        send_status_restore();
    }
    if (lib_root && library_wide != wide()) {
        library_wide = wide();
        library_build();
    }
    if (tool_root && tool_wide != wide()) {
        tool_wide = wide();
        tool_build();
    }
    if (!tool_root) {
        return;
    }
    if (tool_kind == TOOL_WIZARD) {
        wizard_poll();
    } else if (job) {
        if (atomic_load_explicit(&job->done, memory_order_acquire)) {
            if (!raw_result_shown) {
                raw_result_shown = true;
                tool_wake_set(false);
                tool_build();
            }
        } else if (tool_ring) {
            os_loading_set(tool_ring, (int)(atomic_load(&job->progress) * 100 / job->count));
        }
    }
}
void subghz_workbench_cleanup(void)
{
    if (workbench_timer) {
        lv_timer_delete(workbench_timer);
        workbench_timer = NULL;
    }
    tool_wake_set(false);
    job_cancel();
    pending_free();
    free(library);
    library = NULL;
    library_ready = false;
    filter[0] = 0;
    selected_remote = 0;
    remote_detail = favorites_only = false;
    send_status_until = 0;
    subghz_workbench_library_unmount();
    choice_signal = NULL;
    choice_pulses = NULL;
    choice_count = 0;
}
