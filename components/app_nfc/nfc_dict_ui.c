#include "nfc_dict_ui.h"
#include "flipper_nfc_dictionary.h"
#include "nfc_ui.h"
#include "os_confirm.h"
#include "os_i18n.h"
#include "os_input.h"
#include "os_list.h"
#include "os_modal.h"
#include "os_palette.h"
#include "os_words.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app_nfc_i18n_T.inc"

static const nfc_dictionary_t families[] = {NFC_DICTIONARY_CLASSIC, NFC_DICTIONARY_ULTRALIGHT_C};
static lv_obj_t *s_left, *s_right, *s_list, *s_dialog, *s_field, *s_message, *s_secret;
static unsigned s_family;
static bool s_system, s_wide, s_loaded, s_revealed;
static size_t s_count, s_personal[2];
static bool s_personal_ok[2];
static uint8_t *s_keys;
static uint8_t s_selected[16];

static const char *t(int id)
{
    if (id >= OS_W_FIRST) {
        return os_word(id);
    }
    const char *translated = T_STR[os_i18n_lang()][id];
    return translated ? translated : T_STR[OS_LANG_EN][id];
}

static nfc_dictionary_t kind(void)
{
    return families[s_family];
}
static const char *family_name(unsigned family)
{
    return family ? "MIFARE Ultralight C" : "MIFARE Classic";
}

static void release_keys(void)
{
    if (s_keys) {
        memset(s_keys, 0, s_count * kind());
        free(s_keys);
    }
    s_keys = NULL;
    s_count = 0;
}

static void load_keys(void)
{
    release_keys();
    for (unsigned i = 0; i < 2; i++) {
        s_personal_ok[i] = flipper_nfc_dictionary_snapshot(families[i], false, 0, NULL, &s_personal[i]);
    }
    s_loaded = flipper_nfc_dictionary_snapshot(kind(), s_system, 0, &s_keys, &s_count);
}

static void draw(void);

static void dialog_deleted(lv_event_t *event)
{
    (void)event;
    s_dialog = s_field = s_message = s_secret = NULL;
    s_revealed = false;
    memset(s_selected, 0, sizeof s_selected);
}

static void close_dialog(lv_event_t *event)
{
    (void)event;
    if (s_field) {
        lv_textarea_set_text(s_field, "");
        os_input_hide();
    }
    os_modal_close();
}

static lv_obj_t *open_dialog(int title)
{
    s_dialog = os_modal_open(OS_MODAL_CENTRE);
    lv_obj_add_event_cb(s_dialog, dialog_deleted, LV_EVENT_DELETE, NULL);
    lv_obj_set_style_pad_row(s_dialog, 16, 0);
    nf_text(s_dialog, t(title), &aether_font_32, OS_C_TEXT);
    return s_dialog;
}

static void dialog_actions(lv_event_cb_t commit, int action, bool destructive)
{
    lv_obj_t *actions = nf_box(s_dialog, true, false);
    lv_obj_t *cancel = nf_button(actions, os_word(OS_W_CANCEL), close_dialog, OS_C_WELL, NULL);
    lv_obj_t *primary = nf_button(actions, t(action), commit, destructive ? OS_C_WELL : NF_ACCENT, NULL);
    if (destructive) {
        lv_obj_set_style_text_color(lv_obj_get_child(primary, 0), lv_color_hex(OS_C_WARN), 0);
    }
    nf_grow(cancel);
    nf_grow(primary);
    if (s_wide) {
        lv_obj_set_height(cancel, OS_TOUCH_FLOOR);
        lv_obj_set_height(primary, OS_TOUCH_FLOOR);
    }
}

static void show_error(int message)
{
    lv_label_set_text(s_message, t(message));
    lv_obj_set_hidden(s_message, false);
}

static void save_key(lv_event_t *event)
{
    (void)event;
    uint8_t key[16];
    if (!flipper_nfc_dictionary_parse(kind(), lv_textarea_get_text(s_field), key)) {
        show_error(kind() == NFC_DICTIONARY_CLASSIC ? T_DICT_HEX_6 : T_DICT_HEX_16);
        return;
    }
    nfc_dictionary_result_t result = flipper_nfc_dictionary_update(kind(), key, true);
    memset(key, 0, sizeof key);
    if (result != NFC_DICTIONARY_OK) {
        int error_id;
        if (result == NFC_DICTIONARY_DUPLICATE) {
            error_id = T_DICT_DUPLICATE;
        } else if (result == NFC_DICTIONARY_LIMIT) {
            error_id = T_DICT_LIMIT;
        } else {
            error_id = T_SAVE_ERR;
        }
        show_error(error_id);
        return;
    }
    close_dialog(NULL);
    load_keys();
    draw();
}

