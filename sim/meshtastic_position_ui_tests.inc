/* Pointer-driven flows match the approved overview/channel/schedule mockup. */
static lv_obj_t *position_ui_test_dropdown(const char *label)
{
    lv_obj_t *text = find_by_text(lv_screen_active(), label);
    for (lv_obj_t *row = text ? lv_obj_get_parent(text) : NULL; row; row = lv_obj_get_parent(row)) {
        for (unsigned i = 0; i < lv_obj_get_child_count(row); i++) {
            lv_obj_t *child = lv_obj_get_child(row, i);
            if (lv_obj_check_type(child, &lv_dropdown_class)) {
                return child;
            }
        }
    }
    return NULL;
}
static bool position_ui_test_tap_row(const char *label)
{
    lv_obj_t *text = find_by_text(lv_screen_active(), label);
    lv_obj_t *row = text ? lv_obj_get_parent(lv_obj_get_parent(text)) : NULL;
    if (!row || !lv_obj_is_clickable(row)) {
        return false;
    }
    lv_obj_scroll_to_view_recursive(row, LV_ANIM_OFF);
    settle(30);
    lv_area_t area;
    lv_obj_get_coords(text, &area);
    tap((area.x1 + area.x2) / 2, (area.y1 + area.y2) / 2, 80);
    return true;
}
static bool position_ui_test_text_fits(lv_obj_t *object)
{
    if (!lv_obj_is_visible(object)) {
        return true;
    }
    if (lv_obj_check_type(object, &lv_switch_class)) {
        lv_obj_t *row = lv_obj_get_parent(object), *middle = lv_obj_get_child(row, 1);
        if (lv_obj_get_scroll_x(row) || lv_obj_get_scroll_x(middle)) {
            return false;
        }
        lv_area_t bounds, control;
        lv_obj_get_coords(row, &bounds);
        lv_obj_get_coords(object, &control);
        for (unsigned i = 0; i < lv_obj_get_child_count(middle); i++) {
            lv_obj_t *label = lv_obj_get_child(middle, i);
            lv_area_t area;
            lv_obj_get_coords(label, &area);
            if (area.y1 < bounds.y1 || area.y2 > bounds.y2 || area.x2 >= control.x1) {
                return false;
            }
        }
    }
    for (unsigned i = 0; i < lv_obj_get_child_count(object); i++) {
        if (!position_ui_test_text_fits(lv_obj_get_child(object, i))) {
            return false;
        }
    }
    return true;
}
static void run_mesh_position_ui_test(void)
{
    for (int lang = 0; lang < OS_LANG_COUNT; lang++) {
        for (int wide = 0; wide < 2; wide++) {
            os_app_home();
            os_i18n_set_lang((os_lang_t)lang);
            os_ui_set_keyboard_landscape(false);
            os_ui_set_rotation_mode(wide ? 90 : 0);
            mesh_config_t cfg;
            mesh_test_config_defaults(&cfg, 0x6b259ffd);
            strcpy(cfg.channels[0].name, "SFNarrow");
            cfg.channels[1].enabled = true;
            strcpy(cfg.channels[1].name, "Amigos");
            cfg.channels[1].psk_len = 16;
            for (unsigned k = 0; k < 16; k++) {
                cfg.channels[1].psk[k] = (uint8_t)(k + 10);
            }
            mesh_config_save(&cfg);
            os_app_open("meshtastic");
            settle(60);
            step("position UI: location opens under My node",
                mesh_ui_click(N_STR[lang][N_MY_NODE]) && mesh_ui_click(N_STR[lang][N_LOCATION]));
            step("position UI: overview contains channel permissions",
                find_by_text(lv_screen_active(), N_STR[lang][N_POS_CHANNELS]) != NULL);
            mesh_ui_shot("position-overview-off", lang, wide);
            audit_all_layers("position-overview", OS_LANG_LABELS[lang]);
            step("position UI: private channel opens by its name", mesh_ui_click("Amigos"));
            lv_obj_t *dd = position_ui_test_dropdown(N_STR[lang][N_POS_PREC]);
            step("position UI: private precision starts disabled and includes exact",
                dd && lv_obj_has_state(dd, LV_STATE_DISABLED) && lv_dropdown_get_option_count(dd) == 8);
            step("position UI: channel permission can be tapped by its label",
                mesh_telemetry_tap(N_STR[lang][N_POS_ALLOW]));
            mesh_config_load(&cfg);
            step("position UI: local permission leaves master and public channel off",
                cfg.channels[1].position_precision == 11 && !cfg.position_enabled &&
                    !cfg.channels[0].position_precision);
            if (dd) {
                lv_dropdown_set_selected(dd, 7);
                lv_obj_send_event(dd, LV_EVENT_VALUE_CHANGED, NULL);
            }
            mesh_config_load(&cfg);
            step("position UI: exact private permission is saved", cfg.channels[1].position_precision == 32);
            os_ui_set_rotation_mode(wide ? 0 : 90);
            settle(50);
            step("position UI: rotating preserves the selected channel and precision",
                find_by_text(lv_screen_active(), "Amigos") && dd && lv_dropdown_get_selected(dd) == 7);
            os_ui_set_rotation_mode(wide ? 90 : 0);
            settle(50);
            step("position UI: toggle title and helper fit beside its switch",
                position_ui_test_text_fits(lv_screen_active()));
            mesh_ui_shot("position-private-ready", lang, wide);
            audit_all_layers("position-private", OS_LANG_LABELS[lang]);
            os_view_pop();
            settle(600);
            step("position UI: returning refreshes the permitted channel summary",
                find_by_text(lv_screen_active(), N_STR[lang][N_POS_EXACT]) != NULL);
            step("position UI: public channel opens", mesh_ui_click("SFNarrow"));
            step("position UI: public sharing can be enabled independently",
                mesh_telemetry_tap(N_STR[lang][N_POS_ALLOW]));
            dd = position_ui_test_dropdown(N_STR[lang][N_POS_PREC]);
            step("position UI: public precision excludes exact and fine choices",
                dd && lv_dropdown_get_option_count(dd) == 5);
            if (dd) {
                lv_dropdown_set_selected(dd, 4);
                lv_obj_send_event(dd, LV_EVENT_VALUE_CHANGED, NULL);
            }
            mesh_config_load(&cfg);
            step("position UI: public ceiling is 15 bits",
                cfg.channels[0].position_precision == 15 && cfg.channels[1].position_precision == 32);
            mesh_ui_shot("position-public-ceiling", lang, wide);
            audit_all_layers("position-public", OS_LANG_LABELS[lang]);
            step("position UI: public permission can be revoked by its label",
                mesh_telemetry_tap(N_STR[lang][N_POS_ALLOW]));
            os_view_pop();
            settle(600);
            step("position UI: master switch responds to its label", mesh_telemetry_tap(N_STR[lang][N_POS]));
            mesh_config_load(&cfg);
            step("position UI: first permitted private channel is selected",
                cfg.position_enabled && mesh_config_position_channel(&cfg) == 1 && !cfg.telemetry_enabled);
            mesh_ui_shot("position-overview-private", lang, wide);
            audit_all_layers("position-overview-on", OS_LANG_LABELS[lang]);
            step("position UI: shared schedule opens", position_ui_test_tap_row(N_STR[lang][N_POS_SCHEDULE]));
            dd = position_ui_test_dropdown(N_STR[lang][N_POS_EVERY]);
            if (dd) {
                lv_dropdown_set_selected(dd, 2);
                lv_obj_send_event(dd, LV_EVENT_VALUE_CHANGED, NULL);
            }
            step("position UI: movement switch responds to its label",
                mesh_telemetry_tap(N_STR[lang][N_POS_MOVE]));
            lv_obj_t *distance = position_ui_test_dropdown(N_STR[lang][N_POS_DIST]);
            mesh_config_load(&cfg);
            step("position UI: common schedule preserves channel consent",
                cfg.position_interval_s == 3600 && !cfg.position_smart &&
                    cfg.channels[1].position_precision == 32 && distance &&
                    lv_obj_has_state(distance, LV_STATE_DISABLED));
            step("position UI: movement toggle keeps its full helper inside the row",
                position_ui_test_text_fits(lv_screen_active()));
            mesh_ui_shot("position-schedule", lang, wide);
            audit_all_layers("position-schedule", OS_LANG_LABELS[lang]);
            os_view_pop();
            settle(80);
            step("position UI: switching off master preserves the private preference",
                mesh_telemetry_tap(N_STR[lang][N_POS]));
            mesh_config_load(&cfg);
            step("position UI: everything stops without erasing channel precision",
                !cfg.position_enabled && cfg.channels[1].position_precision == 32 &&
                    mesh_config_position_channel(&cfg) == -1);
            os_app_home();
        }
    }
    os_i18n_set_lang(OS_LANG_EN);
    os_ui_set_rotation_mode(0);
}
