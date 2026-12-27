#include "os_ctrl.h"
#include "../components/app_nfc/nfc_file.h"
#include "../components/app_nfc/nfc_shadow.h"
/* Adaptive NFC UI: exercise real label taps and independent file checks. */
static const char *nfc_word(const char *english)
{
#include "app_nfc_i18n_T.inc"
    for (int i = 0; i < T_COUNT; i++) {
        if (!strcmp(T_STR[OS_LANG_EN][i], english)) {
            return T_STR[os_i18n_lang()][i];
        }
    }
    return english;
}
static bool nfc_says(const char *english)
{
    return says(nfc_word(english));
}
static bool nfc_has_magic_label(lv_obj_t *o)
{
    if (lv_obj_check_type(o, &lv_label_class) && !strncmp(lv_label_get_text(o), "Magic:", 6)) {
        return true;
    }
    for (unsigned i = 0; i < lv_obj_get_child_count(o); i++) {
        if (nfc_has_magic_label(lv_obj_get_child(o, i))) {
            return true;
        }
    }
    return false;
}
static bool nfc_calculating(void)
{
    char prefix[128];
    snprintf(prefix, sizeof prefix, "%s", nfc_word("Calculating a key… %d%%"));
    char *percent = strchr(prefix, '%');
    if (percent) {
        *percent = 0;
    }
    return says(prefix);
}

