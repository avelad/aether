/* First-boot integration: real production widgets, isolated NVS per process.
 * The runner kills/restarts processes at each checkpoint to verify recovery. */
#define W_COUNT      SETUP_W_COUNT
#define W_STR        SETUP_W_STR
#define W_SAVE_ERROR SETUP_W_SAVE_ERROR
#include "os_setup_i18n_W.inc"
#undef W_COUNT
#undef W_STR
#undef W_SAVE_ERROR
#define M_COUNT SETUP_M_COUNT
#define M_STR   SETUP_M_STR
#define M_SKIP  SETUP_M_SKIP
#include "os_magcal_i18n_M.inc"
#undef M_COUNT
#undef M_STR
#undef M_SKIP
#include "os_modal.h"

static const char *setup_w(int id)
{
    return SETUP_W_STR[os_i18n_lang()][id];
}
static lv_obj_t *setup_type(lv_obj_t *o, const lv_obj_class_t *type, int *index)
{
    if (lv_obj_check_type(o, type) && (*index)-- == 0) {
        return o;
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); ++i) {
        lv_obj_t *found = setup_type(lv_obj_get_child(o, i), type, index);
        if (found) {
            return found;
        }
    }
    return NULL;
}
static lv_obj_t *setup_field(int index)
{
    return setup_type(lv_screen_active(), &lv_textarea_class, &index);
}
static bool setup_press(const char *text)
{
    lv_obj_t *l = find_by_text(lv_screen_active(), text);
    if (!l) {
        l = find_by_text(lv_layer_top(), text);
    }
    if (!l) {
        return false;
    }
    lv_obj_scroll_to_view_recursive(l, LV_ANIM_OFF);
    settle(20);
    lv_area_t a;
    lv_obj_get_coords(l, &a);
    tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2, 30);
    return true;
}
static bool setup_incomplete(void)
{
    nvs_handle_t h;
    int32_t value = 0;
    if (nvs_open("setup", NVS_READONLY, &h) == ESP_OK) {
        nvs_get_i32(h, "done", &value);
        nvs_close(h);
    }
    return value == 0;
}

