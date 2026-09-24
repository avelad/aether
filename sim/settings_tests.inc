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
    if (lv_obj_check_type(root, &lv_dropdown_class)) return root;
    for (uint32_t i = 0; i < lv_obj_get_child_count(root); ++i) {
        lv_obj_t *found = settings_test_dropdown(lv_obj_get_child(root, i));
        if (found) return found;
    }
    return NULL;
}

static lv_obj_t *settings_test_slider(lv_obj_t *root)
{
    if (lv_obj_check_type(root, &lv_slider_class)) return root;
    for (uint32_t i = 0; i < lv_obj_get_child_count(root); ++i) {
        lv_obj_t *found = settings_test_slider(lv_obj_get_child(root, i));
        if (found) return found;
    }
    return NULL;
}

static lv_obj_t *settings_test_mesh_switch(lv_obj_t *root)
{
    bool mesh_label = false;
    lv_obj_t *sw = NULL;
    for (uint32_t i = 0; i < lv_obj_get_child_count(root); ++i) {
        lv_obj_t *child = lv_obj_get_child(root, i);
        if (lv_obj_check_type(child, &lv_label_class) &&
            !strcmp(lv_label_get_text(child), "Meshtastic")) mesh_label = true;
        if (lv_obj_check_type(child, &lv_switch_class)) sw = child;
    }
    if (mesh_label && sw) return sw;
    for (uint32_t i = lv_obj_get_child_count(root); i > 0; --i) {
        lv_obj_t *found = settings_test_mesh_switch(lv_obj_get_child(root, i - 1));
        if (found) return found;
    }
    return NULL;
}

