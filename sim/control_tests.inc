/* Pointer-driven composition checks against the original quick-control order. */
#include "os_ctrl.h"
static lv_obj_t *control_checkbox(lv_obj_t *root, const char *name)
{
    if (lv_obj_check_type(root, &lv_checkbox_class) && !strcmp(lv_checkbox_get_text(root), name)) {
        return root;
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(root); ++i) {
        lv_obj_t *found = control_checkbox(lv_obj_get_child(root, i), name);
        if (found) {
            return found;
        }
    }
    return NULL;
}
static void control_tap(lv_obj_t *obj)
{
    if (!obj) {
        step("control exists", false);
        return;
    }
    lv_obj_scroll_to_view_recursive(obj, LV_ANIM_OFF);
    settle(30);
    lv_area_t bounds;
    lv_obj_get_coords(obj, &bounds);
    tap((bounds.x1 + bounds.x2) / 2, (bounds.y1 + bounds.y2) / 2, 50);
}
static void control_shot(const char *name, bool wide)
{
    const char *dir = getenv("AETHER_CONTROL_SHOTS");
    if (!dir) {
        return;
    }
    char path[512];
    snprintf(path, sizeof path, "%s/%s-%s.bmp", dir, name, wide ? "landscape" : "portrait");
    step("control screenshot written", os_ui_sim_screenshot(path));
}
static int run_control_test(void)
{
    for (int f = 0; f < 3000 && !os_app_count(); ++f) {
        settle(1);
    }
    harness_unlock();
    s_story_fail = 0;
    s_audit_bad = 0;
    os_ui_set_keyboard_landscape(false);
    unsetenv("AETHER_KEYBOARD");
    os_i18n_set_lang(OS_LANG_EN);
    const os_ctrl_layout_t *layout = os_ctrl_layout();
    if (getenv("AETHER_CONTROL_RESTORED")) {
        static const uint8_t restored[] = {2, 5, 6, 4, 0, 1, 3, 8, 7};
        step("second process restores visibility, order and blocks",
            !memcmp(layout->order, restored, sizeof restored) && layout->visible == 0xff &&
                layout->blocks == 6);
        return s_story_fail ? 1 : 0;
    }
    static const uint8_t expected[] = {5, 6, 4, 0, 1, 2, 3, 8, 7};
    step("fresh or invalid storage loads all stable IDs in shipped order",
        !memcmp(layout->order, expected, sizeof expected));
    step("all default controls are visible except screenshot", layout->visible == 0xff);
    step("blocks default on", layout->blocks == 7);
    if (getenv("AETHER_CONTROL_DEFAULTS_ONLY")) {
        return s_story_fail ? 1 : 0;
    }
    step("invalid IDs and positions are refused",
        !os_ctrl_move(OS_CTRL_COUNT, 0) && !os_ctrl_move(OS_CTRL_WIFI, -1) &&
            !os_ctrl_move(OS_CTRL_WIFI, OS_CTRL_COUNT) && !os_ctrl_set_visible(OS_CTRL_COUNT, true) &&
            !os_ctrl_set_block(OS_CTRL_BLOCK_COUNT, false));
    for (int orientation = 0; orientation < 2; ++orientation) {
        os_ctrl_reset_layout();
        os_ui_set_rotation_mode(orientation ? 90 : 0);
        os_app_open("settings");
        app_settings_open_section("Control center");
        settle(60);
        control_shot("settings-default", orientation != 0);
        const bool wifi_was = os_radio_on(OS_RADIO_WIFI);
        control_tap(control_checkbox(lv_screen_active(), "Wi-Fi"));
        step("hiding Wi-Fi saves visibility without changing its radio",
            !(os_ctrl_layout()->visible & 1) && os_radio_on(OS_RADIO_WIFI) == wifi_was);
        control_tap(lv_obj_get_parent(find_by_text(lv_screen_active(), "Add controls")));
        control_tap(control_checkbox(lv_screen_active(), "Wi-Fi"));
        step("hidden control can be added again", (os_ctrl_layout()->visible & 1) != 0);
        lv_obj_t *mesh = control_checkbox(lv_screen_active(), "Meshtastic");
        control_tap(mesh ? lv_obj_get_child(lv_obj_get_parent(mesh), -1) : NULL);
        control_shot("reorder-selected", orientation != 0);
        control_tap(lv_obj_get_parent(find_by_text(lv_screen_active(), "Up")));
        step("tap reordering changes the stored order", os_ctrl_layout()->order[3] == OS_CTRL_WIFI &&
                                                            os_ctrl_layout()->order[4] == OS_CTRL_MESH &&
                                                            os_ctrl_layout()->order[5] == OS_CTRL_BT);
        /* Real handle drag, including release suppression and shade isolation. */
        lv_obj_t *wifi = control_checkbox(lv_screen_active(), "Wi-Fi");
        mesh = control_checkbox(lv_screen_active(), "Meshtastic");
        lv_obj_t *from = wifi ? lv_obj_get_child(lv_obj_get_parent(wifi), -1) : NULL;
        lv_obj_t *to = mesh ? lv_obj_get_child(lv_obj_get_parent(mesh), -1) : NULL;
        if (from && to) {
            lv_obj_scroll_to_view_recursive(from, LV_ANIM_OFF);
            settle(30);
            lv_area_t a, b;
            lv_obj_get_coords(from, &a);
            lv_obj_get_coords(to, &b);
            int x = (a.x1 + a.x2) / 2, y = (a.y1 + a.y2) / 2, ty = (b.y1 + b.y2) / 2;
            os_ui_sim_touch(x, y, true);
            settle(20);
            for (int i = 1; i <= 8; ++i) {
                os_ui_sim_touch(x, y + (ty - y) * i / 8, true);
                settle(12);
            }
            os_ui_sim_touch(x, ty, false);
            settle(50);
        }
        step("drag persists the new order without opening the shade",
            os_ctrl_layout()->order[3] == OS_CTRL_MESH && os_ctrl_layout()->order[4] == OS_CTRL_WIFI &&
                !find_by_text(lv_layer_top(), "Wi-Fi"));
        control_tap(control_checkbox(lv_screen_active(), "Brightness"));
        step("brightness block can be hidden", !(os_ctrl_layout()->blocks & 1));
        control_tap(lv_obj_get_parent(find_by_text(lv_screen_active(), "Preview")));
        step("preview opens the actual shade", find_by_text(lv_layer_top(), "Wi-Fi") != NULL);
        step("default screenshot stays absent from the shade", !find_by_text(lv_layer_top(), "Screenshot"));
        step("hidden brightness has no slider icon", !find_by_text(lv_layer_top(), LV_SYMBOL_EYE_OPEN));
        control_shot("center-custom", orientation != 0);
        os_notify_close_shade();
        /* Independent on-disk bytes: version, explicit order, visible mask, blocks. */
        nvs_handle_t h;
        uint8_t bytes[13] = {0};
        size_t length = sizeof bytes;
        bool stored = nvs_open("control", NVS_READONLY, &h) == ESP_OK;
        if (stored) {
            stored = nvs_get_blob(h, "layout", bytes, &length) == ESP_OK;
            nvs_close(h);
        }
        static const uint8_t known[] = {1, 5, 6, 4, 2, 0, 1, 3, 8, 7, 0xff, 0, 6};
        step("NVS matches the independently specified layout record",
            stored && length == sizeof known && !memcmp(bytes, known, sizeof known));
        control_tap(lv_obj_get_parent(find_by_text(lv_screen_active(), "Reset layout")));
        step("reset restores all composition settings",
            !memcmp(os_ctrl_layout()->order, expected, sizeof expected) &&
                os_ctrl_layout()->visible == 0xff && os_ctrl_layout()->blocks == 7);
        /* Exercise every tile, both shapes, and the dynamically built editor in
         * every language, including the controls below the initial fold. */
        for (int language = 0; language < OS_LANG_COUNT; ++language) {
            os_i18n_set_lang((os_lang_t)language);
            os_app_open("settings");
            const char *titles[] = {"Control center", "Centro de control", "Centre de contrôle",
                "Kontrollzentrum", "Centro di controllo", "Centro de controlo"};
            app_settings_open_section(titles[language]);
            settle(30);
            audit_all_layers("control-settings", OS_LANG_LABELS[language]);
            os_notify_open_shade();
            settle(30);
            audit_all_layers("control-center", OS_LANG_LABELS[language]);
            os_notify_close_shade();
        }
        os_i18n_set_lang(OS_LANG_EN);
    }
    os_ctrl_set_visible(OS_CTRL_SCREENSHOT, true);
    const char *sd = getenv("AETHER_SIM_SD");
    char *sd_was = sd ? strdup(sd) : NULL;
    setenv("AETHER_SIM_SD", "/nonexistent-control-card", 1);
    os_notify_open_shade();
    settle(30);
    step("unavailable screenshot is hidden without losing its saved preference",
        !find_by_text(lv_layer_top(), "Screenshot") &&
            (os_ctrl_layout()->visible & (1u << OS_CTRL_SCREENSHOT)));
    os_notify_close_shade();
    if (sd_was) {
        setenv("AETHER_SIM_SD", sd_was, 1);
    } else {
        unsetenv("AETHER_SIM_SD");
    }
    free(sd_was);
    os_notify_open_shade();
    settle(30);
    step("screenshot returns when the card is available", find_by_text(lv_layer_top(), "Screenshot") != NULL);
    os_notify_close_shade();
    for (int i = 0; i < OS_CTRL_COUNT; ++i) {
        os_ctrl_set_visible((os_ctrl_item_t)i, false);
    }
    for (int i = 0; i < OS_CTRL_BLOCK_COUNT; ++i) {
        os_ctrl_set_block((os_ctrl_block_t)i, false);
    }
    os_notify_open_shade();
    settle(30);
    step("empty composition keeps a usable shade without hidden controls",
        !find_by_text(lv_layer_top(), "Wi-Fi") && !find_by_text(lv_layer_top(), "GPS") &&
            !find_by_text(lv_layer_top(), LV_SYMBOL_EYE_OPEN));
    os_notify_close_shade();
    os_ctrl_reset_layout();
    step("six-language font audit is clean", s_audit_bad == 0);
    if (getenv("AETHER_CONTROL_LEAVE_CUSTOM")) {
        os_ctrl_move(OS_CTRL_MESH, 0);
        os_ctrl_set_block(OS_CTRL_BRIGHTNESS, false);
    }
    printf("control: %d failures\n", s_story_fail);
    return s_story_fail ? 1 : 0;
}
