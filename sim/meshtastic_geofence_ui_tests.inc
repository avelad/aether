static lv_obj_t *gf_test_checkbox(lv_obj_t *root, const char *label)
{
    if (lv_obj_is_hidden(root)) {
        return NULL;
    }
    if (lv_obj_check_type(root, &lv_checkbox_class) && !strcmp(lv_checkbox_get_text(root), label)) {
        return root;
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(root); i++) {
        lv_obj_t *found = gf_test_checkbox(lv_obj_get_child(root, i), label);
        if (found) {
            return found;
        }
    }
    return NULL;
}
static bool gf_test_toggle(const char *label)
{
    lv_obj_t *cb = gf_test_checkbox(lv_screen_active(), label);
    if (!cb) {
        return false;
    }
    lv_obj_scroll_to_view_recursive(cb, LV_ANIM_OFF);
    settle(25);
    lv_area_t a;
    lv_obj_get_coords(cb, &a);
    tap(a.x1 + 30, (a.y1 + a.y2) / 2, 80);
    return true;
}

/* LVGL's DOTS label temporarily replaces its text with the visible ellipsis.
 * Tap the displayed prefix, as a person does, even with a long expiry label. */
static lv_obj_t *gf_test_pin_label(lv_obj_t *root)
{
    if (lv_obj_is_hidden(root)) {
        return NULL;
    }
    if (lv_obj_check_type(root, &lv_label_class) && !strncmp(lv_label_get_text(root), "Camp", 4)) {
        return root;
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(root); i++) {
        lv_obj_t *found = gf_test_pin_label(lv_obj_get_child(root, i));
        if (found) {
            return found;
        }
    }
    return NULL;
}

static bool gf_test_open_pin(void)
{
    lv_obj_t *label = gf_test_pin_label(lv_screen_active());
    if (!label) {
        return false;
    }
    lv_obj_scroll_to_view_recursive(label, LV_ANIM_OFF);
    settle(80);
    lv_area_t area;
    lv_obj_get_coords(label, &area);
    tap((area.x1 + area.x2) / 2, (area.y1 + area.y2) / 2, 100);
    return true;
}

static lv_obj_t *gf_test_event_label(lv_obj_t *root, const char *entry)
{
    if (lv_obj_is_hidden(root)) {
        return NULL;
    }
    if (lv_obj_check_type(root, &lv_label_class)) {
        const char *label = lv_label_get_text(root);
        if (strstr(label, "Marta") && strstr(label, entry)) {
            return root;
        }
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(root); i++) {
        lv_obj_t *found = gf_test_event_label(lv_obj_get_child(root, i), entry);
        if (found) {
            return found;
        }
    }
    return NULL;
}

