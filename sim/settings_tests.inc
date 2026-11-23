/* Settings home: real pointer navigation, live summaries and rotation. */
#include "svc_gnss.h"
#include "svc_mesh.h"

static lv_obj_t *settings_test_row(const char *title)
{
    lv_obj_t *label = find_by_text(lv_screen_active(), title);
    return label ? lv_obj_get_parent(lv_obj_get_parent(label)) : NULL;
}

static lv_obj_t *settings_test_dropdown(lv_obj_t *root)
{
    if (lv_obj_check_type(root, &lv_dropdown_class)) {
        return root;
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(root); ++i) {
        lv_obj_t *found = settings_test_dropdown(lv_obj_get_child(root, i));
        if (found) {
            return found;
        }
    }
    return NULL;
}

static lv_obj_t *settings_test_slider(lv_obj_t *root)
{
    if (lv_obj_check_type(root, &lv_slider_class)) {
        return root;
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(root); ++i) {
        lv_obj_t *found = settings_test_slider(lv_obj_get_child(root, i));
        if (found) {
            return found;
        }
    }
    return NULL;
}

static void settings_test_slider_touch(int (*read_value)(void))
{
    lv_obj_t *slider = settings_test_slider(lv_screen_active());
    step("Settings slider is visible", slider && lv_obj_is_visible(slider));
    if (!slider || !lv_obj_is_visible(slider)) {
        return;
    }

    lv_obj_scroll_to_view_recursive(slider, LV_ANIM_OFF);
    settle(30);
    lv_area_t a;
    lv_obj_get_coords(slider, &a);
    const int x = (a.x1 + a.x2) / 2;
    const int y = (a.y1 + a.y2) / 2;
    const int saved = read_value();
    const int min = lv_slider_get_min_value(slider);
    const int max = lv_slider_get_max_value(slider);

    os_ui_sim_touch(x, y + 40, true);
    settle(12);
    for (int i = 1; i <= 6; ++i) {
        os_ui_sim_touch(x + (a.x2 + 4 - x) * i / 6, y + 40, true);
        settle(8);
    }
    step("drag from below the track reaches maximum while held", read_value() == max);
    for (int i = 1; i <= 12; ++i) {
        os_ui_sim_touch(a.x2 + 4 - (a.x2 - a.x1 + 8) * i / 12, y + 40 + 65 * i / 12, true);
        settle(8);
    }
    os_ui_sim_touch(a.x1 - 4, y + 105, false);
    settle(20);
    step("slider keeps the drag outside its row", read_value() == min);

    tap(x, y - 40, 20);
    const int mid = (min + max) / 2;
    step("tap above the track sets the middle value", abs(read_value() - mid) <= 2);

    lv_obj_t *root = lv_obj_get_parent(slider);
    while (lv_obj_get_parent(root) && !lv_obj_is_scrollable(root)) {
        root = lv_obj_get_parent(root);
    }
    if (lv_obj_get_scroll_bottom(root) > 30) {
        const int start_scroll = lv_obj_get_scroll_y(root);
        const int before_swipe = read_value();
        os_ui_sim_touch(x, y, true);
        settle(12);
        for (int i = 1; i <= 8; ++i) {
            os_ui_sim_touch(x, y - 10 * i, true);
            settle(8);
        }
        os_ui_sim_touch(x, y - 80, false);
        settle(45);
        step("vertical swipe on the slider scrolls without changing the value",
            lv_obj_get_scroll_y(root) > start_scroll + 20 && read_value() == before_swipe);
    }
    lv_slider_set_value(slider, saved, LV_ANIM_OFF);
    lv_obj_send_event(slider, LV_EVENT_VALUE_CHANGED, NULL);
}

static lv_obj_t *settings_test_mesh_switch(lv_obj_t *root)
{
    bool mesh_label = false;
    lv_obj_t *sw = NULL;
    for (uint32_t i = 0; i < lv_obj_get_child_count(root); ++i) {
        lv_obj_t *child = lv_obj_get_child(root, i);
        if (lv_obj_check_type(child, &lv_label_class) && !strcmp(lv_label_get_text(child), "Meshtastic")) {
            mesh_label = true;
        }
        if (lv_obj_check_type(child, &lv_switch_class)) {
            sw = child;
        }
    }
    if (mesh_label && sw) {
        return sw;
    }
    for (uint32_t i = lv_obj_get_child_count(root); i > 0; --i) {
        lv_obj_t *found = settings_test_mesh_switch(lv_obj_get_child(root, i - 1));
        if (found) {
            return found;
        }
    }
    return NULL;
}