static void add_key(lv_event_t *event)
{
    (void)event;
    lv_obj_t *modal = open_dialog(T_DICT_ADD);
    if (s_wide) {
        char title[128];
        snprintf(title, sizeof title, "%s · %s", t(T_DICT_ADD), family_name(s_family));
        lv_obj_t *label = lv_obj_get_child(modal, 0);
        lv_label_set_text(label, title);
        lv_obj_set_style_text_font(label, &aether_font_26, 0);
        lv_obj_set_style_pad_all(modal, 16, 0);
        lv_obj_set_style_pad_row(modal, 8, 0);
    } else {
        nf_text(modal, family_name(s_family), &aether_font_20, OS_C_DIM);
    }
    s_field = lv_textarea_create(modal);
    lv_textarea_set_one_line(s_field, true);
    lv_textarea_set_password_mode(s_field, true);
    lv_textarea_set_password_show_time(s_field, 0);
    lv_textarea_set_max_length(s_field, 3 * kind() - 1);
    lv_textarea_set_accepted_chars(s_field, "0123456789ABCDEFabcdef ");
    lv_textarea_set_placeholder_text(
        s_field, t(kind() == NFC_DICTIONARY_CLASSIC ? T_DICT_HEX_6 : T_DICT_HEX_16));
    lv_obj_set_size(s_field, LV_PCT(100), s_wide ? OS_TOUCH_FLOOR : OS_ROW_MIN);
    lv_obj_set_style_text_font(s_field, &aether_font_26, 0);
    os_input_bind(s_field);
    os_input_set_autocap(s_field, false);
    lv_obj_add_event_cb(s_field, save_key, LV_EVENT_READY, NULL);
    s_message = nf_text(modal, "", &aether_font_20, OS_C_WARN);
    lv_obj_set_hidden(s_message, true);
    dialog_actions(save_key, OS_W_SAVE, false);
}

static void masked(char out[40], const uint8_t *key)
{
    snprintf(out, 40, "•••• •••• %02X%02X", key[kind() - 2], key[kind() - 1]);
}

static void reveal_key(lv_event_t *event)
{
    s_revealed = !s_revealed;
    char value[48];
    if (s_revealed) {
        size_t at = 0;
        for (unsigned i = 0; i < (unsigned)kind(); i++) {
            const char *separator;
            if (i == 8) {
                separator = "\n";
            } else if (i && !(i % 2)) {
                separator = " ";
            } else {
                separator = "";
            }
            at += (size_t)snprintf(value + at, sizeof value - at, "%s%02X", separator, s_selected[i]);
        }
    } else {
        masked(value, s_selected);
    }
    lv_label_set_text(s_secret, value);
    lv_label_set_text(
        lv_obj_get_child(lv_event_get_current_target(event), 0), t(s_revealed ? T_DICT_HIDE : T_DICT_SHOW));
    memset(value, 0, sizeof value);
}

static void delete_yes(void *arg)
{
    const bool ok = flipper_nfc_dictionary_update(kind(), arg, false) == NFC_DICTIONARY_OK;
    memset(arg, 0, sizeof s_selected);
    if (!ok) {
        os_confirm_failed(t(T_DELETE_ERR), NULL);
        return;
    }
    load_keys();
    draw();
}

static void confirm_delete(lv_event_t *event)
{
    (void)event;
    /* A copy: closing the key's dialog wipes the selected one. */
    static uint8_t key[sizeof s_selected];
    char shown[40];
    memcpy(key, s_selected, sizeof key);
    masked(shown, key);
    os_confirm(&(os_confirm_t){.question = t(T_DICT_DELETE), .name = shown, .yes = delete_yes, .arg = key});
}

static void view_key(lv_event_t *event)
{
    if (os_list_click_blocked(s_list, event)) {
        return;
    }
    size_t index = (uintptr_t)lv_event_get_user_data(event);
    if (index >= s_count) {
        return;
    }
    lv_obj_t *modal = open_dialog(T_DICT_KEY);
    memcpy(s_selected, s_keys + index * kind(), kind());
    nf_text(modal, family_name(s_family), &aether_font_20, OS_C_DIM);
    char preview[40];
    masked(preview, s_selected);
    s_secret = nf_text(modal, preview, &aether_font_26, OS_C_TEXT);
    nf_button(modal, t(T_DICT_SHOW), reveal_key, OS_C_WELL, NULL);
    lv_obj_t *actions = nf_box(modal, true, false);
    nf_grow(nf_button(actions, os_word(OS_W_DONE), close_dialog, OS_C_WELL, NULL));
    if (!s_system) {
        nf_grow(nf_button(actions, os_word(OS_W_DELETE), confirm_delete, OS_C_WELL, NULL));
    }
}