static bool nfc_visible_bounds(lv_obj_t *o, lv_area_t *area)
{
    lv_obj_get_coords(o, area);
    for (lv_obj_t *p = lv_obj_get_parent(o); p; p = lv_obj_get_parent(p)) {
        lv_area_t bounds;
        lv_obj_get_coords(p, &bounds);
        if (area->x1 < bounds.x1) {
            area->x1 = bounds.x1;
        }
        if (area->x2 > bounds.x2) {
            area->x2 = bounds.x2;
        }
        if (area->y1 < bounds.y1) {
            area->y1 = bounds.y1;
        }
        if (area->y2 > bounds.y2) {
            area->y2 = bounds.y2;
        }
    }
    return area->x2 > area->x1 && area->y2 > area->y1;
}
static bool nfc_fully_visible(lv_obj_t *o)
{
    if (!o) {
        return false;
    }
    lv_area_t full, visible;
    lv_obj_get_coords(o, &full);
    return nfc_visible_bounds(o, &visible) && full.x1 == visible.x1 && full.x2 == visible.x2 &&
           full.y1 == visible.y1 && full.y2 == visible.y2;
}
static lv_obj_t *nfc_button_label(lv_obj_t *o, const char *text)
{
    if (lv_obj_check_type(o, &lv_label_class) && !strcmp(lv_label_get_text(o), text)) {
        for (lv_obj_t *p = lv_obj_get_parent(o); p; p = lv_obj_get_parent(p)) {
            if (lv_obj_check_type(p, &lv_button_class)) {
                return o;
            }
        }
    }
    for (unsigned i = 0; i < lv_obj_get_child_count(o); i++) {
        lv_obj_t *label = nfc_button_label(lv_obj_get_child(o, i), text);
        if (label) {
            return label;
        }
    }
    return NULL;
}
static bool nfc_tap_visible(const char *text)
{
    /* A state timer can create the control before the next display refresh. */
    lv_obj_update_layout(lv_screen_active());
    lv_obj_t *label = nfc_button_label(lv_screen_active(), nfc_word(text));
    lv_obj_t *button = label ? lv_obj_get_parent(label) : NULL;
    if (!nfc_fully_visible(button)) {
        return false;
    }
    lv_area_t area;
    lv_obj_get_coords(label, &area);
    tap((area.x1 + area.x2) / 2, (area.y1 + area.y2) / 2, 40);
    return true;
}
static bool nfc_sync_tap(lv_obj_t *root, const char *text)
{
    lv_obj_t *label = nfc_button_label(root, nfc_word(text));
    if (!label) {
        return false;
    }
    lv_obj_scroll_to_view_recursive(lv_obj_get_parent(label), LV_ANIM_OFF);
    settle(30);
    if (!nfc_fully_visible(label)) {
        return false;
    }
    lv_area_t area;
    lv_obj_get_coords(label, &area);
    tap((area.x1 + area.x2) / 2, (area.y1 + area.y2) / 2, 40);
    return true;
}
static bool nfc_control_visible(const char *text)
{
    lv_obj_t *label = nfc_button_label(lv_screen_active(), nfc_word(text));
    return label && nfc_fully_visible(lv_obj_get_parent(label));
}
static bool nfc_pick_read_type(const char *current, const char *next, const char *confirmation)
{
    char label[96];
    snprintf(label, sizeof label, "%s\n%s", nfc_word("Reading type"), nfc_word(current));
    return nfc_sync_tap(lv_screen_active(), label) && nfc_sync_tap(lv_layer_top(), next) &&
           (!confirmation || nfc_sync_tap(lv_layer_top(), confirmation));
}
static lv_obj_t *nfc_memory_scroll(lv_obj_t *o, const char *prefix)
{
    if (lv_obj_check_type(o, &lv_label_class) && !strncmp(lv_label_get_text(o), prefix, strlen(prefix))) {
        for (lv_obj_t *p = lv_obj_get_parent(o); p; p = lv_obj_get_parent(p)) {
            if (lv_obj_is_scrollable(p)) {
                return p;
            }
        }
    }
    for (unsigned i = 0; i < lv_obj_get_child_count(o); i++) {
        lv_obj_t *list = nfc_memory_scroll(lv_obj_get_child(o, i), prefix);
        if (list) {
            return list;
        }
    }
    return NULL;
}
static bool nfc_drag_scroll(lv_obj_t *o, bool horizontal)
{
    lv_area_t area;
    if (!nfc_visible_bounds(o, &area)) {
        return false;
    }
    int size = horizontal ? area.x2 - area.x1 : area.y2 - area.y1;
    int distance = size - 32;
    if (distance > 120) {
        distance = 120;
    }
    if (distance < 20) {
        return false;
    }
    int x = horizontal ? area.x2 - 16 : (area.x1 + area.x2) / 2;
    int y = horizontal ? (area.y1 + area.y2) / 2 : area.y2 - 16;
    int before = horizontal ? lv_obj_get_scroll_x(o) : lv_obj_get_scroll_y(o);
    os_ui_sim_touch(x, y, true);
    settle(12);
    for (int i = 1; i <= 12; i++) {
        os_ui_sim_touch(
            x - (horizontal ? distance * i / 12 : 0), y - (horizontal ? 0 : distance * i / 12), true);
        settle(5);
    }
    os_ui_sim_touch(x - (horizontal ? distance : 0), y - (horizontal ? 0 : distance), false);
    settle(40);
    return (horizontal ? lv_obj_get_scroll_x(o) : lv_obj_get_scroll_y(o)) > before;
}
/* Only overflow needs a gesture; an empty viewport need not move. */
static void nfc_check_scrolls(lv_obj_t *o)
{
    if (lv_obj_is_hidden(o)) {
        return;
    }
    /* Labels can report virtual text beyond a DOTS box; they are not viewports. */
    if (lv_obj_is_scrollable(o) && lv_obj_get_scroll_bottom(o) > 2 &&
        !lv_obj_check_type(o, &lv_textarea_class) && !lv_obj_check_type(o, &lv_label_class)) {
        lv_area_t visible;
        if (nfc_visible_bounds(o, &visible)) {
            step("overflowing NFC viewport responds to a finger drag", nfc_drag_scroll(o, false));
            lv_indev_reset(NULL, NULL);
            settle(10);
            lv_obj_scroll_to_y(o, 0, LV_ANIM_OFF);
            settle(20);
        }
    }
    for (unsigned i = 0; i < lv_obj_get_child_count(o); i++) {
        nfc_check_scrolls(lv_obj_get_child(o, i));
    }
}
static lv_obj_t *nfc_field(lv_obj_t *o)
{
    if (lv_obj_check_type(o, &lv_textarea_class)) {
        return o;
    }
    for (unsigned i = 0; i < lv_obj_get_child_count(o); i++) {
        lv_obj_t *f = nfc_field(lv_obj_get_child(o, i));
        if (f) {
            return f;
        }
    }
    return NULL;
}
static lv_obj_t *nfc_widget_at(lv_obj_t *o, const lv_obj_class_t *type, unsigned *index)
{
    if (lv_obj_check_type(o, type)) {
        if (!*index) {
            return o;
        }
        (*index)--;
    }
    for (unsigned i = 0; i < lv_obj_get_child_count(o); i++) {
        lv_obj_t *found = nfc_widget_at(lv_obj_get_child(o, i), type, index);
        if (found) {
            return found;
        }
    }
    return NULL;
}
static lv_obj_t *nfc_field_at(unsigned index)
{
    return nfc_widget_at(lv_screen_active(), &lv_textarea_class, &index);
}
static lv_obj_t *nfc_dropdown_at(unsigned index)
{
    return nfc_widget_at(lv_screen_active(), &lv_dropdown_class, &index);
}
static void nfc_content_fill(bool b)
{
    lv_obj_t *aid = nfc_field_at(0), *second = nfc_field_at(1), *key = nfc_field_at(2);
    step("content fields match the chosen method", aid && second && (b || key));
    if (aid) {
        lv_textarea_set_text(aid, b ? "a000000001" : "010203");
    }
    if (second) {
        lv_textarea_set_text(second, b ? "1234" : "0");
    }
    if (!b && key) {
        lv_textarea_set_text(key, "000102030405060708090a0b0c0d0e0f");
        step("DESFire key is masked", lv_textarea_get_password_mode(key));
    }
}
static bool nfc_save_as(const char *name)
{
    if (!click_text(nfc_word("Save"))) {
        return false;
    }
    settle(30);
    lv_obj_t *field = nfc_field(lv_screen_active());
    if (!field) {
        return false;
    }
    lv_textarea_set_text(field, name);
    return click_text(nfc_word("Save"));
}
static void nfc_capture(const char *name, int wide)
{
    settle(50);
    if (getenv("AETHER_NFC_SHOTS")) {
        char file[512];
        snprintf(file, sizeof file, "%s/%s-%s-%s-%s.bmp", getenv("AETHER_NFC_SHOTS"),
            getenv("AETHER_SIM_BOARD"), getenv("AETHER_PANEL"), wide ? "landscape" : "portrait", name);
        lv_obj_invalidate(lv_screen_active());
        lv_refr_now(NULL);
        step("NFC screenshot written", os_ui_sim_screenshot(file));
    }
    int clips = s_clip_bad, touch = s_small_target;
    check_clipping(lv_screen_active(), "nfc");
    check_touch(lv_screen_active(), "nfc", "screen", 0);
    audit_all_layers("nfc", name);
    step("NFC labels and touch targets fit", clips == s_clip_bad && touch == s_small_target);
}
/* Board-specific NFC visibility, real label taps and accessory removal. */
static int run_nfc_test(void)
{
    for (int f = 0; f < 3000 && !os_app_count(); ++f) {
        settle(1);
    }
    if (!os_app_count()) {
        return 1;
    }
    harness_unlock();
    s_story_fail = 0;
    const bool air = board_info()->target == BOARD_TARGET_T_DISPLAY_P4_AIR;
    if (getenv("AETHER_NFC_SYNC_UI")) {
        setenv("AETHER_KEYBOARD", "1", 1);
        os_ui_set_keyboard_landscape(false);
        os_i18n_set_lang(OS_LANG_ES);
        const char *file = "/sdcard/nfc/Classic sync.nfc";
        uint8_t baseline[1024] = {0}, changed[1024];
        board_nfc_tag_t tag = {.kind = BOARD_NFC_A,
            .type = BOARD_NFC_T_CLASSIC,
            .uid_len = 4,
            .uid = {1, 2, 3, 4},
            .atqa = 4,
            .sak = 8,
            .blocks = 64,
            .block_size = 16,
            .valid_blocks = {UINT64_MAX},
            .key_a_mask = 65535,
            .key_b_mask = 65535};
        for (unsigned block = 3; block < 64; block += 4) {
            memset(baseline + block * 16, 255, 16);
            memcpy(baseline + block * 16 + 6, "\xff\x07\x80\x69", 4);
        }
        mkdir("/sdcard/nfc", 0777);
        for (int wide = 0; wide < 2; wide++) {
            os_ui_set_rotation_mode(wide ? 90 : 0);
            step("seed a complete Classic card",
                nfc_shadow_discard(file) && nfc_file_save(file, &tag, baseline, sizeof baseline));
            os_app_open("nfc");
            settle(100);
            step("open the saved card library", nfc_tap_visible("Saved"));
            settle(30);
            step("select the complete Classic capture", click_text("Classic sync"));
            settle(40);
            if (wide) {
                step("open selected Classic", nfc_tap_visible("Open card"));
                settle(40);
            }
            step("open Classic synchronization", nfc_sync_tap(lv_screen_active(), "Synchronize"));
            step("original starts active",
                find_by_text(lv_layer_top(), nfc_word("Using original copy")) != NULL);
            nfc_capture("classic-sync-original", wide);
            step("leave the synchronization menu", nfc_sync_tap(lv_layer_top(), "Done"));
            setenv("AETHER_NFC_SYNC_EDIT", "A5", 1);
            step("emulate the original saved Classic", nfc_sync_tap(lv_screen_active(), "Emulate"));
            settle(400);
            if (wide) {
                os_app_home();
            } else {
                os_view_pop();
            }
            settle(150);
            unsetenv("AETHER_NFC_SYNC_EDIT");
            step("leaving emulation saves a shadow",
                nfc_shadow_load(file, &tag, baseline, sizeof baseline, changed) && changed[16] == 0xa5);
            if (wide) {
                os_app_open("nfc");
                settle(100);
                step("reopen the saved card library", nfc_tap_visible("Saved"));
                settle(40);
                step("reload the modified Classic", click_text("Classic sync"));
                settle(40);
                step("open the reloaded Classic", nfc_tap_visible("Open card"));
                settle(40);
            }
            step("the modified copy is active", nfc_says("Using modified copy"));
            step("open synchronization with a shadow", nfc_sync_tap(lv_screen_active(), "Synchronize"));
            nfc_capture("classic-sync-modified", wide);
            step("choose the original image", nfc_sync_tap(lv_layer_top(), "View original"));
            step(
                "switching preserves the shadow", nfc_says("Using original copy") && nfc_shadow_exists(file));
            setenv("AETHER_NFC_SYNC_WRONG", "1", 1);
            step("request write to original", nfc_sync_tap(lv_screen_active(), "Synchronize") &&
                                                  nfc_sync_tap(lv_layer_top(), "Write to original"));
            nfc_capture("classic-sync-write-confirm", wide);
            step("confirm write to original", nfc_sync_tap(lv_layer_top(), "Confirm"));
            settle(1200);
            step("a different card is rejected and the shadow survives",
                nfc_says("This card does not match the saved original.") && nfc_shadow_exists(file));
            unsetenv("AETHER_NFC_SYNC_WRONG");
            step("leave the result", nfc_tap_visible("Done"));
            settle(40);
            step("request update from card", nfc_sync_tap(lv_screen_active(), "Synchronize") &&
                                                 nfc_sync_tap(lv_layer_top(), "Update from card") &&
                                                 nfc_sync_tap(lv_layer_top(), "Confirm"));
            settle(1200);
            step("read-only update replaces the shadow",
                nfc_says("Updated from the original card.") &&
                    nfc_shadow_load(file, &tag, baseline, sizeof baseline, changed) && changed[16] == 0x42);
            step("leave update result", nfc_tap_visible("Done"));
            settle(40);
            step("discard the modified copy", nfc_sync_tap(lv_screen_active(), "Synchronize") &&
                                                  nfc_sync_tap(lv_layer_top(), "Discard changes") &&
                                                  nfc_sync_tap(lv_layer_top(), "Confirm"));
            size_t size = 0;
            board_nfc_tag_t check;
            step("discard leaves the original intact",
                !nfc_shadow_exists(file) && nfc_says("Using original copy") &&
                    nfc_file_load(file, &check, changed, sizeof changed, &size) && size == sizeof baseline &&
                    !memcmp(changed, baseline, sizeof baseline));
            os_app_home();
            settle(40);
        }
        printf("nfc synchronization: %d failures\n", s_story_fail);
        return s_story_fail ? 1 : 0;
    }
    if (getenv("AETHER_NFC_PROFILES_UI")) {
        setenv("AETHER_KEYBOARD", "1", 1);
        os_ui_set_keyboard_landscape(false);
        os_i18n_set_lang(OS_LANG_ES);
        mkdir("/sdcard/nfc", 0777);
        for (int wide = 0; wide < 2; wide++) {
            os_ui_set_rotation_mode(wide ? 90 : 0);
            for (unsigned media = 0; media < 2; media++) {
                char fixture[512], path[96];
                const char *alias = media ? "NDEF prueba" : "Skylanders";
                snprintf(fixture, sizeof fixture, "%s/%s.nfc", getenv("AETHER_NFC_FIXTURES"),
                    media ? "type4-ndef-media" : "profile-skylanders");
                snprintf(path, sizeof path, "/sdcard/nfc/%s.nfc", alias);
                board_nfc_tag_t tag;
                uint8_t data[4096];
                size_t size;
                step("import the native capture", nfc_file_load(fixture, &tag, data, sizeof data, &size) &&
                                                      nfc_file_save(path, &tag, data, size));
                os_app_open("nfc");
                settle(120);
                step("open the saved NFC library", nfc_tap_visible("Saved"));
                settle(50);
                step("select the captured NFC card", click_text(alias));
                settle(50);
                if (wide) {
                    step("open the selected card", nfc_tap_visible("Open card"));
                    settle(40);
                }
                step("open the memory view", nfc_tap_visible("View memory"));
                settle(50);
                if (media) {
                    step("vCard, Wi-Fi and Bluetooth render readable fields",
                        says("Ana Garcia") && says("WPA2-Personal") && says("CA:3B:1C:4B:3B:18"));
                    nfc_capture("ndef-media", wide);
                    lv_obj_t *bluetooth = find_by_text(lv_screen_active(), "CA:3B:1C:4B:3B:18");
                    if (bluetooth) {
                        lv_obj_scroll_to_view_recursive(bluetooth, LV_ANIM_OFF);
                    }
                    settle(30);
                    step("the Bluetooth address can be brought into view", nfc_fully_visible(bluetooth));
                    nfc_capture("ndef-media-bottom", wide);
                } else {
                    step("the Skylanders card shows its exact figure", says("Figura") && says("Sonic Boom"));
                    nfc_capture("skylanders", wide);
                }
                step("leave the memory view", nfc_tap_visible("Done"));
                settle(40);
                os_app_home();
                settle(40);
            }
        }
        printf("nfc profiles: %d failures\n", s_story_fail);
        return s_story_fail ? 1 : 0;
    }
    if (getenv("AETHER_NFC_DICTIONARY_UI")) {
        setenv("AETHER_KEYBOARD", "1", 1);
        os_ui_set_keyboard_landscape(false);
        os_i18n_set_lang(OS_LANG_ES);
        mkdir("/sdcard/nfc", 0777);
        for (int wide = 0; wide < 2; wide++) {
            remove("/sdcard/nfc/keys.txt");
            remove("/sdcard/nfc/mf_ultralight_c_dict_user.nfc");
            os_ui_set_rotation_mode(wide ? 90 : 0);
            os_app_open("nfc");
            settle(100);
            step("dictionaries are a third tab", nfc_control_visible("Read") &&
                                                     nfc_control_visible("Saved") &&
                                                     nfc_tap_visible("Dictionaries"));
            settle(40);
            step("personal dictionaries start empty", nfc_says("No personal keys yet."));
            nfc_capture("dictionary-empty", wide);
            step("open key entry", nfc_tap_visible("Add key"));
            settle(30);
            lv_obj_t *field = nfc_field(lv_layer_top());
            step("key entry masks typed data", field && lv_textarea_get_password_mode(field));
            if (field) {
                lv_textarea_set_text(field, "1234");
            }
            step("submit an incomplete key", click_text(nfc_word("Save")));
            settle(30);
            step("Classic requires a six-byte key", nfc_says("Enter 12 hex characters."));
            nfc_capture("dictionary-add", wide);
            if (field) {
                os_input_focus(field);
            }
            settle(40);
            nfc_capture("dictionary-keyboard", wide);
            if (field) {
                lv_textarea_set_text(field, "123456789ABC");
                lv_obj_send_event(field, LV_EVENT_READY, NULL);
            }
            settle(40);
            step("save the personal Classic key from the keyboard", !nfc_field(lv_layer_top()));
            step("personal key is masked in the list", says("•••• •••• 9ABC") && !says("123456789ABC"));
            nfc_capture("dictionary-list", wide);
            step("open duplicate entry", nfc_tap_visible("Add key"));
            settle(30);
            field = nfc_field(lv_layer_top());
            if (field) {
                lv_textarea_set_text(field, "12 34 56 78 9a bc");
            }
            step("try saving the same key twice", click_text(nfc_word("Save")));
            settle(30);
            step("duplicate key is rejected", nfc_says("This key already exists."));
            step("close key form", click_text(nfc_word("Cancel")));
            settle(30);
            char label[100];
            snprintf(label, sizeof label, "%s 1\n•••• •••• 9ABC", nfc_word("Key"));
            step("open masked personal key", nfc_tap_visible(label));
            settle(30);
            step("explicitly reveal the key", click_text(nfc_word("Show key")));
            settle(30);
            step("revealed key matches the saved bytes", says("1234 5678 9ABC"));
            step("request deletion of the personal key", click_text(nfc_word("Delete")));
            settle(30);
            step("deleting a key requires confirmation", nfc_says("Delete this key?"));
            nfc_capture("dictionary-delete", wide);
            step("confirm removal", click_text(nfc_word("Delete")));
            settle(30);
            step("removed key no longer appears", nfc_says("No personal keys yet.") && !says("9ABC"));
            step("browse Classic system keys", nfc_tap_visible("System"));
            settle(40);
            step("system keys are read-only", nfc_says("Read-only") && !nfc_control_visible("Add key"));
            nfc_check_scrolls(lv_screen_active());
            nfc_capture("dictionary-system", wide);
            snprintf(label, sizeof label, "%s 1\n•••• •••• 0903", nfc_word("Key"));
            step("open an embedded Classic key", nfc_tap_visible(label));
            settle(30);
            step("embedded key has no delete action", !nfc_button_label(lv_layer_top(), nfc_word("Delete")));
            step("close embedded key", click_text(nfc_word("Done")));
            settle(30);
            step("switch to Ultralight C", click_text("MIFARE Ultralight C\n16 bytes · 0 personales"));
            settle(30);
            step("Ultralight C includes the full embedded dictionary", says("Solo lectura · 48"));
            step("open personal Ultralight C keys", nfc_tap_visible("Personal"));
            settle(30);
            step("open the Ultralight C key form", nfc_tap_visible("Add key"));
            settle(30);
            field = nfc_field(lv_layer_top());
            if (field) {
                lv_textarea_set_text(field, "1234567890ABCDEF1234567890ABCDEF");
            }
            step("save a sixteen-byte key", click_text(nfc_word("Save")));
            settle(30);
            step("switch to the saved card library", nfc_tap_visible("Saved"));
            settle(30);
            step("return to dictionaries", nfc_tap_visible("Dictionaries"));
            settle(30);
            step("personal keys persist across tabs",
                click_text("MIFARE Ultralight C\n16 bytes · 1 personal"));
            settle(30);
            step("Ultralight C key appears in its own family", says("•••• •••• CDEF"));
            os_app_home();
            settle(40);
        }
        printf("nfc dictionaries: %d failures\n", s_story_fail);
        return s_story_fail ? 1 : 0;
    }
    if (getenv("AETHER_NFC_UL_UNLOCK_UI")) {
        setenv("AETHER_KEYBOARD", "1", 1);
        os_ui_set_keyboard_landscape(false);
        os_i18n_set_lang(OS_LANG_ES);
        mkdir("/sdcard/nfc", 0777);
        const board_nfc_tag_t amiibo = {.kind = BOARD_NFC_A,
            .type = BOARD_NFC_T_ULTRALIGHT,
            .uid_len = 7,
            .uid = {4, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66},
            .atqa = 0x44,
            .blocks = 135,
            .block_size = 4,
            .ultralight_identified = true,
            .ultralight_type = 6,
            .version = {0, 4, 4, 2, 1, 0, 0x11, 3}};
        const uint8_t prefix[16] = {4, 0x11, 0x22, 0xbf, 0x33, 0x44, 0x55, 0x66, 0x44};
        step("seed a partial NTAG215",
            nfc_file_save("/sdcard/nfc/Amiibo sample.nfc", &amiibo, prefix, sizeof prefix));
        for (int wide = 0; wide < 2; wide++) {
            os_ui_set_rotation_mode(wide ? 90 : 0);
            setenv("AETHER_NFC", "04112233445566", 1);
            unsetenv("AETHER_NFC_UL_EXPECT");
            os_app_open("nfc");
            settle(140);
            step("open NTAG213 read form", nfc_tap_visible("Read data"));
            settle(40);
            step("NTAG213 offers unlock options", click_text(nfc_word("Unlock options")));
            settle(40);
            step("Xiaomi is offered for NTAG213",
                nfc_control_visible("Xiaomi filter") && !nfc_control_visible("Amiibo"));
            nfc_capture("ul-unlock-methods", wide);
            step("start reader capture", nfc_tap_visible("Unlock with reader"));
            settle(250);
            step("capture waits for the reader",
                nfc_says("Hold the device to the reader that uses this card."));
            nfc_capture("ul-unlock-wait", wide);
            os_view_pop();
            settle(100);
            step("Back cancels capture and releases NFC",
                nfc_control_visible("Unlock with reader") && os_chip_foreground(OS_CHIP_NFC) == NULL);
            setenv("AETHER_NFC_UL_READER", "error", 1);
            step("try reader capture again", nfc_tap_visible("Unlock with reader"));
            settle(1000);
            step("failed capture offers no read",
                nfc_says("No password received") && !nfc_control_visible("Read data"));
            step("leave failed capture", nfc_tap_visible("Cancel"));
            settle(60);
            setenv("AETHER_NFC_UL_READER", "1", 1);
            setenv("AETHER_NFC_UL_EXPECT", "12345678", 1);
            step("start successful reader capture", nfc_tap_visible("Unlock with reader"));
            settle(1000);
            step("capture asks for the original card", nfc_says("Password captured") &&
                                                           nfc_says("Hold the original card to the back.") &&
                                                           !says("12345678"));
            nfc_capture("ul-unlock-captured", wide);
            step("read the original with the captured password", nfc_tap_visible("Read data"));
            settle(1200);
            step("captured password unlocks the full NTAG213", says("45 / 45") && nfc_says("Complete read"));
            unsetenv("AETHER_NFC_UL_READER");
            step("reopen unlock options", nfc_tap_visible("Read data"));
            settle(40);
            step("open Xiaomi profile menu", click_text(nfc_word("Unlock options")));
            settle(40);
            setenv("AETHER_NFC_UL_EXPECT", "EC9805C8", 1);
            step("select Xiaomi profile", nfc_tap_visible("Xiaomi filter"));
            settle(1200);
            step("UID-derived password unlocks the NTAG213", says("45 / 45") && nfc_says("Complete read"));
            os_app_home();
            settle(50);

            unsetenv("AETHER_NFC");
            os_app_open("nfc");
            settle(90);
            step("open saved NTAG215", nfc_tap_visible("Saved"));
            settle(40);
            step("select saved partial NTAG215", nfc_tap_visible("Amiibo sample"));
            settle(40);
            if (wide) {
                step("open full saved card", nfc_tap_visible("Open card"));
                settle(40);
            }
            step("open saved card credentials", nfc_tap_visible("Read data"));
            settle(40);
            step("open Amiibo profile menu", click_text(nfc_word("Unlock options")));
            settle(40);
            step("Amiibo is offered for NTAG215",
                nfc_control_visible("Amiibo") && !nfc_control_visible("Xiaomi filter"));
            setenv("AETHER_NFC_UL_EXPECT", "8833CC77", 1);
            step("select Amiibo profile", nfc_tap_visible("Amiibo"));
            settle(1200);
            step("UID-derived password unlocks the NTAG215", says("135 / 135") && nfc_says("Complete read"));
            os_app_home();
            settle(50);
        }
        printf("nfc unlock: %d failures\n", s_story_fail);
        return s_story_fail ? 1 : 0;
    }
    if (getenv("AETHER_NFC_TRANSIT_UI")) {
        setenv("AETHER_KEYBOARD", "1", 1);
        os_ui_set_keyboard_landscape(false);
        os_i18n_set_lang(OS_LANG_ES);
        const char *profiles[] = {"bip", "troika", "opal", "itso", "clipper", "podorozhnik", "myki",
            "tianjin", "moscow-social", "zaragoza", "lazo", "zaragoza-personal", "renfe-valencia",
            "tmobilitat", "crtm", "renfe", "intertic", "nol", "tmoney", "suica", "octopus", "navigo", "opus",
            "rav-kav"};
        const char *names[] = {"Bip!", "Troika", "Opal", "ITSO", "Clipper", "Podorozhnik", "myki",
            "TRT Tianjin Metro", "Moscow Social Card", "Tarjeta Bus Zaragoza", "Tarjeta Lazo",
            "Zaragoza personal", "Renfe Valencia", "T-mobilitat", "CRTM Madrid", "Renfe", "Intertic", "nol",
            "T-money", "Suica", "Octopus", "Navigo", "OPUS", "Rav-Kav"};
        const char *expected[] = {"12345 CLP", "43,21 RUB", "-0,52 AUD", "2032-02-29", "-0,52 USD",
            "643,21 RUB", "308425246801359", "6,20 CNY", "2028-12", "9,235 EUR", "5,00 EUR", "2026-04-30",
            "Viajes restantes", "012345678DZ", "0 / 12 archivos leídos", "2026-04-30", "2025-09-02 17:11",
            "1234567890", "4400 KRW", "27 JPY", "50,60 HKD", "2027-02-13", "2027-02-13", "2024-05-19"};
        const unsigned live_profiles[] = {2, 4, 6, 13, 14, 17, 18, 21};
        const char *live_uid[] = {"04112233445566", "04112233445577", "04112233445588", "051122334455A2",
            "041122334455A1", "041122334455A5", "051122334455A4", "041122334455A7"};
        mkdir("/sdcard/nfc", 0777);
        for (int wide = 0; wide < 2; wide++) {
            os_ui_set_rotation_mode(wide ? 90 : 0);
            char fixture[512];
            for (unsigned live = 0; live < sizeof live_profiles / sizeof live_profiles[0]; live++) {
                unsigned i = live_profiles[live];
                snprintf(fixture, sizeof fixture, "%s/transit-%s%s.nfc", getenv("AETHER_NFC_FIXTURES"),
                    profiles[i], i == 21 ? "-content" : "");
                setenv("AETHER_NFC_TYPE4_FILE", fixture, 1);
                setenv("AETHER_NFC", live_uid[live], 1);
                os_app_open("nfc");
                settle(140);
                step("start public contactless content read", nfc_tap_visible("Read public content"));
                settle(1100);
                step("live capture shows its profile", says(names[i]));
                step("live capture opens transport data", nfc_tap_visible("Transport data"));
                settle(40);
                if (i == 2) {
                    step("Opal shows weekly journeys and the last transaction",
                        says("Viajes esta semana") && says("2024-02-29 08:12"));
                }
                step("live transport details match the card", says(expected[i]));
                char capture[64];
                snprintf(capture, sizeof capture, "%s-live", profiles[i]);
                nfc_capture(capture, wide);
                step("close transport details", nfc_tap_visible("Done"));
                settle(40);
                step("save the live capture", nfc_save_as(names[i]));
                settle(60);
                os_app_home();
                settle(50);
                unsetenv("AETHER_NFC_TYPE4_FILE");
                unsetenv("AETHER_NFC");
            }
            snprintf(fixture, sizeof fixture, "%s/transit-intertic.nfc", getenv("AETHER_NFC_FIXTURES"));
            setenv("AETHER_NFC_ST25TB_FILE", fixture, 1);
            setenv("AETHER_NFC", "D002330000000101", 1);
            os_app_open("nfc");
            settle(140);
            step("live ST25TB capture shows Intertic", says("Intertic"));
            step("live Intertic opens transport data", nfc_tap_visible("Transport data"));
            settle(40);
            step("live Intertic shows its last ride", says(expected[16]));
            nfc_capture("intertic-live", wide);
            os_app_home();
            settle(50);
            unsetenv("AETHER_NFC_ST25TB_FILE");
            unsetenv("AETHER_NFC");
            for (unsigned i = 19; i <= 20; i++) {
                snprintf(
                    fixture, sizeof fixture, "%s/transit-%s.nfc", getenv("AETHER_NFC_FIXTURES"), profiles[i]);
                setenv("AETHER_NFC_F_FILE", fixture, 1);
                setenv("AETHER_NFC", "0102030405060708", 1);
                os_app_open("nfc");
                settle(140);
                step("live NFC-F transport card has its profile", says(names[i]));
                step("live NFC-F transport card opens transport data", nfc_tap_visible("Transport data"));
                settle(40);
                step("live NFC-F transport purse matches its service", says(expected[i]));
                char capture[64];
                snprintf(capture, sizeof capture, "%s-live", profiles[i]);
                nfc_capture(capture, wide);
                step("close NFC-F transport details", nfc_tap_visible("Done"));
                settle(40);
                step("save NFC-F transport capture", nfc_save_as(names[i]));
                settle(60);
                os_app_home();
                settle(50);
                unsetenv("AETHER_NFC_F_FILE");
                unsetenv("AETHER_NFC");
            }

            for (unsigned i = 0; i < sizeof profiles / sizeof profiles[0]; i++) {
                bool saved_live = i == 19 || i == 20;
                for (unsigned j = 0; j < sizeof live_profiles / sizeof live_profiles[0]; j++) {
                    if (i == live_profiles[j]) {
                        saved_live = true;
                    }
                }
                if (!saved_live) {
                    char path[128];
                    snprintf(fixture, sizeof fixture, "%s/transit-%s%s.nfc", getenv("AETHER_NFC_FIXTURES"),
                        profiles[i], i >= 21 ? "-content" : "");
                    snprintf(path, sizeof path, "/sdcard/nfc/%s.nfc", names[i]);
                    board_nfc_tag_t tag;
                    uint8_t data[4096];
                    size_t size;
                    step("seed a native transport capture",
                        nfc_file_load(fixture, &tag, data, sizeof data, &size) &&
                            nfc_file_save(path, &tag, data, size));
                }
                os_app_open("nfc");
                settle(60);
                step("open saved card library", nfc_tap_visible("Saved"));
                settle(40);
                step("select transport card", click_text(names[i]));
                settle(40);
                step("saved capture opens transport data", nfc_tap_visible("Transport data"));
                settle(60);
                step("transport fields match the native capture", says(expected[i]));
                if (i == 4) {
                    step("Clipper shows boarding times, operators and signed fares",
                        says("BART") && says("Muni") && says("2024-02-29 13:08") && says("-0,25 USD") &&
                            says("(UTC)"));
                }
                if (i == 5) {
                    step("Podorozhnik shows the last ride, fare and top-up",
                        says("Último viaje") && says("2024-02-29 08:12") && says("67,00 RUB") &&
                            says("+1250,50 RUB"));
                }
                if (i == 7) {
                    step("Tianjin shows the validated sale date",
                        says("Fecha de compra") && says("2024-02-29 17:43"));
                }
                if (i == 8) {
                    step("Moscow Social distinguishes metro and surface tickets",
                        says("9643907712345678900") && says("Metro") && says("Transporte de superficie"));
                }
                if (i == 9) {
                    step("Zaragoza keeps thousandths of a euro and shows recent charges",
                        says("BE031234") && says("+5,00 EUR") && says("-0,55 EUR"));
                }
                if (i == 10) {
                    step("Lazo shows the ride from the native card log",
                        says("CT420137") && says("2026-08-24 22:44"));
                }
                if (i == 11) {
                    step("Zaragoza personal shows both subscription periods",
                        says("BP876543") && says("Abono 1") && says("Abono 2") && says("2026-02-15"));
                }
                if (i == 14) {
                    step("Madrid reports protected content", says("Parte del contenido requiere una clave"));
                }
                if (i >= 21) {
                    step("Calypso shows contract dates and transaction time",
                        says("2024-02-24 15:18") && says("2024-02-29") &&
                            (i != 21 || (says("Título 2") && says("Viajes restantes"))) &&
                            (i != 23 || says("50,25 ILS")));
                }
                nfc_capture(profiles[i], wide);
                if (i == 0 || i == 11) {
                    nfc_check_scrolls(lv_screen_active());
                }
                os_view_pop();
                settle(40);
                step("Back returns to the saved card", nfc_control_visible("Transport data"));
                os_app_home();
                settle(40);
            }
        }
        printf("nfc transit: %d failures\n", s_story_fail);
        return s_story_fail ? 1 : 0;
    }
    if (getenv("AETHER_NFC_F_UI")) {
        setenv("AETHER_KEYBOARD", "1", 1);
        os_ui_set_keyboard_landscape(false);
        os_i18n_set_lang(OS_LANG_ES);
        char fixture[512];
        snprintf(fixture, sizeof fixture, "%s/felica-lite-s.nfc", getenv("AETHER_NFC_FIXTURES"));
        setenv("AETHER_NFC_F_FILE", fixture, 1);
        setenv("AETHER_NFC", "0123456789ABCDEF", 1);
        for (int wide = 0; wide < 2; wide++) {
            os_ui_set_rotation_mode(wide ? 90 : 0);
            os_app_open("nfc");
            settle(150);
            step("FeliCa Lite-S shows identity and partial memory",
                says("FeliCa Lite-S") && says("01:23:45:67:89:AB:CD:EF") && says("PMm"));
            nfc_capture("felica-read", wide);
            step("open Lite-S memory", nfc_tap_visible("View memory"));
            settle(30);
            step("memory uses Lite-S block addresses", says("00.00"));
            nfc_capture("felica-memory", wide);
            step("close memory", nfc_tap_visible("Done"));
            settle(30);
            step("open Lite-S key form", nfc_tap_visible("Read data"));
            settle(40);
            lv_obj_t *key = nfc_field_at(0);
            step("Lite-S card key is masked", key && lv_textarea_get_password_mode(key));
            nfc_capture("felica-key", wide);
            step("submit an empty key", nfc_tap_visible("Read data"));
            settle(40);
            step("empty key leaves the form open", key && key == nfc_field_at(0));
            if (key && key == nfc_field_at(0)) {
                lv_textarea_set_text(key, "101112131415161718191A1B1C1D1E1F");
            }
            step("submit a 16-byte Lite-S key", nfc_tap_visible("Read data"));
            settle(1100);
            step("authenticated capture can be saved",
                nfc_save_as(wide ? "Lite-S landscape" : "Lite-S portrait"));
            settle(90);
            step("open saved cards", nfc_tap_visible("Saved"));
            settle(100);
            step("open the saved Lite-S", click_text(wide ? "Lite-S landscape" : "Lite-S portrait"));
            settle(100);
            step("saved Lite-S offers emulation", nfc_tap_visible("Emulate"));
            settle(250);
            step("Lite-S uses memory emulation",
                nfc_says("Emitting") && !nfc_says("UID only — card memory is not emulated"));
            nfc_capture("felica-emulate", wide);
            os_app_home();
            settle(60);
            step("leaving releases NFC", board_nfc_read_start());
            board_nfc_stop();
        }
        printf("nfc felica: %d failures\n", s_story_fail);
        return s_story_fail ? 1 : 0;
    }
    if (getenv("AETHER_NFC_SELECTIVE_UI")) {
        setenv("AETHER_KEYBOARD", "1", 1);
        os_ui_set_keyboard_landscape(false);
        os_i18n_set_lang(OS_LANG_ES);
        for (int wide = 0; wide < 2; wide++) {
            os_app_home();
            os_ui_set_rotation_mode(wide ? 90 : 0);
            unsetenv("AETHER_NFC");
            setenv("AETHER_NFC_HYBRID", "1", 1);
            os_app_open("nfc");
            settle(130);
            step("automatic reading hides the NFC-V shortcut", !nfc_control_visible("Unlock NFC-V"));
            nfc_capture("selective-idle", wide);
            setenv("AETHER_NFC", "0482CD31", 1);
            settle(140);
            step("automatic finds the Type 4A face first", says("04:A1:36:0C:79:58:80"));
            step("select Classic in the picker", nfc_pick_read_type("Automatic", "MIFARE Classic", NULL));
            nfc_capture("selective-picker", wide);
            step("cancelling preserves the current result",
                nfc_sync_tap(lv_layer_top(), "Cancel") && says("04:A1:36:0C:79:58:80"));
            step("apply Classic on the same tag", nfc_pick_read_type("Automatic", "MIFARE Classic", "Apply"));
            settle(130);
            step("selective discovery finds the other NFC-A identity", says("04:82:CD:31"));
            nfc_capture("selective-classic", wide);
            step("open the Classic dictionary read", nfc_sync_tap(lv_screen_active(), "Read data"));
            settle(1700);
            const char *file = "/sdcard/nfc/0482CD31.nfc";
            remove(file);
            step("save the selected Classic capture", nfc_save_as("Hybrid Classic"));
            board_nfc_tag_t tag;
            size_t length;
            step("the capture retains the selected identity",
                nfc_file_load(file, &tag, NULL, NFC_DUMP_MAX, &length) && tag.type == BOARD_NFC_T_CLASSIC &&
                    tag.uid_len == 4 && !memcmp(tag.uid, "\x04\x82\xcd\x31", 4) && length == 1024);
            step("return to selective reading", nfc_tap_visible("Read"));
            settle(130);
            step("apply NFC-V", nfc_pick_read_type("MIFARE Classic", "NFC-V", "Apply"));
            settle(180);
            step("unlock is visible before NFC-V inventory", nfc_control_visible("Unlock NFC-V"));
            settle(4150);
            step("an incompatible tag leaves the NFC-V filter active",
                nfc_says("No response yet") && nfc_control_visible("Unlock NFC-V"));
            nfc_capture("selective-no-response", wide);
            step("automatic fallback reads the first face again", nfc_tap_visible("Back to automatic"));
            settle(160);
            step("fallback hides unlock and restores the Type 4A face",
                !nfc_control_visible("Unlock NFC-V") && says("04:A1:36:0C:79:58:80"));
            os_app_home();
        }
        unsetenv("AETHER_NFC_HYBRID");
        printf("nfc selective: %d failures\n", s_story_fail);
        return s_story_fail ? 1 : 0;
    }
    if (getenv("AETHER_NFC_V_UI")) {
        setenv("AETHER_KEYBOARD", "1", 1);
        os_ui_set_keyboard_landscape(false);
        char fixture[512];
        snprintf(fixture, sizeof fixture, "%s/slix2.nfc", getenv("AETHER_NFC_FIXTURES"));
        os_i18n_set_lang(OS_LANG_ES);
        for (int wide = 0; wide < 2; wide++) {
            os_app_home();
            os_ui_set_rotation_mode(wide ? 90 : 0);
            unsetenv("AETHER_NFC");
            unsetenv("AETHER_NFC_V_FILE");
            os_app_open("nfc");
            settle(130);
            step("automatic reading has no privacy shortcut", !nfc_control_visible("Unlock NFC-V"));
            step("switch to NFC-V", nfc_pick_read_type("Automatic", "NFC-V", "Apply"));
            settle(90);
            lv_obj_t *unlock = nfc_button_label(lv_screen_active(), nfc_word("Unlock NFC-V"));
            step("privacy shortcut is visible and quiet",
                unlock && lv_obj_get_style_bg_opa(lv_obj_get_parent(unlock), 0) == LV_OPA_TRANSP);
            nfc_capture("vicinity-idle", wide);
            step("privacy unlock is reachable without inventory", nfc_tap_visible("Unlock NFC-V"));
            settle(40);
            lv_obj_t *key = nfc_field_at(0);
            step("privacy key is masked", key && lv_textarea_get_password_mode(key));
            if (key) {
                lv_textarea_set_text(key, "0F0F0F0F");
            }
            nfc_capture("vicinity-privacy", wide);
            step("submit privacy key", nfc_tap_visible("Read data"));
            settle(1100);
            step("privacy unlock reaches SLIX2 result", says("ICODE SLIX2") && says("80 / 80 bloques"));
            step("emulation follows board capability", nfc_control_visible("Emulate") == !air);
            os_app_home();
            settle(30);

            setenv("AETHER_NFC", "E004010812345678", 1);
            setenv("AETHER_NFC_V_FILE", fixture, 1);
            setenv("AETHER_NFC_V_PARTIAL", "1", 1);
            os_app_open("nfc");
            settle(130);
            step("partial SLIX2 is identified without a key", says("ICODE SLIX2") && says("4 / 80 bloques"));
            step("a detected NFC-V tag in automatic mode has no privacy shortcut",
                !nfc_control_visible("Unlock NFC-V"));
            step("select NFC-V while a tag is held", nfc_pick_read_type("Automatic", "NFC-V", "Apply"));
            settle(90);
            step("the privacy shortcut stays available after NFC-V inventory",
                says("ICODE SLIX2") && nfc_sync_tap(lv_screen_active(), "Unlock NFC-V"));
            step("cancel the privacy form and return to the tag", nfc_tap_visible("Cancel"));
            settle(90);
            step("partial capture offers no restore",
                !nfc_control_visible("Write") && !nfc_control_visible("Emulate"));
            step("read password is accessible from the result", nfc_tap_visible("Read data"));
            settle(40);
            key = nfc_field_at(0);
            if (key) {
                lv_textarea_set_text(key, "11223344");
            }
            nfc_capture("vicinity-read-key", wide);
            step("submit read key", nfc_tap_visible("Read data"));
            settle(1100);
            step("read with key reaches complete memory", says("80 / 80 bloques"));
            step("complete SLIX2 offers restore", nfc_tap_visible("Write"));
            settle(30);
            step("destination credentials start blank", nfc_field_at(0) && nfc_field_at(1) &&
                                                            !lv_textarea_get_text(nfc_field_at(0))[0] &&
                                                            !lv_textarea_get_text(nfc_field_at(1))[0]);
            nfc_capture("vicinity-write-keys", wide);
            os_app_home();
            settle(30);
        }
        printf("nfc vicinity: %d failures\n", s_story_fail);
        return s_story_fail ? 1 : 0;
    }
    if (getenv("AETHER_NFC_DESFIRE_WRITE_UI")) {
        setenv("AETHER_KEYBOARD", "1", 1);
        os_ui_set_keyboard_landscape(false);
        os_i18n_set_lang(OS_LANG_ES);
        char fixture[512];
        snprintf(fixture, sizeof fixture, "%s/desfire-public.nfc", getenv("AETHER_NFC_FIXTURES"));
        setenv("AETHER_NFC_TYPE4_FILE", fixture, 1);
        setenv("AETHER_NFC", "04112233445566", 1);
        setenv("AETHER_NFC_DESFIRE_DISCOVERY", "1", 1);
        setenv("AETHER_NFC_CONTENT_EXPECT", "ev2-write", 1);
        for (int wide = 0; wide < 2; wide++) {
            os_ui_set_rotation_mode(wide ? 90 : 0);
            os_app_open("nfc");
            settle(140);
            step("open DESFire content options", nfc_sync_tap(lv_screen_active(), "Read with options"));
            lv_obj_t *method = nfc_dropdown_at(0);
            step("writing is offered for a stable DESFire identity",
                method && lv_dropdown_get_option_count(method) == 7);
            if (method) {
                lv_dropdown_set_selected(method, 3);
                lv_obj_send_event(method, LV_EVENT_VALUE_CHANGED, NULL);
            }
            settle(80);
            step("write is explicit and invalid input is rejected", nfc_tap_visible("Write"));
            settle(30);
            step("write error is explained",
                nfc_says("Check the AID, AES key, file ID, offset and hex data."));
            const char *values[] = {
                "010203", "0", "000102030405060708090a0b0c0d0e0f", "01", "000002", "aabbccdd"};
            for (unsigned i = 0; i < sizeof values / sizeof *values; i++) {
                lv_obj_t *field = nfc_field_at(i);
                if (field) {
                    lv_textarea_set_text(field, values[i]);
                }
            }
            lv_obj_t *key = nfc_field_at(2);
            step("the EV2 key is masked", key && lv_textarea_get_password_mode(key));
            nfc_capture("desfire-write-form", wide);
            step("submit the explicit EV2 write", nfc_tap_visible("Write"));
            for (unsigned i = 0; i < 140 && !nfc_says("File written and verified"); i++) {
                settle(10);
            }
            step("verified completion releases NFC",
                nfc_says("File written and verified") && os_chip_foreground(OS_CHIP_NFC) == NULL);
            nfc_capture("desfire-write-done", wide);
            step("return to the same card", nfc_tap_visible("Done") && says("04:11:22:33:44:55:66"));
            os_app_home();
            settle(40);
            snprintf(fixture, sizeof fixture, "%s/desfire-ev2-target.nfc", getenv("AETHER_NFC_FIXTURES"));
            setenv("AETHER_NFC_TYPE4_FILE", fixture, 1);
            unsetenv("AETHER_NFC_CONTENT_EXPECT");
            os_app_open("nfc");
            settle(140);
            step("capture a DESFire application", nfc_tap_visible("Read public content"));
            for (unsigned i = 0; i < 200 && !nfc_says("Applications and content"); i++) {
                settle(10);
            }
            step("open DESFire emulation options", nfc_sync_tap(lv_screen_active(), "Read with options"));
            method = nfc_dropdown_at(0);
            step("a captured application offers emulation with a key",
                method && lv_dropdown_get_option_count(method) == 8);
            if (method) {
                lv_dropdown_set_selected(method, 7);
                lv_obj_send_event(method, LV_EVENT_VALUE_CHANGED, NULL);
            }
            settle(50);
            step("reject missing emulation credentials", nfc_tap_visible("Emulate"));
            settle(30);
            step("emulation key error is visible", nfc_says("Check the AID, key number and key length."));
            for (unsigned i = 0; i < 3; i++) {
                lv_obj_t *field = nfc_field_at(i);
                if (field) {
                    lv_textarea_set_text(field, values[i]);
                }
            }
            key = nfc_field_at(2);
            step("the emulation key is masked", key && lv_textarea_get_password_mode(key));
            lv_obj_t *extra = nfc_field_at(3);
            step("the extra keys are masked", extra && lv_textarea_get_password_mode(extra));
            if (extra) {
                lv_textarea_set_text(extra, "0=101112131415161718191a1b1c1d1e1f");
            }
            step("reject repeated key slots", nfc_tap_visible("Emulate"));
            settle(30);
            step("duplicate key error is visible",
                nfc_says("Check the extra key slots and lengths. Slots must be unique."));
            if (extra) {
                lv_textarea_set_text(extra, "1=101112131415161718191a1b1c1d1e1f");
            }
            nfc_capture("desfire-ev2-emulate-form", wide);
            step("start EV2 emulation", nfc_tap_visible("Emulate"));
            settle(100);
            step("the target announces authenticated emulation",
                nfc_says("Read-only emulation. Keys are used for this session."));
            nfc_capture("desfire-ev2-emulate", wide);
            step("stop EV2 emulation", nfc_tap_visible("Stop"));
            settle(30);
            step("stopping releases NFC", os_chip_foreground(OS_CHIP_NFC) == NULL);
            os_app_home();
            settle(40);
            snprintf(fixture, sizeof fixture, "%s/desfire-public.nfc", getenv("AETHER_NFC_FIXTURES"));
            setenv("AETHER_NFC_TYPE4_FILE", fixture, 1);
            setenv("AETHER_NFC_CONTENT_EXPECT", "ev2-write", 1);
        }
        printf("nfc desfire write: %d failures\n", s_story_fail);
        return s_story_fail ? 1 : 0;
    }
    if (getenv("AETHER_NFC_CONTENT_UI")) {
        setenv("AETHER_KEYBOARD", "1", 1);
        unsetenv("AETHER_NFC_CLASSIC");
        os_ui_set_keyboard_landscape(false);
        unsigned languages = getenv("AETHER_NFC_CONTENT_LANGUAGES") ? OS_LANG_COUNT : 1;
        for (unsigned lang = 0; lang < languages; lang++) {
            for (int wide = 0; wide < 2; wide++) {
                for (unsigned b = 0; b < 2; b++) {
                    os_i18n_set_lang((os_lang_t)lang);
                    os_ui_set_rotation_mode(wide ? 90 : 0);
                    char fixture[512];
                    snprintf(fixture, sizeof fixture, "%s/%s.nfc", getenv("AETHER_NFC_FIXTURES"),
                        b ? "type4b-iso" : "desfire-authenticated");
                    setenv("AETHER_NFC_TYPE4_FILE", fixture, 1);
                    setenv("AETHER_NFC", b ? "11223344" : "04112233445566", 1);
                    if (b) {
                        setenv("AETHER_NFC_TYPE4_B", "1", 1);
                    } else {
                        unsetenv("AETHER_NFC_TYPE4_B");
                    }
                    setenv("AETHER_NFC_CONTENT_EXPECT", b ? "iso" : "aes", 1);
                    os_app_home();
                    os_app_open("nfc");
                    settle(130);
                    step("advanced content reading is visible", nfc_tap_visible("Read with options"));
                    settle(30);
                    step("content form identifies its method", nfc_says("Reading method"));
                    nfc_capture(b ? "content-iso-form" : "content-key-form", wide);
                    lv_obj_t *dd = nfc_dropdown_at(0);
                    step("reading method uses a dropdown", dd != NULL);
                    if (dd) {
                        lv_dropdown_open(dd);
                        settle(20);
                        nfc_capture("content-methods", wide);
                        lv_dropdown_close(dd);
                    }
                    step("invalid content credentials are rejected", nfc_tap_visible("Read content"));
                    settle(30);
                    const char *error = b ? "Enter a 5–16-byte AID and a 2-byte file ID."
                                          : "Check the AID, key number and key length.";
                    step("validation error is visible",
                        nfc_fully_visible(find_by_text(lv_screen_active(), nfc_word(error))));
                    nfc_content_fill(b);
                    if (b) {
                        lv_obj_t *ref = nfc_field_at(2), *pin = nfc_field_at(3);
                        step("the optional ISO PIN is masked",
                            ref && pin && lv_textarea_get_password_mode(pin));
                        if (ref) {
                            lv_textarea_set_text(ref, "81");
                        }
                        if (pin) {
                            lv_textarea_set_text(pin, "31323334");
                        }
                        setenv("AETHER_NFC_CONTENT_EXPECT", "iso-pin", 1);
                    }
                    os_ui_set_rotation_mode(wide ? 0 : 90);
                    settle(50);
                    os_ui_set_rotation_mode(wide ? 90 : 0);
                    settle(50);
                    lv_obj_t *aid = nfc_field_at(0);
                    step("rotation preserves the literal AID",
                        aid && !strcmp(lv_textarea_get_text(aid), b ? "a000000001" : "010203"));
                    if (!b) {
                        lv_obj_t *key = nfc_field_at(2);
                        step("rotation preserves the operation key",
                            key && !strcmp(lv_textarea_get_text(key), "000102030405060708090a0b0c0d0e0f"));
                    }
                    nfc_check_scrolls(lv_screen_active());
                    nfc_capture(b ? "content-iso-filled" : "content-key-filled", wide);
                    step("read content submits exact parameters", nfc_tap_visible("Read content"));
                    for (unsigned wait = 0; wait < 250 && !nfc_says("Applications and content"); wait++) {
                        settle(10);
                    }
                    step("protected and Type-4B content reaches its result",
                        nfc_says("Applications and content"));
                    step("fully captured content has no unread warning",
                        !nfc_says("Some content requires a key or could not be read."));
                    nfc_capture(b ? "content-iso-result" : "content-key-result", wide);
                    step("open selected application content", nfc_tap_visible("View memory"));
                    settle(40);
                    step("independent file bytes are shown", says("DE AD BE EF"));
                    nfc_capture(b ? "content-iso-memory" : "content-key-memory", wide);
                    step("leave content view", nfc_tap_visible("Done"));
                    settle(30);
                    step("content credentials can be opened again", nfc_tap_visible("Read with options"));
                    settle(30);
                    if (!b) {
                        lv_obj_t *key = nfc_field_at(2);
                        step("keys are cleared between reads", key && !lv_textarea_get_text(key)[0]);
                    } else {
                        lv_obj_t *pin = nfc_field_at(3);
                        step("the PIN is cleared between reads", pin && !lv_textarea_get_text(pin)[0]);
                        setenv("AETHER_NFC_CONTENT_EXPECT", "iso", 1);
                    }
                    nfc_content_fill(b);
                    step("start content before Back", nfc_tap_visible("Read content"));
                    os_view_pop();
                    settle(150);
                    step("Back cancels content and releases NFC",
                        os_chip_foreground(OS_CHIP_NFC) == NULL && !strcmp(os_app_current(), "nfc"));
                    step("content can reopen after cancellation", nfc_tap_visible("Read with options"));
                    settle(30);
                    nfc_content_fill(b);
                    step("start content before Home", nfc_tap_visible("Read content"));
                    os_app_home();
                    settle(150);
                    step("Home releases content and its widgets",
                        os_chip_foreground(OS_CHIP_NFC) == NULL && !strcmp(os_app_current(), "launcher"));
                    if (b) {
                        snprintf(fixture, sizeof fixture, "%s/type4b-directory.nfc",
                            getenv("AETHER_NFC_FIXTURES"));
                        setenv("AETHER_NFC_TYPE4_FILE", fixture, 1);
                        setenv("AETHER_NFC_CONTENT_EXPECT", "iso-directory", 1);
                        os_app_open("nfc");
                        settle(130);
                        step("open ISO discovery options", nfc_tap_visible("Read with options"));
                        settle(30);
                        dd = nfc_dropdown_at(0);
                        step("the ISO directory is offered on Type-4B",
                            dd && lv_dropdown_get_option_count(dd) == 5);
                        if (dd) {
                            lv_dropdown_set_selected(dd, 2);
                            lv_obj_send_event(dd, LV_EVENT_VALUE_CHANGED, NULL);
                        }
                        settle(40);
                        step("ISO directory reading needs no credentials", !nfc_field_at(0));
                        nfc_capture("iso-directory-form", wide);
                        step("read the ISO directory", nfc_tap_visible("Read content"));
                        for (unsigned wait = 0; wait < 250 && !nfc_says("Applications and content"); wait++) {
                            settle(10);
                        }
                        step("open the ISO directory in memory", nfc_tap_visible("View memory"));
                        settle(40);
                        step("both application IDs and the directory title are shown",
                            says("A000000001") && says("A000000002") && nfc_says("ISO applications"));
                        nfc_capture("iso-directory-memory", wide);
                        os_app_home();
                        settle(40);
                        snprintf(fixture, sizeof fixture, "%s/type4b-lds.nfc", getenv("AETHER_NFC_FIXTURES"));
                        setenv("AETHER_NFC_TYPE4_FILE", fixture, 1);
                        setenv("AETHER_NFC_CONTENT_EXPECT", "bac", 1);
                        os_app_open("nfc");
                        settle(130);
                        step("open the BAC form", nfc_tap_visible("Read with options"));
                        settle(40);
                        dd = nfc_dropdown_at(0);
                        if (dd) {
                            lv_dropdown_set_selected(dd, 3);
                            lv_obj_send_event(dd, LV_EVENT_VALUE_CHANGED, NULL);
                        }
                        settle(40);
                        lv_obj_t *mrz = nfc_field_at(0);
                        step("the MRZ entry is masked", mrz && lv_textarea_get_password_mode(mrz));
                        nfc_capture("bac-form", wide);
                        if (mrz) {
                            lv_textarea_set_text(mrz, "L898902C<469080619406236");
                        }
                        step("reject an incorrect MRZ check digit", nfc_tap_visible("Read content"));
                        settle(30);
                        step("MRZ validation is shown", nfc_says("Check the MRZ line and its check digits."));
                        if (mrz) {
                            lv_textarea_set_text(mrz, "L898902C<3UTO6908061F9406236ZE184226B<<<<<14");
                        }
                        step("read EF.COM from the passport", nfc_tap_visible("Read content"));
                        for (unsigned wait = 0; wait < 250 && !nfc_says("Applications and content"); wait++) {
                            settle(10);
                        }
                        step("view the passport file index", nfc_tap_visible("View memory"));
                        settle(40);
                        step("LDS version and data groups are shown",
                            says("LDS 01.06") && says("DG1") && says("DG2"));
                        nfc_capture("bac-memory", wide);
                        os_app_home();
                        settle(40);
                        setenv("AETHER_NFC_CONTENT_EXPECT", "pace", 1);
                        char photo[512];
                        snprintf(photo, sizeof photo, "%s/nfc-passport-example.jpg",
                            getenv("AETHER_NFC_FIXTURES"));
                        setenv("AETHER_NFC_PASSPORT", "1", 1);
                        setenv("AETHER_NFC_PASSPORT_PHOTO", photo, 1);
                        if (wide) {
                            /* Landscape reads a TD1 identity card with a long surname. */
                            setenv("AETHER_NFC_PASSPORT_LONG_NAME", "1", 1);
                            setenv("AETHER_NFC_PASSPORT_ID", "1", 1);
                        }
                        const char *holder = wide ? "ID card details" : "Passport details";
                        os_app_open("nfc");
                        settle(130);
                        step("open the PACE form", nfc_tap_visible("Read with options"));
                        settle(40);
                        dd = nfc_dropdown_at(0);
                        if (dd) {
                            lv_dropdown_set_selected(dd, 4);
                            lv_obj_send_event(dd, LV_EVENT_VALUE_CHANGED, NULL);
                        }
                        settle(40);
                        lv_obj_t *secret = nfc_field_at(0);
                        step("the PACE field is visible and masked",
                            nfc_fully_visible(secret) && lv_textarea_get_password_mode(secret));
                        nfc_capture("pace-form", wide);
                        if (secret) {
                            lv_textarea_set_text(secret, "12345");
                        }
                        step("reject a short CAN", nfc_tap_visible("Read content"));
                        settle(30);
                        step("PACE input validation is shown",
                            nfc_says("Check the MRZ line or the six CAN digits."));
                        if (secret) {
                            lv_textarea_set_text(secret, "123456");
                        }
                        step("read the passport with the PACE CAN", nfc_tap_visible("Read content"));
                        for (unsigned wait = 0; wait < 250 && !nfc_says(holder); wait++) {
                            settle(10);
                        }
                        step("the document opens its holder view", nfc_says(holder));
                        const char *surname = wide ? "DE LOS RIOS FERNANDEZ DE LA TORRE" : "VEGA SALAS";
                        const char *values[] = {
                            "LUCIA", surname, "ESP", wide ? "BAA000589" : "DEMO00001", "14/05/92", "22/09/31"};
                        lv_obj_update_layout(lv_screen_active());
                        bool shown = true;
                        for (unsigned i = 0; i < sizeof values / sizeof *values; i++) {
                            lv_obj_t *field = find_by_text(lv_screen_active(), values[i]);
                            shown = shown && nfc_fully_visible(field) &&
                                    lv_label_get_long_mode(field) == LV_LABEL_LONG_MODE_SCROLL_CIRCULAR;
                        }
                        step("all six fields fit in the holder view", shown);
                        if (wide) {
                            step("the ID card shows its personal number and sex",
                                says("Personal number") && says("99999999R") && says("Sex"));
                            step("a verified chip makes the document genuine",
                                says("Genuine document") && says("Chip authentication"));
                        } else {
                            step("verified data without the chip check is labelled",
                                says("Data signed by the issuer") && says("Not checked") && says("CSCA DEMO"));
                        }
                        if (wide) {
                            lv_obj_t *long_name = find_by_text(lv_screen_active(), surname);
                            step("the long surname starts a circular scroll",
                                long_name && lv_anim_get(long_name, NULL));
                        }
                        lv_obj_t *image = nfc_widget_at(lv_screen_active(), &lv_image_class, &(unsigned){0});
                        step("the holder view displays the full photo",
                            nfc_fully_visible(image) && nfc_says("Face photo"));
                        nfc_capture("passport-holder", wide);
                        step("Done returns to the content result", nfc_tap_visible("Done"));
                        settle(40);
                        step("the holder view can reopen from the result", nfc_tap_visible(holder));
                        settle(40);
                        step("the reopened holder is the same",
                            says(wide ? "BAA000589" : "DEMO00001") && nfc_tap_visible("Done"));
                        settle(40);
                        step("open the PACE passport file index", nfc_tap_visible("View memory"));
                        settle(40);
                        step("PACE shows the same LDS file index",
                            says("LDS 01.06") && says("DG1") && says("DG2"));
                        nfc_capture("pace-memory", wide);
                        os_app_home();
                        settle(40);
                        unsetenv("AETHER_NFC_PASSPORT");
                        unsetenv("AETHER_NFC_PASSPORT_PHOTO");
                        unsetenv("AETHER_NFC_PASSPORT_LONG_NAME");
                        unsetenv("AETHER_NFC_PASSPORT_ID");
                    } else {
                        snprintf(fixture, sizeof fixture, "%s/type4-ndef-handover.nfc",
                            getenv("AETHER_NFC_FIXTURES"));
                        setenv("AETHER_NFC_TYPE4_FILE", fixture, 1);
                        unsetenv("AETHER_NFC_CONTENT_EXPECT");
                        setenv("AETHER_NFC", "04112233445577", 1);
                        os_app_open("nfc");
                        settle(130);
                        step("capture a Type 4A NDEF tag", nfc_tap_visible("Read public content"));
                        for (unsigned wait = 0; wait < 250 && !nfc_says("Applications and content"); wait++) {
                            settle(10);
                        }
                        step("open the NDEF connection handover", nfc_tap_visible("View memory"));
                        settle(40);
                        step("show the handover version and carrier reference",
                            says("Hs 1.3") && says("ID 0"));
                        nfc_capture("ndef-handover", wide);
                        step("leave the handover preview", nfc_tap_visible("Done"));
                        settle(40);
                        step("emulate the captured NDEF", nfc_tap_visible("Emulate"));
                        settle(100);
                        step("the emulator identifies read-only NDEF mode",
                            nfc_says("Read-only NDEF content"));
                        nfc_capture("ndef-emulate", wide);
                        os_app_home();
                        settle(40);
                    }
                }
            }
        }
        printf("nfc secure content: %d failures\n", s_story_fail);
        return s_story_fail ? 1 : 0;
    }
    if (getenv("AETHER_NFC_READ_MAGIC_UI")) {
        setenv("AETHER_KEYBOARD", "1", 1);
        os_ui_set_keyboard_landscape(false);
        const char *modes[] = {"gen1a", "gen1b", "gen2", "gen4", "possible", "none", "unavailable"};
        const char *names[] = {"Gen1A", "Gen1B", "Gen2 / CUID", "Gen4 GTU", NULL, NULL, NULL};
        int languages = getenv("AETHER_NFC_READ_MAGIC_LANGUAGES") ? OS_LANG_COUNT : 1;
        for (int lang = 0; lang < languages; lang++) {
            for (int wide = 0; wide < 2; wide++) {
                os_i18n_set_lang((os_lang_t)lang);
                os_ui_set_rotation_mode(wide ? 90 : 0);
                for (unsigned kind = languages > 1 ? 3 : 0; kind < (languages > 1 ? 5 : 7); kind++) {
                    setenv("AETHER_NFC_READ_MAGIC", modes[kind], 1);
                    setenv("AETHER_NFC", kind == 3 || kind == 5 ? "04112233445566" : "11223344", 1);
                    if (kind == 3 || kind == 5) {
                        unsetenv("AETHER_NFC_CLASSIC");
                    } else {
                        setenv("AETHER_NFC_CLASSIC", "1", 1);
                    }
                    os_app_home();
                    os_app_open("nfc");
                    settle(100);
                    char label[64];
                    snprintf(label, sizeof label, nfc_word("Magic: %s"), names[kind] ? names[kind] : "");
                    if (names[kind]) {
                        step("normal reading identifies the recognized magic generation", says(label));
                    } else {
                        step("unconfirmed and failed probes add no magic label",
                            !nfc_has_magic_label(lv_screen_active()));
                    }
                    nfc_capture("read-magic", wide);
                    if (kind == 0 || kind == 3) {
                        step("native read is available on a recognized card", nfc_tap_visible("Read data"));
                        settle(30);
                        if (kind == 3) {
                            step("start a public read", nfc_tap_visible("Read data"));
                        }
                        for (unsigned wait = 0; wait < 250 && !nfc_says("Read another"); wait++) {
                            settle(10);
                        }
                        step("native memory results keep the physical classification", says(label));
                        nfc_capture("read-magic-result", wide);
                    }
                    os_app_home();
                    settle(50);
                    step("leaving recognized-card reading releases NFC",
                        os_chip_foreground(OS_CHIP_NFC) == NULL);
                }
            }
        }
        unsetenv("AETHER_NFC_READ_MAGIC");
        printf("nfc read magic: %d failures\n", s_story_fail);
        return s_story_fail ? 1 : 0;
    }
    if (getenv("AETHER_NFC_UL_UI")) {
        setenv("AETHER_KEYBOARD", "1", 1);
        unsetenv("AETHER_NFC");
        unsetenv("AETHER_NFC_CLASSIC");
        os_ui_set_keyboard_landscape(false);
        mkdir("/sdcard/nfc", 0777);
        const uint8_t versions[12][8] = {{0}, {0}, {0}, {0, 4, 3, 1, 1, 0, 0x0b, 3},
            {0, 4, 3, 2, 1, 0, 0x0e, 3}, {0, 4, 4, 2, 1, 0, 0x0f, 3}, {0, 4, 4, 2, 1, 0, 0x11, 3},
            {0, 4, 4, 2, 1, 0, 0x13, 3}, {0, 4, 4, 5, 2, 1, 0x13, 3}, {0, 4, 4, 5, 2, 1, 0x15, 3},
            {0, 4, 4, 5, 2, 2, 0x13, 3}, {0, 4, 4, 5, 2, 2, 0x15, 3}};
        int languages = getenv("AETHER_NFC_UL_LANGUAGES") ? OS_LANG_COUNT : 1;
        for (int lang = 0; lang < languages; lang++) {
            for (int wide = 0; wide < 2; wide++) {
                os_i18n_set_lang((os_lang_t)lang);
                os_ui_set_rotation_mode(wide ? 90 : 0);
                for (unsigned type = languages > 1 ? 2 : 0; type < (languages > 1 ? 3 : 12); type++) {
                    if (getenv("AETHER_NFC_UL_TYPE") &&
                        (unsigned)atoi(getenv("AETHER_NFC_UL_TYPE")) != type) {
                        continue;
                    }
                    printf("Ultralight UI model %u, language %d, landscape %d\n", type, lang, wide);
                    board_nfc_tag_t source = {.kind = BOARD_NFC_A,
                        .type = BOARD_NFC_T_ULTRALIGHT,
                        .uid_len = 7,
                        .uid = {4, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66},
                        .atqa = 0x44,
                        .block_size = 4,
                        .ultralight_identified = true,
                        .ultralight_type = type,
                        .blocks = nfc_ul_pages(type)};
                    memcpy(source.version, versions[type], 8);
                    uint8_t memory[1968] = {0};
                    memcpy(memory, source.uid, 3);
                    memcpy(memory + 4, source.uid + 3, 4);
                    memory[3] = 0xbf;
                    memory[8] = 0x44;
                    step("seed native Ultralight model",
                        nfc_file_save("/sdcard/nfc/04112233445566.nfc", &source, memory, source.blocks * 4u));
                    FILE *name = fopen("/sdcard/nfc/04112233445566.nfc.name", "wb");
                    if (name) {
                        fputs("Ultralight source", name);
                        fclose(name);
                    }
                    os_app_home();
                    os_app_open("nfc");
                    settle(50);
                    step("open Ultralight library", nfc_tap_visible("Saved"));
                    settle(30);
                    step("select native Ultralight model", nfc_tap_visible("Ultralight source"));
                    settle(30);
                    if (wide) {
                        step("open full Ultralight details", nfc_tap_visible("Open card"));
                        settle(30);
                    }
                    if (type == 2) {
                        nfc_capture("ultralight-source", wide);
                    }
                    if (type < 8) {
                        step("saved single-sector source exposes magic cloning", nfc_tap_visible("Clone"));
                        settle(30);
                        step("saved Ultralight clone opens preparation", nfc_says("Prepare the target"));
                        os_view_pop();
                        settle(30);
                    } else {
                        step("multi-sector I2C has no magic clone action", !nfc_control_visible("Clone"));
                    }
                    step("read data opens optional credentials", nfc_tap_visible("Read data"));
                    settle(30);
                    step("credential screen explains PWD and 3DES", nfc_says("Optional key"));
                    lv_obj_t *field = nfc_field(lv_screen_active());
                    step("literal key accepts sixteen bytes",
                        field && lv_textarea_get_max_length(field) == 32);
                    if (field) {
                        lv_textarea_set_text(field, "zz");
                    }
                    step("submit invalid key", nfc_tap_visible("Read data"));
                    settle(20);
                    step("invalid key never starts the reader",
                        nfc_says("Enter 8 or 32 hex characters, or leave empty."));
                    if (field) {
                        lv_textarea_set_text(field, "");
                    }
                    nfc_check_scrolls(lv_screen_active());
                    nfc_capture("ultralight-key", wide);
                    step("public read needs no key", nfc_tap_visible("Read data"));
                    step("native read claims the NFC reader", os_chip_foreground(OS_CHIP_NFC) != NULL);
                    for (unsigned f = 0; f < 150 && !nfc_says("Read another"); f++) {
                        settle(10);
                    }
                    step("read result retains the selected model", says(nfc_ul_name(type)));
                    step("native read releases its chip claim", os_chip_foreground(OS_CHIP_NFC) == NULL);
                    bool partial =
                        type == 2 || type == 3 || type == 4 || (type >= 5 && type <= 7) || type >= 10;
                    step("secret pages are distinguished from public content",
                        nfc_says(partial ? "Partial read" : "Complete read"));
                    nfc_capture("ultralight-result", wide);
                    step("read again offers credentials", nfc_tap_visible("Read data"));
                    settle(30);
                    field = nfc_field(lv_screen_active());
                    if (field) {
                        lv_textarea_set_text(field, type == 2 ? "000102030405060708090a0b0c0d0e0f"
                                                    : (type == 0 || type == 1 || type == 8 || type == 9)
                                                        ? ""
                                                        : "01020304");
                    }
                    step("start authenticated or public model read", nfc_tap_visible("Read data"));
                    for (unsigned f = 0; f < 150 && !nfc_says("Read another"); f++) {
                        settle(10);
                    }
                    step("full model offers complete memory", nfc_says("Complete read"));
                    nfc_capture("ultralight-full", wide);
                    step("ordinary restore has separate target credentials", nfc_tap_visible("Write"));
                    settle(30);
                    step("target key is not copied from the source",
                        nfc_field(lv_screen_active()) &&
                            !strlen(lv_textarea_get_text(nfc_field(lv_screen_active()))));
                    step("cancel restores the source result", nfc_tap_visible("Cancel"));
                    settle(30);
                    step("start a cancellable native read", nfc_tap_visible("Read data"));
                    settle(30);
                    step("start read before Back", nfc_tap_visible("Read data"));
                    os_view_pop();
                    settle(150);
                    step("Back releases the native Ultralight worker",
                        board_nfc_ultralight_status(NULL) == BOARD_NFC_DATA_IDLE);
                    if (type == 2) {
                        for (unsigned outcome = 0; outcome < 3; outcome++) {
                            if (outcome == 1) {
                                setenv("AETHER_NFC_UL_DICT_MISS", "1", 1);
                            }
                            if (outcome == 2) {
                                unsetenv("AETHER_NFC_UL_DICT_MISS");
                                setenv("AETHER_NFC_UL_DICT_PARTIAL", "1", 1);
                            }
                            step("open C dictionary option", nfc_tap_visible("Read data"));
                            settle(30);
                            step("C dictionary button is visible", nfc_control_visible("Try dictionary"));
                            nfc_capture("ultralight-dictionary", wide);
                            step("explicit dictionary search starts", nfc_tap_visible("Try dictionary"));
                            settle(30);
                            board_nfc_ultralight_progress_t before = board_nfc_ultralight_progress();
                            step("search reports its key count",
                                before.searching && before.keys_total == 48 && before.keys_tried);
                            nfc_capture("ultralight-dictionary-progress", wide);
                            os_ui_set_rotation_mode(wide ? 0 : 90);
                            settle(10);
                            os_ui_set_rotation_mode(wide ? 90 : 0);
                            settle(10);
                            step("rotation preserves the dictionary worker",
                                board_nfc_ultralight_progress().keys_tried >= before.keys_tried &&
                                    os_chip_foreground(OS_CHIP_NFC) != NULL);
                            for (unsigned f = 0; f < 200 && !nfc_says("Read another"); f++) {
                                settle(10);
                            }
                            step("dictionary result describes verified authentication",
                                nfc_says(outcome == 1 ? "No dictionary key matched" : "3DES key verified"));
                            step("only a fully read authenticated card is complete",
                                nfc_says(outcome ? "Partial read" : "Complete read"));
                            step("dictionary completion releases NFC",
                                os_chip_foreground(OS_CHIP_NFC) == NULL);
                            nfc_capture(outcome == 1   ? "ultralight-dictionary-miss"
                                        : outcome == 2 ? "ultralight-dictionary-partial"
                                                       : "ultralight-dictionary-found",
                                wide);
                        }
                        unsetenv("AETHER_NFC_UL_DICT_PARTIAL");
                        step("open dictionary before Back", nfc_tap_visible("Read data"));
                        settle(20);
                        step("start dictionary before Back", nfc_tap_visible("Try dictionary"));
                        settle(20);
                        os_view_pop();
                        settle(100);
                        step("Back stops key attempts",
                            board_nfc_ultralight_status(NULL) == BOARD_NFC_DATA_IDLE &&
                                os_chip_foreground(OS_CHIP_NFC) == NULL);
                        step("open dictionary before Home", nfc_tap_visible("Read data"));
                        settle(20);
                        step("start dictionary before Home", nfc_tap_visible("Try dictionary"));
                        settle(20);
                        os_app_home();
                        settle(100);
                        step("Home stops key attempts",
                            board_nfc_ultralight_status(NULL) == BOARD_NFC_DATA_IDLE &&
                                os_chip_foreground(OS_CHIP_NFC) == NULL);
                    }
                    os_app_home();
                    settle(40);
                }
            }
        }
        printf("nfc Ultralight: %d failures\n", s_story_fail);
        return s_story_fail ? 1 : 0;
    }
    if (getenv("AETHER_NFC_MAGIC_UI")) {
        setenv("AETHER_KEYBOARD", "1", 1);
        unsetenv("AETHER_NFC");
        unsetenv("AETHER_NFC_CLASSIC");
        os_ui_set_keyboard_landscape(false);
        mkdir("/sdcard/nfc", 0777);
        board_nfc_tag_t source = {.kind = BOARD_NFC_A,
            .type = BOARD_NFC_T_CLASSIC,
            .uid_len = 4,
            .uid = {0x11, 0x22, 0x33, 0x44},
            .atqa = 4,
            .sak = 8,
            .blocks = 64,
            .block_size = 16,
            .key_a_mask = 0xffff,
            .key_b_mask = 0xffff,
            .valid_blocks = {UINT64_MAX}};
        uint8_t source_data[1024] = {0};
        memcpy(source_data, source.uid, 4);
        source_data[4] = 0x44;
        source_data[5] = 8;
        source_data[6] = 4;
        for (unsigned sector = 0; sector < 16; sector++) {
            unsigned block = sector * 4 + 3;
            memset(source_data + block * 16, 255, 16);
            source_data[block * 16 + 7] = 7;
            source_data[block * 16 + 8] = 0x80;
            source_data[block * 16 + 9] = 0x69;
        }
        step("seed a complete independently laid-out Classic source",
            nfc_file_save("/sdcard/nfc/11223344.nfc", &source, source_data, sizeof source_data));
        FILE *name = fopen("/sdcard/nfc/11223344.nfc.name", "wb");
        if (name) {
            fputs("Magic source", name);
            fclose(name);
        }
        const char *generations[] = {"gen1a", "gen1b", "gen2", "possible", "gen4"};
        int languages = getenv("AETHER_NFC_MAGIC_LANGUAGES") ? OS_LANG_COUNT : 1;
        for (int lang = 0; lang < languages; lang++) {
            for (int wide = 0; wide < 2; wide++) {
                os_i18n_set_lang((os_lang_t)lang);
                os_ui_set_rotation_mode(wide ? 90 : 0);
                for (unsigned kind = languages > 1 ? 3 : 0; kind < (languages > 1 ? 4 : 5); kind++) {
                    os_app_home();
                    os_app_open("nfc");
                    settle(50);
                    step("open saved source library", nfc_tap_visible("Saved"));
                    settle(30);
                    step("select a complete source", nfc_tap_visible("Magic source"));
                    settle(30);
                    if (wide) {
                        step("open full source details", nfc_tap_visible("Open card"));
                        settle(30);
                    }
                    step(
                        "the separate magic clone action is visible", nfc_tap_visible("Clone to magic card"));
                    settle(30);
                    step("magic preparation is visible", nfc_says("Prepare the target"));
                    lv_obj_t *field = nfc_field(lv_screen_active());
                    step("Gen4 uses an exact hex-key field", field && lv_textarea_get_max_length(field) == 8);
                    if (field) {
                        lv_textarea_set_text(field, "zz");
                    }
                    step("invalid hex is rejected before detection", nfc_tap_visible("Detect target"));
                    settle(20);
                    step("bad password is explained", nfc_says("Enter exactly 8 hexadecimal characters."));
                    if (field) {
                        lv_textarea_set_text(field, "00000000");
                    }
                    nfc_capture("magic-prepare", wide);
                    setenv("AETHER_NFC_MAGIC", generations[kind], 1);
                    step("detect target responds to its label", nfc_tap_visible("Detect target"));
                    for (unsigned f = 0; f < 150 && !nfc_says("Target detected"); f++) {
                        settle(10);
                    }
                    step("target identity requires a separate clone action",
                        nfc_says("Target detected") && says("01:02:03:04"));
                    step("prepared target releases its chip claim", os_chip_foreground(OS_CHIP_NFC) == NULL);
                    if (kind == 3) {
                        step("tentative Gen2 identity is explicit",
                            nfc_says("Possible Gen2. This card does not prove that its UID is writable."));
                    }
                    nfc_capture("magic-ready", wide);
                    step("explicitly clone the prepared target", nfc_tap_visible("Clone"));
                    step("cloning claims the NFC reader", os_chip_foreground(OS_CHIP_NFC) != NULL);
                    for (unsigned f = 0; f < 180 && !nfc_says("Verified copy"); f++) {
                        settle(10);
                    }
                    step("completed clone releases its chip claim", os_chip_foreground(OS_CHIP_NFC) == NULL);
                    step("a fully verified copy has its own result", nfc_says("Verified copy"));
                    nfc_capture("magic-done", wide);
                    board_nfc_tag_t check;
                    uint8_t memory[1024];
                    size_t length = 0;
                    step("cloning preserves the selected source file",
                        nfc_file_load("/sdcard/nfc/11223344.nfc", &check, memory, sizeof memory, &length) &&
                            length == 1024 && !memcmp(memory, source_data, 1024));
                    if (kind == 4 || languages > 1) {
                        step("prepare another destination", nfc_tap_visible("Another target"));
                        settle(30);
                        step("restart target detection", nfc_tap_visible("Detect target"));
                        for (unsigned f = 0; f < 150 && !nfc_says("Target detected"); f++) {
                            settle(10);
                        }
                        setenv("AETHER_NFC_MAGIC_PARTIAL", "1", 1);
                        step("start partial-copy case", nfc_tap_visible("Clone"));
                        for (unsigned f = 0;
                            f < 180 && !nfc_says("Incomplete copy. The target may contain changes."); f++) {
                            settle(10);
                        }
                        step("partial copying never reports success",
                            nfc_says("Incomplete copy. The target may contain changes.") &&
                                !nfc_says("Verified copy"));
                        unsetenv("AETHER_NFC_MAGIC_PARTIAL");
                        nfc_capture("magic-partial", wide);
                        step("leave a partial result", nfc_tap_visible("Another target"));
                        settle(30);
                        step("start a cancellable detection", nfc_tap_visible("Detect target"));
                        step("Stop cancels queued or active detection", nfc_tap_visible("Stop"));
                        settle(120);
                        step("cancellation returns to preparation", nfc_says("Prepare the target"));
                        step("restart after Stop", nfc_tap_visible("Detect target"));
                        os_view_pop();
                        settle(150);
                        step("Back keeps the selected source and cancels hardware",
                            !strcmp(os_app_current(), "nfc") && !nfc_says("Detecting the target"));
                        step("open cloning after Back", nfc_tap_visible("Clone to magic card"));
                        settle(30);
                        step("restart before Home", nfc_tap_visible("Detect target"));
                        os_app_home();
                        settle(150);
                        step("Home cancels magic and releases the reader",
                            !strcmp(os_app_current(), "launcher") &&
                                board_nfc_magic_progress().state != BOARD_NFC_MAGIC_WRITING);
                    }
                }
            }
        }
        printf("nfc magic: %d failures\n", s_story_fail);
        return s_story_fail ? 1 : 0;
    }
    if (getenv("AETHER_NFC_ADVANCED")) {
        setenv("AETHER_KEYBOARD", "1", 1);
        os_ui_set_keyboard_landscape(false);
        for (int lang = 0;
            lang < ((getenv("AETHER_NFC_ADVANCED_LANGUAGES") && *getenv("AETHER_NFC_ADVANCED_LANGUAGES"))
                           ? OS_LANG_COUNT
                           : 1);
            lang++) {
            os_i18n_set_lang((os_lang_t)lang);
            for (int wide = 0; wide < 2; wide++) {
                os_ui_set_rotation_mode(wide ? 90 : 0);
                for (int kind = 0; kind < 2; kind++) {
                    char fixture[512];
                    snprintf(fixture, sizeof fixture, "%s/%s.nfc", getenv("AETHER_NFC_FIXTURES"),
                        kind ? "type4-ndef-records" : "desfire-public");
                    setenv("AETHER_NFC_TYPE4_FILE", fixture, 1);
                    setenv("AETHER_NFC", kind ? "04112233445577" : "04112233445566", 1);
                    unsetenv("AETHER_NFC_CLASSIC");
                    os_app_open("nfc");
                    settle(120);
                    step("public-content action is visible and responds to a real tap",
                        nfc_tap_visible("Read public content"));
                    for (int f = 0; f < 250 && !nfc_says("Applications and content"); f++) {
                        settle(20);
                    }
                    step("Type-4 public read reaches a content result", nfc_says("Applications and content"));
                    char counts[128];
                    snprintf(counts, sizeof counts, nfc_word("%d / %d files read"), 1, kind ? 1 : 2);
                    lv_obj_t *count_label = find_by_text(lv_screen_active(), counts);
                    step("content summary counts are fully visible", nfc_fully_visible(count_label));
                    if (!kind) {
                        step("protected-content warning is fully visible",
                            nfc_fully_visible(find_by_text(lv_screen_active(),
                                nfc_word("Some content requires a key or could not be read."))));
                    }
                    nfc_capture(kind ? "ndef-result" : "desfire-result", wide);
                    step("open structured content", nfc_tap_visible("View memory"));
                    settle(50);
                    step("the first file's physical bytes are visible",
                        says(kind ? "91 01 05 54" : "DE AD BE EF"));
                    if (kind) {
                        step("text and expanded URL are visible in the memory view",
                            nfc_fully_visible(find_by_text(lv_screen_active(), "Hi")) &&
                                nfc_fully_visible(find_by_text(lv_screen_active(), "https://example.org")));
                    } else {
                        if (wide) {
                            step("landscape content has no page buttons",
                                !nfc_control_visible("Next") && !nfc_control_visible("Previous"));
                            nfc_check_scrolls(lv_screen_active());
                            step("all DESFire files share the continuous view",
                                nfc_says("Some content requires a key or could not be read."));
                        } else {
                            step("advance to a protected DESFire file", nfc_tap_visible("Next"));
                            settle(30);
                            step("protected content is explicit",
                                nfc_says("Some content requires a key or could not be read."));
                            step("return to the first DESFire file", nfc_tap_visible("Previous"));
                            settle(30);
                        }
                    }
                    nfc_capture(kind ? "ndef-content" : "desfire-content", wide);
                    step("leave structured content", nfc_tap_visible("Done"));
                    settle(30);
                    step("save a native NFC document", nfc_save_as(kind ? "NDEF test" : "DESFire test"));
                    settle(50);
                    char path[160];
                    snprintf(
                        path, sizeof path, "/sdcard/nfc/%s.nfc", kind ? "04112233445577" : "04112233445566");
                    board_nfc_tag_t tag;
                    size_t length = 0;
                    step("saved native document retains content and protocol",
                        nfc_file_load(path, &tag, NULL, NFC_DUMP_MAX, &length) &&
                            tag.type == (kind ? BOARD_NFC_T_TYPE4 : BOARD_NFC_T_DESFIRE) &&
                            tag.files == (kind ? 1 : 2));
                    os_app_home();
                    settle(30);
                    unsetenv("AETHER_NFC_TYPE4_FILE");
                }
                setenv("AETHER_NFC_CLASSIC", "1k", 1);
                setenv("AETHER_NFC", "A1B2C3D4", 1);
                unsetenv("AETHER_NFC_COMPLETE");
                os_app_open("nfc");
                settle(120);
                step("recovery is reachable from a discovered Classic", nfc_tap_visible("Recover keys"));
                for (int f = 0; f < 220 && !nfc_calculating(); f++) {
                    settle(10);
                }
                step("recovery exposes its calculation phase", nfc_calculating());
                nfc_capture("recovery-calculation", wide);
                step("Stop cancels key calculation", nfc_tap_visible("Stop"));
                settle(50);
                step("recovery can restart after cancellation", nfc_tap_visible("Recover keys"));
                char verified[128];
                snprintf(verified, sizeof verified, nfc_word("%d new keys verified"), 2);
                for (int f = 0; f < 500 && !says(verified); f++) {
                    settle(10);
                }
                step("only verified new keys are reported", says(verified));
                nfc_capture("recovery-result", wide);
                os_app_home();
                settle(30);
                setenv("AETHER_NFC_RECOVERY_EXTERNAL", "1", 1);
                os_app_open("nfc");
                settle(120);
                step("start recovery requiring an external calculation", nfc_tap_visible("Recover keys"));
                for (int f = 0; f < 500 && !nfc_says("Some keys need an external calculation. Captured "
                                                     "responses are saved on the microSD.");
                    f++) {
                    settle(10);
                }
                step("capture and completed key recovery stay distinct",
                    nfc_says("Some keys need an external calculation. Captured responses are saved on the "
                             "microSD.") &&
                        nfc_says("Partial read"));
                nfc_capture("recovery-external", wide);
                os_app_home();
                settle(30);
                unsetenv("AETHER_NFC_RECOVERY_EXTERNAL");
            }
        }
        printf("nfc advanced: %d failures\n", s_story_fail);
        return s_story_fail;
    }
    if (getenv("AETHER_NFC_SCROLL")) {
        setenv("AETHER_KEYBOARD", "1", 1);
        setenv("AETHER_NFC", "04F53EC2F10F90", 1);
        setenv("AETHER_NFC_CLASSIC", "1k", 1);
        os_ui_set_keyboard_landscape(false);
        board_nfc_tag_t tag = {.kind = BOARD_NFC_A,
            .type = BOARD_NFC_T_CLASSIC,
            .uid_len = 7,
            .uid = {0x04, 0xf5, 0x3e, 0xc2, 0xf1, 0x0f, 0x90},
            .atqa = 0x44,
            .sak = 8,
            .blocks = 64,
            .block_size = 16,
            .key_a_mask = 0xffff,
            .key_b_mask = 0xffff,
            .valid_blocks = {UINT64_MAX}};
        uint8_t memory[1024] = {0};
        mkdir("/sdcard/nfc", 0777);
        for (int i = 0; i < 12; i++) {
            char file[128];
            snprintf(file, sizeof file, "/sdcard/nfc/04F53EC2F10F%02X.nfc", 0x90 + i);
            tag.uid[6] = (uint8_t)(0x90 + i);
            step("seed a card for the scrollable library", nfc_file_save(file, &tag, memory, sizeof memory));
            strncat(file, ".name", sizeof file - strlen(file) - 1);
            FILE *name = fopen(file, "wb");
            if (name) {
                fputs(i ? "WWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWW" : "Murcia", name);
                fclose(name);
            }
        }
        for (int wide = 0; wide < 2; wide++) {
            os_ui_set_rotation_mode(wide ? 90 : 0);
            os_app_open("nfc");
            settle(80);
            step("open the populated card library", click_text("Saved"));
            settle(40);
            nfc_check_scrolls(lv_screen_active());
            nfc_capture("scroll-library", wide);
            step("select the photo's named Classic card", nfc_tap_visible("Murcia"));
            if (wide) {
                step("open its full card detail", nfc_tap_visible("Open card"));
            }
            nfc_check_scrolls(lv_screen_active());
            step("open memory for the photo's card", nfc_tap_visible("View memory"));
            settle(40);
            step("page controls follow orientation",
                wide ? (!nfc_control_visible("Previous") && !nfc_control_visible("Next"))
                     : (nfc_control_visible("Previous") && nfc_control_visible("Next")));
            step("Done stays fully visible", nfc_control_visible("Done"));
            nfc_capture("scroll-memory", wide);
            nfc_check_scrolls(lv_screen_active());
            if (wide) {
                lv_obj_t *list = nfc_memory_scroll(lv_screen_active(), "0000  ");
                step("continuous memory responds to a real drag", list && nfc_drag_scroll(list, false));
                if (list) {
                    step("memory mounts a bounded visible window", lv_obj_get_child_count(list) < 40);
                    lv_obj_scroll_to_y(
                        list, lv_obj_get_scroll_y(list) + lv_obj_get_scroll_bottom(list), LV_ANIM_OFF);
                    settle(30);
                    step("last physical bytes are reachable without page buttons", says("03F8"));
                    step("scrolling to the end keeps the window bounded", lv_obj_get_child_count(list) < 40);
                    os_ui_set_rotation_mode(0);
                    settle(30);
                    step("portrait rotation preserves the selected memory page",
                        nfc_control_visible("Previous") && nfc_control_visible("Next") && says("03C0"));
                    os_ui_set_rotation_mode(90);
                    settle(30);
                    step("landscape rotation restores the final bytes",
                        says("03F8") && !nfc_control_visible("Next"));
                    list = nfc_memory_scroll(lv_screen_active(), "03F8");
                    step("the memory scroll survives rotation", list != NULL);
                    if (list) {
                        lv_obj_scroll_to_y(list, 0, LV_ANIM_OFF);
                    }
                    settle(20);
                }
            } else {
                step("Next responds to a real tap", nfc_tap_visible("Next"));
                step("the next physical memory page is shown", says("0040"));
                step("Previous responds to a real tap", nfc_tap_visible("Previous"));
                step("the first memory page is restored", says("0000"));
            }
            step("Done responds to a real tap", nfc_tap_visible("Done"));
            step("rename can stress a long human name", click_text("Rename"));
            settle(30);
            lv_obj_t *field = nfc_field(lv_screen_active());
            if (field) {
                lv_textarea_set_text(field, "WWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWW");
                os_input_focus(field);
            }
            settle(40);
            step("the long name uses a horizontal input viewport", field && lv_obj_is_scrollable(field));
            if (field) {
                lv_textarea_set_cursor_pos(field, 0);
                settle(20);
                step("the name field scrolls with a finger", nfc_drag_scroll(field, true));
            }
            step("save the long name", nfc_tap_visible("Save"));
            settle(40);
            nfc_check_scrolls(lv_screen_active());
            step("long-name memory opens", click_text("View memory"));
            settle(40);
            nfc_check_scrolls(lv_screen_active());
            nfc_capture("scroll-long-name", wide);
            step("long-name memory still exposes Done", nfc_tap_visible("Done"));
            step("write has a reachable action", click_text("Write"));
            settle(60);
            nfc_check_scrolls(lv_screen_active());
            nfc_capture("scroll-write", wide);
            step("leave the write screen", click_text("Done"));
            settle(40);
            step("emulation has a reachable action", click_text("Emulate"));
            settle(60);
            nfc_check_scrolls(lv_screen_active());
            nfc_capture("scroll-emulate", wide);
            step("leave emulation", click_text("Stop"));
            settle(40);
            step("return to discovery with the saved long name", click_text("Read"));
            settle(80);
            nfc_check_scrolls(lv_screen_active());
            step("open technical details", click_text("Details"));
            settle(40);
            nfc_check_scrolls(lv_screen_active());
            nfc_capture("scroll-details", wide);
            lv_obj_t *done = nfc_button_label(lv_screen_active(), nfc_word("Done"));
            if (done) {
                lv_obj_scroll_to_view(lv_obj_get_parent(done), LV_ANIM_OFF);
            }
            settle(20);
            step("technical details scroll exposes Done", nfc_tap_visible("Done"));
            os_app_home();
            /* Restore the short name so both orientations start with the photo. */
            FILE *name = fopen("/sdcard/nfc/04F53EC2F10F90.nfc.name", "wb");
            if (name) {
                fputs("Murcia", name);
                fclose(name);
            }
        }
        printf("nfc scroll: %d failures\n", s_story_fail);
        return s_story_fail ? 1 : 0;
    }
    if (getenv("AETHER_NFC_LANGUAGES")) {
        const char *save[] = {"Save", "Guardar", "Enregistrer", "Speichern", "Salva", "Guardar"};
        const char *cancel[] = {"Cancel", "Cancelar", "Annuler", "Abbrechen", "Annulla", "Cancelar"};
        const char *saved[] = {"Saved", "Guardadas", "Enregistrées", "Gespeichert", "Salvate", "Guardadas"};
        setenv("AETHER_KEYBOARD", "1", 1);
        setenv("AETHER_NFC", "04A22B5C318000", 1);
        os_ui_set_keyboard_landscape(false);
        for (int lang = 0; lang < OS_LANG_COUNT; lang++) {
            for (int orientation = 0; orientation < 2; orientation++) {
                os_i18n_set_lang((os_lang_t)lang);
                os_ui_set_rotation_mode(orientation ? 90 : 0);
                os_app_home();
                os_app_open("nfc");
                settle(80);
                nfc_capture("translated-card", orientation);
                step("translated Save opens", click_text(save[lang]));
                settle(30);
                lv_obj_t *field = nfc_field(lv_screen_active());
                step("translated name field exists", field != NULL);
                if (field) {
                    lv_textarea_set_text(field, "Café");
                    os_input_focus(field);
                }
                settle(50);
                nfc_capture("translated-name", orientation);
                step("translated Cancel remains available", click_text(cancel[lang]));
                settle(30);
                step("translated Saved opens", click_text(saved[lang]));
                settle(30);
                nfc_capture("translated-saved", orientation);
            }
        }
        printf("nfc languages: %d failures\n", s_story_fail);
        return s_story_fail ? 1 : 0;
    }
    if (getenv("AETHER_NFC_CLASSIC_CAPACITIES")) {
        setenv("AETHER_KEYBOARD", "1", 1);
        setenv("AETHER_NFC_COMPLETE", "1", 1);
        const char *types[] = {"mini", "1k", "4k"};
        const char *uids[] = {"11223344", "11223345", "11223346"};
        const unsigned sectors[] = {5, 16, 40}, blocks[] = {20, 64, 256};
        for (int wide = 0; wide < 2; wide++) {
            for (unsigned type = 0; type < 3; type++) {
                os_ui_set_rotation_mode(wide ? 90 : 0);
                setenv("AETHER_NFC", uids[type], 1);
                setenv("AETHER_NFC_CLASSIC", types[type], 1);
                os_app_open("nfc");
                settle(100);
                step("Classic capacity read starts", click_text("Read data"));
                char result[64];
                snprintf(result, sizeof result, "%u / %u sectors opened", sectors[type], sectors[type]);
                uint32_t until = lv_tick_get() + 15000;
                while (!says(result) && (int32_t)(until - lv_tick_get()) > 0) {
                    settle(30);
                }
                step("all sectors of the selected Classic layout are shown", says(result));
                if (type == 0) {
                    int timeout = os_power_screen_timeout();
                    os_power_set_screen_timeout(1);
                    os_power_wake_unlock();
                    settle(650);
                    step("read result remains awake", os_power_screen_is_on());
                    os_power_wake_lock();
                    os_power_set_screen_timeout(timeout);
                }
                if (type == 2) {
                    lv_obj_t *first = find_by_text(lv_screen_active(), "00  Opened");
                    lv_obj_t *scroll = first ? lv_obj_get_parent(first) : NULL;
                    step("4K sector list exists", scroll != NULL);
                    if (scroll) {
                        lv_area_t area;
                        lv_obj_get_coords(scroll, &area);
                        int x = (area.x1 + area.x2) / 2, y = area.y2 - 24;
                        os_ui_sim_touch(x, y, true);
                        settle(10);
                        for (int step_y = 1; step_y <= 10; step_y++) {
                            os_ui_sim_touch(x, y - step_y * 12, true);
                            settle(5);
                        }
                        os_ui_sim_touch(x, y - 120, false);
                        settle(50);
                        step("a real finger drag scrolls the sector list", lv_obj_get_scroll_y(scroll) > 0);
                    }
                }
                step("Classic result can be saved", nfc_save_as("Classic test"));
                settle(30);
                char path[128];
                snprintf(path, sizeof path, "/sdcard/nfc/%s.nfc", uids[type]);
                board_nfc_tag_t stored_tag;
                size_t stored_len = 0;
                bool stored = nfc_file_load(path, &stored_tag, NULL, NFC_DUMP_MAX, &stored_len);
                step("saved Classic geometry has the full physical payload",
                    stored && stored_tag.blocks == blocks[type] && stored_len == (size_t)blocks[type] * 16);
                step("open saved Classic card", click_text("Classic test"));
                settle(50);
                step("known Classic blocks expose restoration", says("Write"));
                step("saved Classic restore opens", click_text("Write"));
                settle(50);
                setenv("AETHER_NFC", "A1B2C3D4", 1);
                step("Read leaves the pending restore", click_text("Read"));
                settle(100);
                step("the pending writer is cancelled before discovery", says("A1:B2:C3:D4"));
                step("return to the saved Classic cards", click_text("Saved"));
                settle(50);
                step("select the saved Classic card", click_text("Classic test"));
                settle(50);
                step("Classic emulation opens", click_text("Emulate"));
                settle(100);
                step("emulation status is active",
                    os_chip_foreground(OS_CHIP_NFC) != NULL && says("Hold the device to a reader"));
                if (getenv("AETHER_NFC_SHOTS")) {
                    char shot[512];
                    snprintf(shot, sizeof shot, "%s/classic-%s-%s-%s-%s.bmp", getenv("AETHER_NFC_SHOTS"),
                        types[type],
                        air                                                    ? "air"
                        : board_info()->target == BOARD_TARGET_T_DISPLAY_P4_V2 ? "v2"
                                                                               : "v1",
                        getenv("AETHER_PANEL"), wide ? "landscape" : "portrait");
                    lv_obj_invalidate(lv_screen_active());
                    lv_refr_now(NULL);
                    step("Classic emulation snapshot written", os_ui_sim_screenshot(shot));
                }
                os_app_home();
                settle(50);
                remove(path);
            }
        }
        setenv("AETHER_NFC_UNREAD_BLOCK", "1", 1);
        setenv("AETHER_NFC_CLASSIC", "mini", 1);
        setenv("AETHER_NFC", "AABBCCDD", 1);
        os_app_open("nfc");
        settle(100);
        step("read the all-keys/unread-block fixture", click_text("Read data"));
        uint32_t until = lv_tick_get() + 6000;
        while (!says("5 / 5 sectors opened") && (int32_t)(until - lv_tick_get()) > 0) {
            settle(30);
        }
        step("found keys do not turn an unread block into a complete read",
            says("Partial read") && !says("Complete read"));
        step("unread block is visible in memory", click_text("View memory") && says("--"));
        os_app_home();
        unsetenv("AETHER_NFC_UNREAD_BLOCK");
        printf("nfc classic: %d failures\n", s_story_fail);
        return s_story_fail ? 1 : 0;
    }
    if (getenv("AETHER_NFC_CANCEL_ONLY")) {
        setenv("AETHER_KEYBOARD", "1", 1);
        setenv("AETHER_NFC", "04A22B5C318000", 1);
        setenv("AETHER_NFC_CLASSIC", "1", 1);
        setenv("AETHER_NFC_STOP_DELAY", "1", 1);
        for (int wide = 0; wide < 2; wide++) {
            os_ui_set_rotation_mode(wide ? 90 : 0);
            os_app_open("nfc");
            settle(100);
            step("start a Classic data read", click_text("Read data"));
            step("dictionary progress is visible", says("Reading data"));
            os_view_pop();
            settle(250);
            step("Back stops the read and returns to the card",
                !strcmp(os_app_current(), "nfc") && says("Read data"));
            os_app_open("nfc");
            settle(100);
            step("NFC can reopen after cancelled data read", !strcmp(os_app_current(), "nfc"));
            uint32_t ready = lv_tick_get() + 3000;
            while (!says("04:A2:2B:5C:31:80:00") && (int32_t)(ready - lv_tick_get()) > 0) {
                settle(30);
            }
            step("discovery resumes after delayed reader cleanup", says("04:A2:2B:5C:31:80:00"));
            step("restart the Classic data read", click_text("Read data"));
            os_app_home();
            settle(250);
            step("Home also cancels the read safely", !strcmp(os_app_current(), "launcher"));
            os_app_open("nfc");
            settle(100);
            step("NFC reopens after Home during a data read", !strcmp(os_app_current(), "nfc"));
            ready = lv_tick_get() + 3000;
            while (!says("04:A2:2B:5C:31:80:00") && (int32_t)(ready - lv_tick_get()) > 0) {
                settle(30);
            }
            step("Home cancellation also resumes discovery", says("04:A2:2B:5C:31:80:00"));
            step("a data read can be stopped in place", click_text("Read data") && click_text("Stop"));
            setenv("AETHER_NFC", "04A22B5C318001", 1);
            ready = lv_tick_get() + 3000;
            while (!says("04:A2:2B:5C:31:80:01") && (int32_t)(ready - lv_tick_get()) > 0) {
                settle(30);
            }
            step("Stop resumes discovery of a different card", says("04:A2:2B:5C:31:80:01"));
            setenv("AETHER_NFC", "04A22B5C318000", 1);
            os_app_home();
            settle(100);
        }
        printf("nfc cancel: %d failures\n", s_story_fail);
        return s_story_fail ? 1 : 0;
    }
    const os_app_t *nfc = os_app_find("nfc");
    step("NFC requires the accessory only on V1/V2", nfc && nfc->needs_keyboard == !air);
    step("the OS owns the microSD gate", nfc && nfc->needs_sd);
    const char *sd_env = getenv("AETHER_SIM_SD");
    char sd_path[512];
    snprintf(sd_path, sizeof sd_path, "%s", sd_env ? sd_env : "");
    setenv("AETHER_KEYBOARD", "1", 1);
    setenv("AETHER_SIM_SD", "/nonexistent-nfc-card", 1);
    os_app_home();
    os_app_open("nfc");
    step("NFC refuses to open without microSD", !strcmp(os_app_current(), "launcher"));
    if (sd_path[0]) {
        setenv("AETHER_SIM_SD", sd_path, 1);
    } else {
        unsetenv("AETHER_SIM_SD");
    }
    os_ui_set_keyboard_landscape(false);
    unsetenv("AETHER_KEYBOARD");
    os_app_home();
    settle(700);
    step("NFC visibility without keyboard follows the fitted reader",
        (launcher_test_tile("nfc") != NULL) == air);
    step("every board's radio apps are on Home",
        launcher_test_tile("subghz") != NULL && launcher_test_tile("espectro") != NULL);
    os_app_open("nfc");
    settle(100);
    step("onboard NFC opens without keyboard; accessory NFC stays gated",
        (!strcmp(os_app_current(), "nfc")) == air);
    os_app_home();

    for (int wide = 0; wide < 2; ++wide) {
        if (!air) {
            setenv("AETHER_KEYBOARD", "1", 1);
        }
        os_ui_set_rotation_mode(wide ? 90 : 0);
        os_app_home();
        settle(700);
        lv_obj_t *label = launcher_test_label(lv_screen_active(), os_app_name(nfc));
        step("NFC tile is visible with its required hardware", label != NULL);
        if (!label) {
            continue;
        }
        lv_area_t bounds;
        lv_obj_get_coords(label, &bounds);
        tap((bounds.x1 + bounds.x2) / 2, (bounds.y1 + bounds.y2) / 2, 100);
        settle(100);
        step("tapping the NFC label opens the app", !strcmp(os_app_current(), "nfc"));
        if (getenv("AETHER_NFC_SHOTS")) {
            char file[512];
            snprintf(file, sizeof file, "%s/nfc-%s-%s-%s.bmp", getenv("AETHER_NFC_SHOTS"),
                air                                                    ? "air"
                : board_info()->target == BOARD_TARGET_T_DISPLAY_P4_V2 ? "v2"
                                                                       : "v1",
                getenv("AETHER_PANEL"), wide ? "landscape" : "portrait");
            lv_obj_invalidate(lv_screen_active());
            lv_refr_now(NULL);
            step("NFC snapshot written", os_ui_sim_screenshot(file));
        }
        setenv("AETHER_NFC", "04A22B5C318000", 1);
        os_app_home();
        os_app_open("nfc");
        settle(100);
        step("NTAG fixture exposes a restore action", says("Write"));
        board_nfc_tag_t public_tag;
        uint8_t public_bytes[180];
        size_t public_size = 0;
        public_size = board_nfc_read_dump(public_bytes, sizeof public_bytes);
        memset(&public_tag, 0, sizeof public_tag);
        public_tag.kind = BOARD_NFC_A;
        public_tag.type = BOARD_NFC_T_ULTRALIGHT;
        public_tag.uid_len = 7;
        public_tag.blocks = 45;
        public_tag.block_size = 4;
        const uint8_t public_version[] = {0, 4, 4, 2, 1, 0, 15, 3};
        memcpy(public_tag.version, public_version, 8);
        step("discovery exposes user memory without claiming secret pages",
            public_size == 172 && nfc_card_writable(&public_tag, public_size) &&
                !nfc_card_memory_emulatable(&public_tag, public_size));
        nfc_capture("card", wide);
        step("save opens the optional name form", click_text(nfc_word("Save")));
        settle(30);
        lv_obj_t *field = nfc_field(lv_screen_active());
        step("name input exists", field != NULL);
        if (field) {
            lv_textarea_set_text(field, "Llave café");
            os_input_focus(field);
        }
        settle(50);
        nfc_capture("name", wide);
        os_ui_set_rotation_mode(wide ? 0 : 90);
        settle(100);
        field = nfc_field(lv_screen_active());
        step(
            "rotation preserves the name draft", field && !strcmp(lv_textarea_get_text(field), "Llave café"));
        os_ui_set_rotation_mode(wide ? 90 : 0);
        settle(100);
        step("named card saves", click_text(nfc_word("Save")));
        settle(100);
        step("library displays the custom name", says("Llave café"));
        nfc_capture("saved", wide);
        step("card opens by its visible name", click_text("Llave café"));
        settle(50);
        if (wide) {
            step("open selected card details", click_text("Open card"));
            settle(50);
        }
        step("rename is reachable", click_text("Rename"));
        settle(30);
        field = nfc_field(lv_screen_active());
        if (field) {
            lv_textarea_set_text(field, "Taller");
        }
        step("rename saves", click_text(nfc_word("Save")));
        settle(50);
        step("renamed card title is visible", says("Taller"));
        step("rename can be cancelled", click_text("Rename"));
        settle(30);
        field = nfc_field(lv_screen_active());
        if (field) {
            lv_textarea_set_text(field, "Discarded");
        }
        step("cancel keeps the saved name", click_text("Cancel") && says("Taller") && !says("Discarded"));
        nfc_capture("file", wide);
        step("memory opens", click_text("View memory"));
        settle(50);
        nfc_capture("memory", wide);
        step("memory returns to its card", click_text("Done"));
        settle(50);
        os_app_home();
        os_app_open("nfc");
        settle(100);
        step("library reopens", click_text("Saved"));
        settle(50);
        step("name persists across app reload", click_text("Taller"));
        settle(50);
        step("plain Emulate action opens", click_text("Emulate"));
        settle(100);
        nfc_capture("emulate", wide);
        os_ui_set_rotation_mode(wide ? 0 : 90);
        settle(100);
        step("rotation preserves the emulated card",
            says("Taller") && os_chip_foreground(OS_CHIP_NFC) != NULL);
        os_ui_set_rotation_mode(wide ? 90 : 0);
        settle(100);
        step("active NFC is published", os_chip_foreground(OS_CHIP_NFC) != NULL);
        os_notify_open_shade();
        settle(50);
        nfc_capture("control", wide);
        step("centre carries no activity card", find_by_text(lv_layer_top(), "Stop") == NULL);
        os_notify_toggle_shade();
        settle(50);
        step("the app stops its own emulation", click_text("Stop"));
        settle(50);
        step("stopping releases the reader", os_chip_foreground(OS_CHIP_NFC) == NULL);
        step("return to reading", click_text("Read"));
        settle(100);
        setenv("AETHER_NFC_WRITE_PARTIAL", "1", 1);
        step("restore opens", click_text("Write"));
        settle(30);
        step("restore starts with public target access", click_text("Write"));
        settle(200);
        step("partial restore is explicit and never says Written",
            says("Partially written") && !find_by_text(lv_screen_active(), "Written"));
        if (getenv("AETHER_NFC_SHOTS")) {
            char file[512];
            snprintf(file, sizeof file, "%s/partial-%s-%s-%s.bmp", getenv("AETHER_NFC_SHOTS"),
                air                                                    ? "air"
                : board_info()->target == BOARD_TARGET_T_DISPLAY_P4_V2 ? "v2"
                                                                       : "v1",
                getenv("AETHER_PANEL"), wide ? "landscape" : "portrait");
            lv_obj_invalidate(lv_screen_active());
            lv_refr_now(NULL);
            step("partial restore snapshot written", os_ui_sim_screenshot(file));
        }
        unsetenv("AETHER_NFC_WRITE_PARTIAL");
        step("return from restore", click_text("Done"));
        settle(50);
        step("return to the library for deletion", click_text("Saved"));
        settle(50);
        step("select the named card for deletion", click_text("Taller"));
        settle(50);
        if (wide) {
            step("open deletion details", click_text("Open card"));
            settle(50);
        }
        step("delete requires confirmation", click_text("Delete"));
        settle(30);
        step("delete dialog does not show stale operation status", !says("Partially written"));
        nfc_capture("delete", wide);
        step("delete can be cancelled", click_text("Cancel") && says("Taller"));
        step("delete card after confirmation", click_text("Delete") && click_text("Delete"));
        settle(50);
        step("deletion removes the payload and its name",
            access("/sdcard/nfc/04A22B5C318000.nfc", F_OK) != 0 &&
                access("/sdcard/nfc/04A22B5C318000.nfc.name", F_OK) != 0);
        step("read again after deletion", click_text("Read"));
        settle(100);
        /* A file where the folder goes: an occupied name alone is no failure,
         * because the capture takes the next free one. */
        rename("/sdcard/nfc", "/sdcard/nfc.away");
        FILE *in_the_way = fopen("/sdcard/nfc", "w");
        if (in_the_way) {
            fclose(in_the_way);
        }
        step("save failure is reported", nfc_save_as("Test") && says("Could not save"));
        remove("/sdcard/nfc");
        rename("/sdcard/nfc.away", "/sdcard/nfc");
        os_app_home();
        setenv("AETHER_NFC_CLASSIC", "1", 1);
        os_app_open("nfc");
        settle(100);
        step("UID emulation opens", click_text("Emulate"));
        settle(100);
        step("emulation keeps a plain label and active status",
            !says("UID only") && os_chip_foreground(OS_CHIP_NFC) != NULL);
        unsetenv("AETHER_NFC_CLASSIC");
        unsetenv("AETHER_NFC");
        unsetenv("AETHER_KEYBOARD");
        settle(700);
        step("removing keyboard closes only accessory NFC",
            !strcmp(os_app_current(), air ? "nfc" : "launcher"));
        os_app_home();
        settle(100);
    }
    printf("nfc: %d failures\n", s_story_fail);
    return s_story_fail ? 1 : 0;
}