static void settings_test_quick_rotation(void)
{
    const bool rotate_was = (os_ctrl_layout()->visible & (1u << OS_CTRL_ROTATE)) != 0;
    os_ctrl_set_visible(OS_CTRL_ROTATE, true);
    const char *keyboard_env = getenv("AETHER_KEYBOARD");
    char *keyboard_was = keyboard_env ? strdup(keyboard_env) : NULL;
    const bool landscape_was = os_ui_keyboard_landscape();
    unsetenv("AETHER_KEYBOARD");
    os_ui_set_keyboard_landscape(true);
    os_ui_keyboard_landscape_apply(false);
    os_ui_set_rotation_mode(0);
    app_settings_open_section("Display");
    os_notify_open_shade();
    settle(100);

    for (int angle = 90; angle >= 0; angle -= 90) {
        os_notify_open_shade();
        settle(100);
        lv_obj_t *icon = find_by_text(lv_layer_top(), AETHER_SYM_ROTATE);
        step("rotation is offered without a keyboard", icon && lv_obj_is_visible(icon));
        if (!icon) {
            break;
        }
        lv_area_t area;
        lv_obj_get_coords(icon, &area);
        tap((area.x1 + area.x2) / 2, (area.y1 + area.y2) / 2, 500);
        step("rotation tile applies and saves the opposite orientation",
            os_ui_rotation_applied() == angle && os_ui_rotation_mode() == angle);
        lv_obj_t *label = find_by_text(lv_screen_active(), "Rotation");
        lv_obj_t *dropdown = label ? settings_test_dropdown(lv_obj_get_parent(label)) : NULL;
        step("Display settings reflect the quick rotation",
            dropdown && lv_dropdown_get_selected(dropdown) == (uint32_t)(angle == 90));
    }

    os_ui_set_rotation_mode(90);
    os_notify_open_shade();
    settle(100);
    setenv("AETHER_KEYBOARD", "1", 1);
    settle(1200);
    step("plugging in hides rotation even when the screen is already landscape",
        !find_by_text(lv_layer_top(), AETHER_SYM_ROTATE));
    os_ui_set_keyboard_landscape(false);
    settle(1200);
    step("rotation returns with a keyboard when its landscape setting is off",
        find_by_text(lv_layer_top(), AETHER_SYM_ROTATE) != NULL);
    os_notify_close_shade();
    os_view_pop();
    if (keyboard_was) {
        setenv("AETHER_KEYBOARD", keyboard_was, 1);
    } else {
        unsetenv("AETHER_KEYBOARD");
    }
    free(keyboard_was);
    os_ui_set_keyboard_landscape(landscape_was);
    os_ui_keyboard_landscape_apply(board_keyboard_present());
    os_ctrl_set_visible(OS_CTRL_ROTATE, rotate_was);
}

#include "settings_reset_tests.inc"
#include "settings_wifi_tests.inc"