static void setup_check_compass_centre(void)
{
    lv_obj_t *glyph = find_by_text(lv_screen_active(), AETHER_SYM_COMPASS);
    step("compass preview is present", glyph != NULL);
    if (!glyph) {
        return;
    }
    lv_obj_t *ring = lv_obj_get_parent(glyph);
    lv_obj_t *pane = lv_obj_get_parent(ring);
    lv_area_t circle, content, icon;
    lv_obj_get_coords(ring, &circle);
    lv_obj_get_content_coords(pane, &content);
    lv_obj_get_coords(glyph, &icon);
    step("compass preview is horizontally centred in its pane",
        abs(circle.x1 + circle.x2 - content.x1 - content.x2) <= 2);
    step("compass preview is vertically centred in its pane",
        abs(circle.y1 + circle.y2 - content.y1 - content.y2) <= 2);
    step("compass glyph is centred inside the ring", abs(icon.x1 + icon.x2 - circle.x1 - circle.x2) <= 2 &&
                                                         abs(icon.y1 + icon.y2 - circle.y1 - circle.y2) <= 2);
    step("compass preview fits without clipping", circle.x1 >= content.x1 && circle.x2 <= content.x2 &&
                                                      circle.y1 >= content.y1 && circle.y2 <= content.y2);
}
static bool setup_checkpoint(const char *state)
{
    settle(40);
    const char *shots = getenv("AETHER_SETUP_SHOTS");
    if (shots) {
        char path[768];
        snprintf(path, sizeof(path), "%s/%s.bmp", shots, state);
        os_ui_lock();
        lv_obj_invalidate(lv_screen_active());
        lv_obj_invalidate(lv_layer_top());
        lv_refr_now(NULL);
        os_ui_unlock();
        step("save setup screenshot", os_ui_sim_screenshot(path));
    }
    audit_obj(lv_screen_active(), "setup", OS_LANG_LABELS[os_i18n_lang()]);
    audit_obj(lv_layer_top(), "setup", OS_LANG_LABELS[os_i18n_lang()]);
    check_touch(lv_screen_active(), "setup", state, 0);
    step("setup stays incomplete until final confirmation", setup_incomplete());
    const char *stop = getenv("AETHER_SETUP_STOP");
    return stop && !strcmp(stop, state);
}
static int run_setup_test(bool wide)
{
    const int before = s_story_fail;
    const char *completed_rotation = getenv("AETHER_SETUP_EXPECT_DONE");
    if (completed_rotation) {
        settle(700);
        const int expected = atoi(completed_rotation);
        step("completed setup boots directly into the shell", os_app_count() > 0 && !setup_incomplete());
        step("new process restores the chosen orientation",
            os_ui_rotation_mode() == expected && os_ui_rotation_applied() == expected);
        step("new process restores the device name", !strcmp(os_setup_device_name(), "Aether Test"));
        step("new process restores the timezone", !strcmp(os_time_tz_label(), "Madrid"));
        step("new process restores the PIN choice", getenv("AETHER_SETUP_NO_PIN")
                                                        ? !os_lock_has_pin()
                                                        : os_lock_has_pin() && os_lock_check_pin("123456"));
        return s_story_fail != before;
    }
    os_ui_set_rotation_mode(wide ? 90 : 0);
    settle(700);
    step("fresh/restarted setup starts at language in English",
        os_app_count() == 0 && os_i18n_lang() == OS_LANG_EN &&
            find_by_text(lv_screen_active(), SETUP_W_STR[OS_LANG_EN][W_LANG]) != NULL);
    if (setup_checkpoint("language")) {
        return s_story_fail != before;
    }
    lv_obj_t *rotation_icon = find_by_text(lv_screen_active(), AETHER_SYM_ROTATE);
    step("rotation control is next to the step count", rotation_icon != NULL);
    if (!rotation_icon) {
        return 1;
    }
    lv_area_t rotation_area;
    lv_obj_get_coords(lv_obj_get_parent(rotation_icon), &rotation_area);
    tap((rotation_area.x1 + rotation_area.x2) / 2, rotation_area.y1 - 12, 30);
    step("rotation touch area extends beyond its visible icon", os_ui_rotation_applied() == (wide ? 0 : 90));
    step("rotation control changes orientation", os_ui_rotation_applied() == (wide ? 0 : 90));
    if (setup_checkpoint("language-rotated")) {
        return s_story_fail != before;
    }
    nvs_handle_t rotation_handle;
    int32_t rotation_saved = -1;
    if (nvs_open("display", NVS_READONLY, &rotation_handle) == ESP_OK) {
        nvs_get_i32(rotation_handle, "rot", &rotation_saved);
        nvs_close(rotation_handle);
    }
    step("rotation preview does not persist before completion", rotation_saved == (wide ? 90 : 0));
    setup_press(AETHER_SYM_ROTATE);
    step("rotation control returns to the original orientation", os_ui_rotation_applied() == (wide ? 90 : 0));
    int lang = getenv("AETHER_SETUP_LANG") ? atoi(getenv("AETHER_SETUP_LANG")) : OS_LANG_ES;
    step("language label is tappable", setup_press(OS_LANG_LABELS[lang]));
    step("language changes without saving", os_i18n_lang() == (os_lang_t)lang);
    step("continue from language", setup_press(setup_w(W_NEXT)));
    step("fresh device name", setup_field(0) && !strcmp(lv_textarea_get_text(setup_field(0)), "Aether-P4"));
    if (setup_checkpoint("name")) {
        return s_story_fail != before;
    }
    if (!setup_field(0)) {
        return 1;
    }
    lv_textarea_set_text(setup_field(0), "Aether Test");
    lv_area_t field_bounds;
    lv_obj_get_coords(setup_field(0), &field_bounds);
    tap((field_bounds.x1 + field_bounds.x2) / 2, (field_bounds.y1 + field_bounds.y2) / 2, 30);
    int keyboard_index = 0;
    lv_obj_t *keyboard = setup_type(lv_layer_top(), &lv_keyboard_class, &keyboard_index);
    if (keyboard && !lv_obj_is_hidden(keyboard)) {
        lv_area_t kb_area, action_area;
        lv_obj_get_coords(keyboard, &kb_area);
        lv_obj_t *action = find_by_text(lv_screen_active(), setup_w(W_NEXT));
        lv_obj_get_coords(action, &action_area);
        step("Continue stays above the keyboard", action_area.y2 < kb_area.y1);
    }
    if (setup_checkpoint("name-keyboard")) {
        return s_story_fail != before;
    }
    os_input_hide();
    setup_press(AETHER_SYM_ROTATE);
    settle(40);
    step("rotation retains the name draft",
        setup_field(0) && !strcmp(lv_textarea_get_text(setup_field(0)), "Aether Test"));
    setup_press(AETHER_SYM_ROTATE);
    settle(40);
    step("continue from name", setup_press(setup_w(W_NEXT)));
    step("Back is available in navigation", setup_press(AETHER_SYM_BACK));
    step("navigation Back preserves the name",
        setup_field(0) && !strcmp(lv_textarea_get_text(setup_field(0)), "Aether Test"));
    setup_press(setup_w(W_NEXT));
    if (setup_checkpoint("clock")) {
        return s_story_fail != before;
    }
    int index = 0;
    lv_obj_t *zone = setup_type(lv_screen_active(), &lv_dropdown_class, &index);
    lv_dropdown_set_selected(zone, 3); /* Madrid, independent fixture choice. */
    lv_obj_send_event(zone, LV_EVENT_VALUE_CHANGED, NULL);
    index = 1;
    lv_obj_t *mode = setup_type(lv_screen_active(), &lv_dropdown_class, &index);
    lv_dropdown_set_selected(mode, 1);
    lv_obj_send_event(mode, LV_EVENT_VALUE_CHANGED, NULL);
    settle(30);
    step("manual clock has date and time fields", setup_field(0) && setup_field(1));
    if (!setup_field(1)) {
        return 1;
    }
    lv_textarea_set_text(setup_field(0), "2026-02-30");
    lv_textarea_set_text(setup_field(1), "12:00");
    setup_press(setup_w(W_NEXT));
    step(
        "invalid calendar date is rejected", find_by_text(lv_screen_active(), setup_w(W_TIME_ERROR)) != NULL);
    lv_textarea_set_text(setup_field(0), "2026-07-01");
    if (setup_checkpoint("manual-clock")) {
        return s_story_fail != before;
    }
    setup_press(setup_w(W_NEXT));
    if (setup_checkpoint("lock")) {
        return s_story_fail != before;
    }
    const bool without_pin = getenv("AETHER_SETUP_NO_PIN") != NULL;
    if (without_pin) {
        setup_press(setup_w(W_PIN_SKIP));
    } else {
        step("offer six-digit PIN", setup_press(setup_w(W_PIN)));
        if (setup_checkpoint("pin-entry")) {
            return s_story_fail != before;
        }
        if (!setup_field(0)) {
            return 1;
        }
        lv_textarea_set_text(setup_field(0), "12345");
        lv_obj_t *next_label = find_by_text(lv_screen_active(), setup_w(W_NEXT));
        step("five-digit PIN cannot advance",
            next_label && lv_obj_has_state(lv_obj_get_parent(next_label), LV_STATE_DISABLED));
        lv_textarea_set_text(setup_field(0), "");
        lv_textarea_add_text(setup_field(0), "1234567");
        step("PIN field is capped at six digits", strlen(lv_textarea_get_text(setup_field(0))) == 6);
        setup_press(setup_w(W_NEXT));
        if (setup_checkpoint("pin-confirm")) {
            return s_story_fail != before;
        }
        lv_textarea_set_text(setup_field(0), "654321");
        setup_press(setup_w(W_NEXT));
        step("PIN confirmation rejects a mismatch",
            find_by_text(lv_screen_active(), setup_w(W_PIN_ERROR)) != NULL);
        lv_textarea_set_text(setup_field(0), "123456");
        setup_press(setup_w(W_NEXT));
    }
    if (!board_sd_mounted()) {
        const char *said = board_sd_exfat() ? os_word(OS_W_CARD_EXFAT) : setup_w(W_SD_MISSING);
        step("missing or exFAT card shows guidance", find_by_text(lv_screen_active(), said) != NULL);
        if (setup_checkpoint("card")) {
            return s_story_fail != before;
        }
        if (getenv("AETHER_SETUP_INSERT")) {
            mkdir(getenv("AETHER_SIM_SD"), 0700);
            settle(700);
        } else {
            setup_press(setup_w(W_SD_SKIP));
        }
    } else {
        step("inserted card skips the card step",
            find_by_text(lv_screen_active(), setup_w(W_SD_MISSING)) == NULL);
    }
    step("compass step is visible", find_by_text(lv_screen_active(), setup_w(W_COMPASS)) != NULL);
    settle(40);
    setup_check_compass_centre();
    setup_press(AETHER_SYM_ROTATE);
    settle(40);
    setup_check_compass_centre();
    if (setup_checkpoint("compass-rotated")) {
        return s_story_fail != before;
    }
    setup_press(AETHER_SYM_ROTATE);
    settle(40);
    setup_check_compass_centre();
    if (setup_checkpoint("compass")) {
        return s_story_fail != before;
    }
    step("calibration opens before the shell",
        setup_press(setup_w(W_CALIBRATE)) && os_modal_is_open() && os_app_count() == 0);
    if (setup_checkpoint("calibration")) {
        return s_story_fail != before;
    }
    if (getenv("AETHER_SETUP_STOP") && !strcmp(getenv("AETHER_SETUP_STOP"), "calibration-running")) {
        setup_press(os_word(OS_W_START));
        setup_checkpoint("calibration-running");
        return s_story_fail != before;
    }
    step("calibration can be skipped", setup_press(SETUP_M_STR[os_i18n_lang()][SETUP_M_SKIP]));
    settle(50);
    if (setup_checkpoint("ready")) {
        return s_story_fail != before;
    }
    setup_press(AETHER_SYM_ROTATE);
    step("final rotation differs from the boot preference", os_ui_rotation_applied() == (wide ? 0 : 90));
    step("final confirmation starts shell", setup_press(setup_w(W_FINISH)));
    settle(200);
    step("final completion marker saved", !setup_incomplete());
    step("shell starts and configured PIN loads",
        os_app_count() > 0 &&
            (without_pin ? !os_lock_has_pin() : os_lock_check_pin("123456") && os_lock_has_pin()));
    step("selected timezone saved", !strcmp(os_time_tz_label(), "Madrid"));
    step("selected orientation survives completion",
        os_ui_rotation_mode() == (wide ? 0 : 90) && os_ui_rotation_applied() == (wide ? 0 : 90));
    return s_story_fail != before || s_audit_bad != 0;
}
