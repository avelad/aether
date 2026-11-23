static bool mesh_air_ui_toggle(const char *text)
{
    lv_obj_t *label = find_by_text(lv_screen_active(), text);
    if (!label) {
        return false;
    }
    lv_obj_scroll_to_view_recursive(lv_obj_get_parent(label), LV_ANIM_OFF);
    settle(40);
    lv_area_t a;
    lv_obj_get_coords(label, &a);
    tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2, 80);
    return true;
}
static void run_mesh_air_ui_test(void)
{
    for (int lang = 0; lang < OS_LANG_COUNT; lang++) {
        for (int wide = 0; wide < 2; wide++) {
            os_app_home();
            os_i18n_set_lang((os_lang_t)lang);
            os_ui_set_keyboard_landscape(false);
            os_ui_set_rotation_mode(wide ? 90 : 0);
            mesh_config_t cfg;
            mesh_test_config_defaults(&cfg, 0x6b259ffd);
            mesh_config_save(&cfg);
            os_app_open("settings");
            app_settings_open_section("Meshtastic");
            settle(60);
            step("air UI: automatic listening is explained",
                find_by_text(lv_screen_active(), D_STR[lang][D_MESH_CAD_AUTO]) != NULL);
            step("air UI: congestion label toggles the saved preference",
                mesh_air_ui_toggle(D_STR[lang][D_MESH_CONGESTION]));
            mesh_config_load(&cfg);
            step("air UI: congestion can be disabled without enabling telemetry",
                !cfg.congestion_control && !cfg.telemetry_enabled);
            mesh_air_ui_toggle(D_STR[lang][D_MESH_CONGESTION]);
            mesh_config_load(&cfg);
            step("air UI: congestion can be restored", cfg.congestion_control);
            step("air UI: automatic hops label responds", mesh_air_ui_toggle(D_STR[lang][D_MESH_AUTO_HOPS]));
            mesh_config_load(&cfg);
            step("air UI: automatic hops can be disabled", !cfg.adaptive_hops);
            mesh_air_ui_toggle(D_STR[lang][D_MESH_AUTO_HOPS]);
            mesh_config_load(&cfg);
            step("air UI: automatic hops can be restored", cfg.adaptive_hops);
            mesh_ui_shot("air-controls", lang, wide);
            audit_all_layers("mesh-air-controls", OS_LANG_LABELS[lang]);
            lv_obj_t *util = find_by_text(lv_screen_active(), D_STR[lang][D_MESH_TX_UTIL]);
            step("air UI: actual TX and regional budget are separate",
                util && find_by_text(lv_screen_active(), D_STR[lang][D_MESH_AIRTIME]));
            if (util) {
                lv_obj_scroll_to_view_recursive(lv_obj_get_parent(util), LV_ANIM_OFF);
            }
            mesh_ui_shot("air-utilization", lang, wide);
            audit_all_layers("mesh-air-utilization", OS_LANG_LABELS[lang]);
            os_app_home();
            os_app_open("meshtastic");
            settle(60);
            step("air UI: telemetry still opens under My node",
                mesh_ui_click(N_STR[lang][N_MY_NODE]) && mesh_ui_click(N_STR[lang][N_TELEMETRY]));
            char expected[120];
            snprintf(expected, sizeof expected, "%s: —", N_STR[lang][N_EFFECTIVE_INTERVAL]);
            step("air UI: disabled telemetry has no effective schedule",
                find_by_text(lv_screen_active(), expected) != NULL);
            mesh_ui_shot("air-telemetry-off", lang, wide);
            audit_all_layers("mesh-air-telemetry", OS_LANG_LABELS[lang]);
            os_app_home();
            os_app_open("meshtastic");
            settle(60);
            step("air UI: location still opens under My node",
                mesh_ui_click(N_STR[lang][N_MY_NODE]) && mesh_ui_click(N_STR[lang][N_LOCATION]));
            step("air UI: location schedule is a separate detail",
                mesh_air_ui_toggle(N_STR[lang][N_POS_SCHEDULE]));
            step("air UI: disabled location has no effective schedule",
                find_by_text(lv_screen_active(), expected) != NULL);
            mesh_ui_shot("air-location-off", lang, wide);
            audit_all_layers("mesh-air-location", OS_LANG_LABELS[lang]);
        }
    }
    os_app_home();
    os_i18n_set_lang(OS_LANG_EN);
    os_ui_set_rotation_mode(0);
}