static int run_settings_test(void)
{
    for (int f = 0; f < 3000 && !os_app_count(); ++f) settle(1);
    if (!os_app_count()) return 1;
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
            if (!a || !b) { geometry = false; continue; }
            lv_area_t aa, bb, card;
            lv_obj_get_coords(a, &aa); lv_obj_get_coords(b, &bb);
            lv_obj_get_coords(lv_obj_get_parent(a), &card);
            geometry &= lv_obj_get_parent(a) == lv_obj_get_parent(b);
            geometry &= (aa.y2 - aa.y1 + 1) >= 96 && (bb.y2 - bb.y1 + 1) >= 96;
            geometry &= r == 1 ? (aa.y1 == bb.y1 && aa.x2 < bb.x1) :
                                 (aa.x1 == bb.x1 && aa.y2 < bb.y1);
            if (g) geometry &= card.y1 > previous.y2;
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
        } else step("GNSS summary exists", false);
    }
    const bool mesh_was = os_radio_on(OS_RADIO_MESH);
    os_radio_set(OS_RADIO_MESH, false);
    lv_obj_t *mesh_row = settings_test_row("Meshtastic");
    if (mesh_row) lv_obj_send_event(mesh_row, LV_EVENT_CLICKED, NULL);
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
        step("Meshtastic summary updates on return",
             mesh_row && find_by_text(mesh_row, "On") != NULL);
    }
    os_radio_set(OS_RADIO_MESH, mesh_was);
    const char *details[] = {"Network", "Bluetooth", "Remote ID", "Meshtastic",
        "Display", "Sound & haptics", "Home & wallpaper", "Lock screen",
        "Notifications", "Language", "Date & time", "Keyboard", "GNSS",
        "Sensors", "Maps", "Power & battery", "Storage", "About", "Factory reset"};
    for (int rotation = 0; rotation <= 90; rotation += 90) {
        os_ui_set_rotation_mode(rotation); settle(80);
        for (unsigned i = 0; i < sizeof(details)/sizeof(details[0]); ++i) {
            lv_obj_t *row = settings_test_row(details[i]);
            if (!row) { step(details[i], false); continue; }
            lv_obj_scroll_to_view_recursive(row, LV_ANIM_OFF); settle(80);
            lv_obj_t *label = find_by_text(row, details[i]);
            lv_area_t area; lv_obj_get_coords(label, &area);
            tap((area.x1 + area.x2)/2, (area.y1 + area.y2)/2, 80);
            if (os_view_depth() != 2) {
                printf("E settings: %s tap=%d,%d depth=%d\n", details[i],
                       (int)(area.x1+area.x2)/2, (int)(area.y1+area.y2)/2, os_view_depth());
                if (i == 7) os_ui_sim_screenshot("/tmp/aether-settings-failed-lock.bmp");
            }
            step(details[i], os_view_depth() == 2);
            if (i == 3 && os_view_depth() == 2) {
                lv_obj_t *slider = settings_test_slider(lv_screen_active());
                step("Meshtastic TX slider exists", slider != NULL);
                if (slider) {
                    const int32_t initial_power = lv_slider_get_value(slider);
                    lv_obj_scroll_to_view_recursive(slider, LV_ANIM_OFF);
                    settle(80);
                    lv_area_t track;
                    lv_obj_get_coords(slider, &track);
                    const int y = (track.y1 + track.y2) / 2;
                    const int x1 = track.x1 + (track.x2 - track.x1) / 4;
                    const int x2 = track.x1 + (track.x2 - track.x1) * 3 / 4;
                    os_ui_sim_touch(x1, y, true);
                    settle(12);
                    for (int n = 1; n <= 12; ++n) {
                        os_ui_sim_touch(x1 + (x2 - x1) * n / 12, y, true);
                        settle(3);
                    }
                    os_ui_sim_touch(x2, y, false);
                    settle(80);
                    step("dragging Meshtastic TX stays in settings", os_view_depth() == 2);
                    step("dragging Meshtastic TX changes power",
                         os_view_depth() == 2 && lv_slider_get_value(slider) > 11);
                    if (os_view_depth() == 2) {
                        lv_slider_set_value(slider, initial_power, LV_ANIM_OFF);
                        lv_obj_send_event(slider, LV_EVENT_VALUE_CHANGED, NULL);
                    }
                }
                lv_obj_t *short_label = find_by_text(lv_screen_active(), "Short name");
                lv_obj_t *short_field = NULL;
                if (short_label) {
                    lv_obj_t *short_row = lv_obj_get_parent(short_label);
                    for (uint32_t k = 0; k < lv_obj_get_child_count(short_row); k++) {
                        lv_obj_t *child = lv_obj_get_child(short_row, k);
                        if (lv_obj_check_type(child, &lv_textarea_class)) short_field = child;
                    }
                }
                step("Meshtastic short-name field exists", short_field != NULL);
                if (short_field) {
                    mesh_config_t before, saved;
                    mesh_config_load(&before);
                    lv_textarea_set_text(short_field, "aep4");
                    lv_obj_send_event(short_field, LV_EVENT_VALUE_CHANGED, NULL);
                    settle(350);
                    mesh_config_load(&saved);
                    step("short name saves while detail stays open",
                         !strcmp(saved.short_name, "aep4"));
                    os_view_pop();
                    settle(50);
                    mesh_config_load(&saved);
                    step("short name survives leaving settings",
                         !strcmp(saved.short_name, "aep4"));
                    mesh_config_save(&before);
                    svc_mesh_reconfigure();
                }
            }
            if (!strcmp(details[i], "Maps") && board_sd_mounted()) {
                lv_obj_t *dd = settings_test_dropdown(lv_screen_active());
                step("osm is available before downloading tiles",
                     dd && !strncmp(lv_dropdown_get_options(dd), "osm", 3));
                char selected[TILES_SRC_MAX] = {0};
                if (dd) lv_dropdown_get_selected_str(dd, selected, sizeof selected);
                const char *expected = svc_tiles_source();
                step("map source selector reflects the active source",
                     dd && !strcmp(selected, expected));
            }
            while (os_view_depth() > 1) os_view_pop();
            settle(80);
        }
    }
    svc_gnss_set_enabled(gnss_was);
    os_i18n_set_lang(lang_was);
    os_ui_set_rotation_mode(rot_was);
    printf("settings: %d failed\n", s_story_fail);
    return s_story_fail ? 1 : 0;
}