static void key_row(lv_obj_t *parent, int index, void *context)
{
    (void)context;
    char label[128];
    char preview[40];
    masked(preview, s_keys + (size_t)index * kind());
    snprintf(label, sizeof label, "%s %d\n%s", t(T_DICT_KEY), index + 1, preview);
    lv_obj_t *item = nf_button(parent, label, view_key, OS_C_CARD, (void *)(uintptr_t)index);
    lv_obj_set_style_text_align(lv_obj_get_child(item, 0), LV_TEXT_ALIGN_LEFT, 0);
}

static void select_family(lv_event_t *event)
{
    unsigned family = (uintptr_t)lv_event_get_user_data(event);
    if (s_family == family) {
        return;
    }
    release_keys();
    s_family = family;
    load_keys();
    draw();
}

static void select_source(lv_event_t *event)
{
    bool system = (uintptr_t)lv_event_get_user_data(event) != 0;
    if (s_system == system) {
        return;
    }
    s_system = system;
    load_keys();
    draw();
}

static void draw(void)
{
    lv_obj_clean(s_left);
    lv_obj_clean(s_right);
    s_list = NULL;
    nf_text(s_left, t(T_DICT), &aether_font_32, OS_C_TEXT);
    lv_obj_t *family_panel = nf_box(s_left, !s_wide, false);
    for (unsigned i = 0; i < 2; i++) {
        char label[128];
        if (s_personal_ok[i]) {
            char count[40];
            char bytes[32];
            snprintf(count, sizeof count, t(s_personal[i] == 1 ? T_DICT_PERSONAL_ONE : T_DICT_PERSONAL_COUNT),
                (unsigned)s_personal[i]);
            snprintf(bytes, sizeof bytes, t(T_BYTES), (int)families[i]);
            snprintf(label, sizeof label, "%s\n%s · %s", family_name(i), bytes, count);
        } else {
            snprintf(label, sizeof label, "%s", family_name(i));
        }
        lv_obj_t *item = nf_button(
            family_panel, label, select_family, i == s_family ? NF_TINT : OS_C_WELL, (void *)(uintptr_t)i);
        if (!s_wide) {
            nf_grow(item);
            lv_obj_set_style_pad_hor(item, 8, 0);
            lv_obj_set_style_text_font(lv_obj_get_child(item, 0), &aether_font_20, 0);
        }
    }
    lv_obj_t *sources = nf_box(s_right, true, false);
    nf_grow(nf_button(sources, t(T_DICT_PERSONAL), select_source, s_system ? OS_C_WELL : NF_TINT, NULL));
    nf_grow(nf_button(sources, t(T_DICT_SYSTEM), select_source, s_system ? NF_TINT : OS_C_WELL, (void *)1));
    if (s_wide && s_loaded && !s_system) {
        nf_grow(nf_button(sources, t(T_DICT_ADD), add_key, NF_ACCENT, NULL));
    }
    for (unsigned i = 0; i < lv_obj_get_child_count(sources); i++) {
        lv_obj_t *item = lv_obj_get_child(sources, i);
        lv_obj_set_style_pad_hor(item, 8, 0);
        if (s_wide) {
            lv_obj_set_style_text_font(lv_obj_get_child(item, 0), &aether_font_20, 0);
        }
    }
    if (!s_loaded) {
        nf_text(s_right, t(T_DICT_READ_ERR), &aether_font_20, OS_C_WARN);
        return;
    }
    if (s_system) {
        char note[128];
        snprintf(note, sizeof note, "%s · %u", t(T_DICT_READ_ONLY), (unsigned)s_count);
        nf_text(s_right, note, &aether_font_20, OS_C_DIM);
    } else if (!s_wide) {
        nf_button(s_right, t(T_DICT_ADD), add_key, NF_ACCENT, NULL);
    }
    if (!s_count) {
        nf_text(s_right, t(T_DICT_EMPTY), &aether_font_20, OS_C_DIM);
        return;
    }
    s_list = os_list_create(s_right);
    os_list_set_virtual(s_list, OS_ROW_MIN);
    os_list_set(s_list, (int)s_count, key_row, NULL);
}

void nfc_dict_ui_open(void)
{
    s_family = 0;
    s_system = false;
    load_keys();
}

void nfc_dict_ui_render(lv_obj_t *left, lv_obj_t *right, bool wide)
{
    s_left = left;
    s_right = right;
    s_wide = wide;
    lv_obj_set_scrollable(s_right, false);
    draw();
}

void nfc_dict_ui_close(void)
{
    if (s_dialog) {
        close_dialog(NULL);
    }
    release_keys();
    s_left = s_right = s_list = NULL;
}