static int run_settings_test(void)
{
    for (int f = 0; f < 3000 && !os_app_count(); ++f) {
        settle(1);
    }
    if (!os_app_count()) {
        return 1;
    }
    harness_unlock();
    os_lang_t lang_was = os_i18n_lang();
    int rot_was = os_ui_rotation_mode();
    bool gnss_was = svc_gnss_enabled();
    os_i18n_set_lang(OS_LANG_EN);
    s_story_fail = 0;
    os_app_open("settings");
    settle(80);
    const char *first[] = {"Airplane mode", "Display", "Lock screen", "GNSS", "Power & battery"};
    const char *second[] = {"Network", "Sound & haptics", "Notifications", "Sensors", "Storage"};
    lv_obj_t *original = settings_test_row("GNSS");
    const int rotations[] = {0, 90, 0};
    for (int r = 0; r < 3; ++r) {
        os_ui_set_rotation_mode(rotations[r]);
        settle(80);
        step("rotation retains existing controls", settings_test_row("GNSS") == original);
        bool geometry = true;
        lv_area_t previous = {0};
        for (int g = 0; g < 5; ++g) {
            lv_obj_t *a = settings_test_row(first[g]);
            lv_obj_t *b = settings_test_row(second[g]);
            if (!a || !b) {
                geometry = false;
                continue;
            }
            lv_area_t aa, bb, card;
            lv_obj_get_coords(a, &aa);
            lv_obj_get_coords(b, &bb);
            lv_obj_get_coords(lv_obj_get_parent(a), &card);
            geometry &= lv_obj_get_parent(a) == lv_obj_get_parent(b);
            geometry &= (aa.y2 - aa.y1 + 1) >= 96 && (bb.y2 - bb.y1 + 1) >= 96;
            geometry &= r == 1 ? (aa.y1 == bb.y1 && aa.x2 < bb.x1) : (aa.x1 == bb.x1 && aa.y2 < bb.y1);
            if (g) {
                geometry &= card.y1 > previous.y2;
            }
            previous = card;
        }
        step("sections stack with one/two columns and 96px targets", geometry);
        lv_obj_t *row = settings_test_row("GNSS");
        if (row) {
            svc_gnss_set_enabled(!gnss_was);
            settle(240);
            step("summary follows receiver changes after rotation",
                find_by_text(row, gnss_was ? "Off" : "On") != NULL);
            svc_gnss_set_enabled(gnss_was);
            settle(240);
        } else {
            step("GNSS summary exists", false);
        }
    }
    const bool mesh_was = os_radio_on(OS_RADIO_MESH);
    os_radio_set(OS_RADIO_MESH, false);
    lv_obj_t *mesh_row = settings_test_row("Meshtastic");
    if (mesh_row) {
        lv_obj_send_event(mesh_row, LV_EVENT_CLICKED, NULL);
    }
    step("Meshtastic detail opens from disabled state", os_view_depth() == 2);
    if (os_view_depth() == 2) {
        lv_obj_t *mesh_switch = settings_test_mesh_switch(lv_screen_active());
        step("Meshtastic enable switch exists", mesh_switch != NULL);
        if (mesh_switch) {
            lv_obj_add_state(mesh_switch, LV_STATE_CHECKED);
            lv_obj_send_event(mesh_switch, LV_EVENT_VALUE_CHANGED, NULL);
            step("Meshtastic switch enables radio", os_radio_on(OS_RADIO_MESH));
        }
        os_view_pop();
        settle(100);
        mesh_row = settings_test_row("Meshtastic");
        step("Meshtastic summary updates on return", mesh_row && find_by_text(mesh_row, "On") != NULL);
    }
    os_radio_set(OS_RADIO_MESH, mesh_was);
    const char *details[] = {"Network", "Bluetooth", "Air traffic", "Meshtastic", "Display",
        "Sound & haptics", "Home & wallpaper", "Lock screen", "Notifications", "Language", "Date & time",
        "Keyboard", "GNSS", "Sensors", "Maps", "Power & battery", "Storage", "About", "Factory reset"};
    const bool kbd_landscape_was = os_ui_keyboard_landscape();
    os_ui_set_keyboard_landscape(false);
    for (int rotation = 0; rotation <= 90; rotation += 90) {
        os_ui_set_rotation_mode(rotation);
        settle(80);
        for (unsigned i = 0; i < sizeof(details) / sizeof(details[0]); ++i) {
            lv_obj_t *row = settings_test_row(details[i]);
            if (!row) {
                step(details[i], false);
                continue;
            }
            const bool keyboard = !strcmp(details[i], "Keyboard");
            const char *keyboard_env = keyboard ? getenv("AETHER_KEYBOARD") : NULL;
            char *keyboard_was = keyboard_env ? strdup(keyboard_env) : NULL;
            if (keyboard) {
                setenv("AETHER_KEYBOARD", "1", 1);
            }
            lv_obj_scroll_to_view_recursive(row, LV_ANIM_OFF);
            settle(80);
            lv_obj_t *label = find_by_text(row, details[i]);
            lv_area_t area;
            lv_obj_get_coords(label, &area);
            tap((area.x1 + area.x2) / 2, (area.y1 + area.y2) / 2, 80);
            if (os_view_depth() != 2) {
                printf("E settings: %s tap=%d,%d depth=%d\n", details[i], (int)(area.x1 + area.x2) / 2,
                    (int)(area.y1 + area.y2) / 2, os_view_depth());
                if (i == 7) {
                    os_ui_sim_screenshot("/tmp/aether-settings-failed-lock.bmp");
                }
            }
            step(details[i], os_view_depth() == 2);
            if (os_view_depth() == 2) {
                if (!strcmp(details[i], "Display")) {
                    settings_test_slider_touch(os_power_brightness);
                }
                if (!strcmp(details[i], "Sound & haptics")) {
                    settings_test_slider_touch(os_audio_volume);
                }
                if (keyboard) {
                    settings_test_slider_touch(os_power_kbd_backlight);
                }
            }
            if (i == 3 && os_view_depth() == 2) {
                step("Meshtastic power is a read-only value",
                    settings_test_slider(lv_screen_active()) == NULL &&
                        find_by_text(lv_screen_active(), "22 dBm") != NULL);
                step("identity and channels belong to Meshtastic",
                    !find_by_text(lv_screen_active(), "Short name") &&
                        !find_by_text(lv_screen_active(), "Channels") &&
                        !find_by_text(lv_screen_active(), "Message alerts"));
            }
            if (!strcmp(details[i], "Maps") && board_sd_mounted()) {
                lv_obj_t *dd = settings_test_dropdown(lv_screen_active());
                step("osm is available before downloading tiles",
                    dd && !strncmp(lv_dropdown_get_options(dd), "osm", 3));
                char selected[TILES_SRC_MAX] = {0};
                if (dd) {
                    lv_dropdown_get_selected_str(dd, selected, sizeof selected);
                }
                const char *expected = svc_tiles_source();
                step("map source selector reflects the active source", dd && !strcmp(selected, expected));
            }
            while (os_view_depth() > 1) {
                os_view_pop();
            }
            if (keyboard) {
                if (keyboard_was) {
                    setenv("AETHER_KEYBOARD", keyboard_was, 1);
                } else {
                    unsetenv("AETHER_KEYBOARD");
                }
                free(keyboard_was);
            }
            settle(80);
        }
    }
    os_ui_set_keyboard_landscape(kbd_landscape_was);
    settings_test_quick_rotation();
    run_settings_wifi_test();
    run_settings_reset_test();
    svc_gnss_set_enabled(gnss_was);
    os_i18n_set_lang(lang_was);
    os_ui_set_rotation_mode(rot_was);
    printf("settings: %d failed\n", s_story_fail);
    return s_story_fail ? 1 : 0;
}
