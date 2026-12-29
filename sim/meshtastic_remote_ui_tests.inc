#include "app_meshtastic_i18n_R.inc"
static void run_mesh_remote_ui_test(void)
{
    os_app_home();
    os_radio_set(OS_RADIO_MESH, false);
    settle(600);
    mesh_config_t cfg;
    mesh_test_config_defaults(&cfg, 0x6b259ffd);
    mesh_config_save(&cfg);
    os_radio_set(OS_RADIO_MESH, true);
    svc_mesh_start();
    svc_mesh_reconfigure();
    for (int i = 0; i < 400 && !svc_mesh_running(); i++) {
        settle(5);
    }
    settle(800);
    mesh_nodedb_clear();
    const uint32_t peer = 0x8a62558c;
    mesh_nodedb_heard(peer, (uint32_t)time(NULL), -65, 7, 0);
    mesh_nodedb_set_user(peer, "Station Sierra", "SIER", 43);
    /* Literal payloads: complete envelope and scalar wire values. */
    static const struct {
        uint8_t bytes[14];
        size_t len;
    } fixtures[] = {{{0x12, 2, 8, 82}, 4}, {{0x1a, 5, 13, 0, 0, 0xa0, 0x41}, 7},
        {{0x22, 3, 0x68, 0xe4, 4}, 5}, {{0x2a, 5, 0x1d, 0, 0, 0xa0, 0x40}, 7},
        {{0x3a, 9, 8, 72, 16, 98, 29, 0, 0, 0x13, 0x42}, 11}, {{0x5a, 5, 13, 0x9a, 0x99, 0xd9, 0x40}, 7},
        {{0x42, 2, 0x30, 125}, 4}, {{0x32, 2, 0x20, 124}, 4}, {{0x4a, 2, 8, 8}, 4}};
    for (unsigned k = 0; k < sizeof fixtures / sizeof fixtures[0]; k++) {
        uint8_t frame[255];
        mesh_header_t h = {.from = peer,
            .to = MESH_NODE_BROADCAST,
            .id = 0x74000000 + k,
            .hop_start = 3,
            .hop_limit = 3,
            .relay_node = (uint8_t)peer};
        mesh_data_t d = {.portnum = 67, .payload = fixtures[k].bytes, .payload_len = fixtures[k].len};
        size_t len = mesh_msg_build(&cfg.channels[0], &h, &d, frame, sizeof frame);
        mesh_phy_fake_receive(frame, len, -65, 7);
    }
    /* Populate every declared scalar for layout/font coverage, independently
     * of the wire-meaning checks in the host and service suites. */
    const uint8_t variants[] = {2, 3, 4, 5, 7, 11, 8, 6, 9};
    for (unsigned k = 0; k < sizeof variants; k++) {
        mesh_telemetry_report_t full = {.variant = variants[k]};
        for (unsigned f = 1; f <= 41; f++) {
            const mesh_telemetry_field_t *desc = mesh_telemetry_field(variants[k], (uint8_t)f);
            if (!desc || desc->wire == MESH_PB_BYTES) {
                continue;
            }
            full.values[full.count++] = (mesh_telemetry_value_t){.field = (uint8_t)f,
                .integer = variants[k] == 8 && f >= 6 && f <= 8 ? 125 : 82,
                .real = 18.6f};
        }
        mesh_telemetry_store(peer, (uint32_t)time(NULL), &full);
    }
    const int titles[] = {R_KIND_DEVICE, R_KIND_ENVIRONMENT, R_KIND_AIR, R_KIND_POWER, R_KIND_HEALTH,
        R_KIND_SOIL, R_KIND_HOST, R_KIND_LOCAL, R_KIND_TRAFFIC};
    for (int lang = 0; lang < OS_LANG_COUNT; lang++) {
        for (int wide = 0; wide < 2; wide++) {
            os_app_home();
            os_i18n_set_lang((os_lang_t)lang);
            os_ui_set_keyboard_landscape(false);
            os_ui_set_rotation_mode(wide ? 90 : 0);
            const int before = mesh_phy_fake_sent_count();
            os_app_open("meshtastic");
            settle(60);
            step("remote UI: node detail reachable",
                mesh_ui_click(M_STR[lang][M_NODES]) && mesh_ui_click("Station Sierra"));
            step("remote UI: integrated query actions exist",
                find_by_text(lv_screen_active(), R_STR[lang][R_POSITION]) &&
                    find_by_text(lv_screen_active(), R_STR[lang][R_TELEMETRY]));
            lv_obj_t *label = find_by_text(lv_screen_active(), R_STR[lang][R_TITLE]);
            if (label) {
                lv_obj_scroll_to_view_recursive(lv_obj_get_parent(label), LV_ANIM_OFF);
            }
            mesh_ui_shot("remote-controls", lang, wide);
            audit_all_layers("mesh-remote-controls", OS_LANG_LABELS[lang]);
            for (unsigned k = 0; k < sizeof titles / sizeof titles[0]; k++) {
                lv_obj_t *dd = mesh_ui_dropdown(lv_screen_active());
                step("remote UI: report type dropdown exists", dd != NULL);
                if (!dd) {
                    break;
                }
                lv_dropdown_set_selected(dd, k);
                lv_obj_send_event(dd, LV_EVENT_VALUE_CHANGED, NULL);
                settle(30);
                step("remote UI: selecting a report shows its category",
                    find_by_text(lv_screen_active(), R_STR[lang][titles[k]]) != NULL);
                step("remote UI: known reports have readings",
                    !find_by_text(lv_screen_active(), R_STR[lang][R_EMPTY]));
                if (k == 6) {
                    step("remote UI: host load is divided by 100",
                        find_by_text(lv_screen_active(), lang == OS_LANG_EN ? "1.25" : "1,25") != NULL);
                }
                lv_obj_t *received = find_by_text(lv_screen_active(), R_STR[lang][R_RECEIVED]);
                if (received) {
                    lv_obj_scroll_to_view_recursive(lv_obj_get_parent(received), LV_ANIM_OFF);
                }
                if (k == 2 || k == 3 || k == 4) {
                    char shot[40];
                    snprintf(shot, sizeof shot, "remote-readings-%u", k);
                    mesh_ui_shot(shot, lang, wide);
                }
                audit_all_layers("mesh-remote-readings", OS_LANG_LABELS[lang]);
            }
            lv_obj_t *picker = mesh_ui_dropdown(lv_screen_active());
            if (picker) {
                lv_obj_scroll_to_view_recursive(picker, LV_ANIM_OFF);
                settle(30);
                lv_area_t area;
                lv_obj_get_coords(picker, &area);
                tap((area.x1 + area.x2) / 2, (area.y1 + area.y2) / 2, 80);
                settle(30);
                step("remote UI: tapping picker opens options", lv_dropdown_is_open(picker));
                lv_obj_t *list = lv_dropdown_get_list(picker);
                lv_obj_scroll_to_y(list, 0, LV_ANIM_OFF);
                lv_obj_update_layout(list);
                const int row = lv_font_get_line_height(lv_obj_get_style_text_font(list, LV_PART_MAIN)) +
                                lv_obj_get_style_text_line_space(list, LV_PART_MAIN);
                step("remote UI: dropdown options meet touch floor", row >= OS_TOUCH_FLOOR);
                lv_area_t bounds;
                lv_obj_get_coords(list, &bounds);
                step("remote UI: picker stays inside display",
                    bounds.x1 >= 0 && bounds.x2 < lv_display_get_horizontal_resolution(NULL) &&
                        bounds.y1 >= 0 && bounds.y2 < lv_display_get_vertical_resolution(NULL));
                mesh_ui_shot("remote-picker", lang, wide);
                audit_all_layers("mesh-remote-picker", OS_LANG_LABELS[lang]);
                lv_dropdown_close(picker);
            }
            step("remote UI: opening and choosing reports never transmit",
                mesh_phy_fake_sent_count() == before);
            if (lang == OS_LANG_EN && !wide) {
                svc_mesh_test_expire_queries();
                step(
                    "remote UI: explicit location label sends query", mesh_ui_click(R_STR[lang][R_POSITION]));
                for (int i = 0; i < 400 && mesh_phy_fake_sent_count() == before; i++) {
                    settle(5);
                }
                step("remote UI: query produces radio traffic", mesh_phy_fake_sent_count() > before);
                svc_mesh_test_expire_queries();
                settle(300);
                step("remote UI: timeout is visible",
                    find_by_text(lv_screen_active(), R_STR[lang][R_TIMEOUT]) != NULL ||
                        find_by_text(lv_screen_active(), R_STR[lang][R_QUEUED]) != NULL);
            }
        }
    }
    os_app_home();
    os_i18n_set_lang(OS_LANG_EN);
    os_ui_set_rotation_mode(0);
    os_radio_set(OS_RADIO_MESH, false);
}