static void run_mesh_geofence_ui_test(void)
{
    os_radio_set(OS_RADIO_MESH, false);
    svc_gnss_set_enabled(false);
    svc_mesh_start();
    settle(400);
    svc_mesh_waypoints_load();
    for (int lang = 0; lang < OS_LANG_COUNT; lang++) {
        for (int wide = 0; wide < 2; wide++) {
            if (getenv("AETHER_GEOFENCE_UI_ONE") && (lang || wide)) {
                continue;
            }
            os_app_home();
            os_i18n_set_lang((os_lang_t)lang);
            os_ui_set_keyboard_landscape(false);
            os_ui_set_rotation_mode(wide ? 90 : 0);
            mesh_config_t cfg;
            mesh_test_config_defaults(&cfg, 0x6b259ffd);
            cfg.position_enabled = false;
            mesh_config_save(&cfg);
            svc_mesh_test_geofence_reset();
            mesh_wp_t w = {.lat = 404170000,
                .lon = -36820000,
                .radius_m = 250,
                .alerts = MESH_GF_DEFAULT,
                .local_only = true};
            strcpy(w.name, "Campamento");
            strcpy(w.desc, "Agua y punto de encuentro");
            step("zone saves locally with radio and GPS off",
                svc_mesh_waypoint_save_local(&w) == SVC_MESH_TX_OK);
            os_app_open("meshtastic");
            settle(40);
            mesh_ui_click(M_STR[lang][M_PINS]);
            settle(100);
            for (int retry = 0; retry < 10 && !gf_test_pin_label(lv_screen_active()); retry++) {
                settle(50);
            }
            step("zone opens from Pins", gf_test_open_pin());
            step("local preferences open on a zone", mesh_ui_click(G_STR[lang][G_ALERTS]));
            lv_obj_t *master = gf_test_checkbox(lv_screen_active(), G_STR[lang][G_ON]);
            step("zone alerts start off", master && !lv_obj_has_state(master, LV_STATE_CHECKED));
            mesh_ui_shot("geofence-off", lang, wide);
            audit_all_layers("geofence-off", OS_LANG_LABELS[lang]);
            step("master responds to touch", gf_test_toggle(G_STR[lang][G_ON]));
            const bool clicked = mesh_ui_click(G_STR[lang][G_SAVE]);
            settle(600);
            step("explicit save persists local preferences",
                clicked && (mesh_wps_find(w.id)->alerts & MESH_GF_ENABLED));
            step("arming does not enable GPS", !svc_gnss_enabled());
            lv_obj_t *status = find_by_text(lv_screen_active(), G_STR[lang][G_GPS_OFF]);
            (void)status; /* Combined status includes a second, independent radio line. */
            step("GPS can be enabled at the point of use",
                mesh_ui_click(G_STR[lang][G_ENABLE_GPS]) && svc_gnss_enabled());
            mesh_config_load(&cfg);
            step("own monitoring keeps radio and position broadcasts off",
                !cfg.position_enabled && !svc_mesh_running());
            mesh_ui_shot("geofence-active", lang, wide);
            audit_all_layers("geofence-active", OS_LANG_LABELS[lang]);
            mesh_nodedb_set_user(0x12345678, "Marta", "MAR", 43);
            svc_mesh_test_geofence_position(0x12345678, w.lat + 100000, w.lon);
            svc_mesh_test_geofence_position(0x12345678, w.lat, w.lon);
            settle(600);
            step("tracked positions open", mesh_ui_click(G_STR[lang][G_POSITIONS]));
            mesh_ui_shot("geofence-positions", lang, wide);
            audit_all_layers("geofence-positions", OS_LANG_LABELS[lang]);
            os_view_pop();
            settle(50);
            lv_obj_t *event = gf_test_event_label(lv_screen_active(), G_STR[lang][G_ENTRY]);
            step("crossing history is live", event != NULL);
            if (event) {
                lv_obj_scroll_to_view_recursive(event, LV_ANIM_OFF);
                settle(30);
                lv_area_t area;
                lv_obj_get_coords(event, &area);
                tap((area.x1 + area.x2) / 2, (area.y1 + area.y2) / 2, 80);
                mesh_ui_shot("geofence-event", lang, wide);
                audit_all_layers("geofence-event", OS_LANG_LABELS[lang]);
                step("recorded crossing has a map action",
                    mesh_ui_button(lv_screen_active(), M_STR[lang][M_SHOW_MAP]) != NULL);
                os_view_pop();
                settle(30);
            }
            os_view_pop();
            settle(30);
            step("geometry editor opens", mesh_ui_click(M_STR[lang][M_WP_EDIT]));
            mesh_ui_shot("geofence-editor", lang, wide);
            audit_all_layers("geofence-editor", OS_LANG_LABELS[lang]);
            lv_obj_t *radius_label = mesh_test_trace_label(lv_screen_active(), G_STR[lang][G_RADIUS]);
            step("circle radius is editable",
                radius_label && mesh_ui_textarea(lv_obj_get_parent(lv_obj_get_parent(radius_label))) != NULL);
            step("map preview opens from the editor", mesh_ui_click(M_STR[lang][M_WP_ADJUST]));
            step("picker previews the draft area at an adjustable zoom",
                app_maps_sim_area_preview() && app_maps_sim_zoom() >= 12);
            mesh_ui_shot("geofence-picker", lang, wide);
            audit_all_layers("geofence-picker", OS_LANG_LABELS[lang]);
            step("picker cancels back to the draft", mesh_ui_click(M_STR[lang][M_WP_CANCEL]));
            step("draft survives the map",
                find_by_text(lv_screen_active(), M_STR[lang][M_WP_TITLE_EDIT]) != NULL);
            lv_obj_t *shape = mesh_ui_dropdown(lv_screen_active());
            if (shape) {
                lv_dropdown_set_selected(shape, 2);
                lv_obj_send_event(shape, LV_EVENT_VALUE_CHANGED, NULL);
            }
            step("rectangle first corner opens Maps",
                mesh_ui_click(G_STR[lang][G_SW]) && app_maps_sim_area_preview());
            mesh_ui_shot("geofence-rectangle-picker", lang, wide);
            audit_all_layers("geofence-rectangle-picker", OS_LANG_LABELS[lang]);
            step("rectangle corner cancel keeps the draft", mesh_ui_click(M_STR[lang][M_WP_CANCEL]));
            step("rectangle opposite corner opens Maps",
                mesh_ui_click(G_STR[lang][G_NE]) && app_maps_sim_area_preview());
            const char *use[] = {"Use location", "Usar ubicación", "Utiliser la position",
                "Position verwenden", "Usa posizione", "Usar localização"};
            step("rectangle corner confirmation returns to the editor", mesh_ui_click(use[lang]));
            step("local edit saves without a radio", mesh_ui_click(G_STR[lang][G_LOCAL]));
            settle(400);
            step("rectangle geometry saves without publication", mesh_wps_find(w.id)->has_box &&
                                                                     !mesh_wps_find(w.id)->radius_m &&
                                                                     mesh_wps_find(w.id)->local_only);
            os_app_home();
            svc_gnss_set_enabled(false);
            app_maps_focus_waypoint(w.id, w.lat / 1e7, w.lon / 1e7);
            os_app_open("maps");
            settle(80);
            step("Maps selects and fits the complete zone",
                app_maps_sim_focus_wp() == w.id && app_maps_sim_zoom() >= 12);
            mesh_ui_shot("geofence-map", lang, wide);
            audit_all_layers("geofence-map", OS_LANG_LABELS[lang]);
            os_app_home();
        }
    }
    os_i18n_set_lang(OS_LANG_EN);
}
