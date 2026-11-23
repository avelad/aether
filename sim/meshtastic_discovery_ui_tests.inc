#include "app_meshtastic_i18n_J.inc"
static unsigned discovery_ui_name_count(lv_obj_t *root, const char *name)
{
    if (lv_obj_is_hidden(root)) {
        return 0;
    }
    unsigned count = lv_obj_check_type(root, &lv_label_class) && !strcmp(lv_label_get_text(root), name);
    for (uint32_t i = 0; i < lv_obj_get_child_count(root); i++) {
        count += discovery_ui_name_count(lv_obj_get_child(root, i), name);
    }
    return count;
}
static void discovery_ui_centered(const char *caption)
{
    lv_obj_t *label = find_by_text(os_modal_is_open() ? lv_layer_top() : lv_screen_active(), caption);
    bool ok = label != NULL;
    if (label) {
        lv_obj_t *button = lv_obj_get_parent(label);
        lv_area_t a, b;
        lv_obj_get_coords(label, &a);
        lv_obj_get_coords(button, &b);
        ok = abs((a.x1 + a.x2) - (b.x1 + b.x2)) <= 2 && abs((a.y1 + a.y2) - (b.y1 + b.y2)) <= 2 &&
             a.x1 >= b.x1 && a.x2 <= b.x2 && a.y1 >= b.y1 && a.y2 <= b.y2 &&
             lv_obj_get_height(button) >= OS_ROW_MIN;
    }
    step("discovery UI: action caption fits and is centred", ok);
}
static void discovery_ui_metrics(const char *caption)
{
    lv_obj_t *label = find_by_text(lv_screen_active(), caption);
    bool ok = label != NULL;
    if (label) {
        lv_obj_t *row = lv_obj_get_parent(label), *value = lv_obj_get_child(row, 1);
        lv_area_t a, b, r;
        lv_obj_get_coords(label, &a);
        lv_obj_get_coords(value, &b);
        lv_obj_get_coords(row, &r);
        ok = a.x2 < b.x1 && a.x1 >= r.x1 && b.x2 <= r.x2 && a.y1 >= r.y1 && a.y2 <= r.y2 && b.y1 >= r.y1 &&
             b.y2 <= r.y2;
    }
    step("discovery UI: metric label and value fit without overlap", ok);
}
static lv_obj_t *discovery_ui_result(lv_obj_t *root, const char *name)
{
    if (lv_obj_is_hidden(root)) {
        return NULL;
    }
    if (lv_obj_check_type(root, &lv_label_class)) {
        const char *value = lv_label_get_text(root);
        const size_t n = strlen(name);
        if (!strncmp(value, name, n) && value[n] == '\n') {
            return root;
        }
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(root); i++) {
        lv_obj_t *found = discovery_ui_result(lv_obj_get_child(root, i), name);
        if (found) {
            return found;
        }
    }
    return NULL;
}
static lv_obj_t *discovery_ui_checkbox(lv_obj_t *root, const char *name)
{
    if (lv_obj_check_type(root, &lv_checkbox_class) && find_by_text(lv_obj_get_parent(root), name)) {
        return root;
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(root); i++) {
        lv_obj_t *found = discovery_ui_checkbox(lv_obj_get_child(root, i), name);
        if (found) {
            return found;
        }
    }
    return NULL;
}
static void discovery_ui_only_public(lv_obj_t *root)
{
    if (lv_obj_check_type(root, &lv_checkbox_class)) {
        if (find_by_text(lv_obj_get_parent(root), "LongFast")) {
            lv_obj_add_state(root, LV_STATE_CHECKED);
        } else {
            lv_obj_remove_state(root, LV_STATE_CHECKED);
        }
        lv_obj_send_event(root, LV_EVENT_VALUE_CHANGED, NULL);
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(root); i++) {
        discovery_ui_only_public(lv_obj_get_child(root, i));
    }
}
static void discovery_ui_complete(const mesh_config_t *home, bool receive)
{
    for (unsigned n = 0; n < 4 * MESH_DISCOVERY_MAX; n++) {
        svc_mesh_discovery_t session;
        svc_mesh_discovery_snapshot(&session);
        if (!session.active) {
            break;
        }
        if (session.state != SVC_MESH_DISCOVERY_LISTENING) {
            settle(150);
            continue;
        }
        const unsigned current = session.current;
        mesh_discovery_target_t target;
        svc_mesh_discovery_item(current, &target, NULL);
        if (receive) {
            mesh_config_t cfg = *home;
            if (target.kind != MESH_DISCOVERY_CURRENT) {
                mesh_test_config_defaults(&cfg, home->node_num);
                snprintf(cfg.preset, sizeof cfg.preset, "%s", target.name);
                mesh_config_default_primary(&cfg, &cfg.channels[0]);
                mesh_config_reprepare(&cfg);
            }
            discovery_incoming(&cfg, 0x7e000001 + current);
        }
        svc_mesh_test_discovery_due();
        for (unsigned i = 0; i < 600; i++) {
            settle(5);
            svc_mesh_discovery_snapshot(&session);
            if (!session.active || session.current != current) {
                break;
            }
        }
    }
    settle(650);
}
static void run_mesh_discovery_ui_test(void)
{
    os_app_home();
    os_radio_set(OS_RADIO_MESH, false);
    settle(500);
    mesh_config_t home;
    mesh_test_config_defaults(&home, 0x6b259ffd);
    mesh_config_apply_community(&home, "SFNarrow");
    home.override_freq_hz = 869617981u;
    mesh_config_save(&home);
    os_radio_set(OS_RADIO_MESH, true);
    svc_mesh_start();
    svc_mesh_reconfigure();
    settle(1500);
    for (int lang = 0; lang < OS_LANG_COUNT; lang++) {
        for (int wide = 0; wide < 2; wide++) {
            if (getenv("AETHER_DISCOVERY_TEST_LANG") && lang != atoi(getenv("AETHER_DISCOVERY_TEST_LANG"))) {
                continue;
            }
            os_app_home();
            os_i18n_set_lang((os_lang_t)lang);
            os_ui_set_keyboard_landscape(false);
            os_ui_set_rotation_mode(wide ? 90 : 0);
            settle(60);
            step("discovery UI: catalog prepares", svc_mesh_discovery_prepare() == SVC_MESH_TX_OK);
            discovery_wait_ready();
            os_app_open("meshtastic");
            settle(60);
            step("discovery UI: reachable through My node",
                mesh_ui_click(N_STR[lang][N_MY_NODE]) && mesh_ui_click(J_STR[lang][J_TITLE]));
            step("discovery UI: complete compatible list includes LongSlow and LongMod",
                discovery_ui_checkbox(lv_screen_active(), "LongSlow") &&
                    discovery_ui_checkbox(lv_screen_active(), "LongMod"));
            step("discovery UI: active SFNarrow appears exactly once",
                discovery_ui_name_count(lv_screen_active(), "SFNarrow") == 1);
            lv_obj_t *choice = discovery_ui_checkbox(lv_screen_active(), "LongFast");
            const bool checked = choice && lv_obj_has_state(choice, LV_STATE_CHECKED);
            step("discovery UI: tapping a preset name toggles its checkbox",
                choice && mesh_ui_click("LongFast") && lv_obj_has_state(choice, LV_STATE_CHECKED) != checked);
            mesh_ui_click("LongFast");
            if (wide) {
                lv_obj_t *caption = find_by_text(lv_screen_active(), M_STR[lang][M_SEC_CHATS]);
                step("discovery UI: rail captions are centred within two lines",
                    caption && lv_obj_get_style_text_align(caption, LV_PART_MAIN) == LV_TEXT_ALIGN_CENTER &&
                        lv_obj_get_height(caption) <= 2 * aether_font_20.line_height);
            }
            mesh_ui_shot("discovery-setup", lang, wide);
            audit_all_layers("mesh-discovery-setup", OS_LANG_LABELS[lang]);
            discovery_ui_centered(J_STR[lang][J_START]);
            step("discovery UI: start by tapping the label", mesh_ui_click(J_STR[lang][J_START]));
            step("discovery UI: passive dwell starts", discovery_wait_state(SVC_MESH_DISCOVERY_LISTENING));
            settle(600);
            mesh_ui_shot("discovery-progress", lang, wide);
            audit_all_layers("mesh-discovery-progress", OS_LANG_LABELS[lang]);
            os_app_home();
            settle(50);
            step("discovery UI: leaving the app does not stop discovery", svc_mesh_discovery_active());
            os_app_open("meshtastic");
            settle(50);
            mesh_ui_click(N_STR[lang][N_MY_NODE]);
            mesh_ui_click(J_STR[lang][J_TITLE]);
            settle(50);
            step("discovery UI: reopen observes live session",
                find_by_text(lv_screen_active(), J_STR[lang][J_SCANNING]) != NULL);
            step("discovery UI: stop requests confirmation",
                mesh_ui_click(J_STR[lang][J_STOP]) && os_modal_is_open());
            mesh_ui_shot("discovery-stop", lang, wide);
            audit_all_layers("mesh-discovery-stop", OS_LANG_LABELS[lang]);
            discovery_ui_centered(J_STR[lang][J_STOP]);
            discovery_ui_centered(J_STR[lang][J_CANCEL]);
            step("discovery UI: cancel keeps listening",
                mesh_ui_click(J_STR[lang][J_CANCEL]) && svc_mesh_discovery_active());
            mesh_ui_click(J_STR[lang][J_STOP]);
            mesh_ui_click(J_STR[lang][J_STOP]);
            step("discovery UI: stop restores home", discovery_wait_state(SVC_MESH_DISCOVERY_STOPPED));
            settle(650);
            step("discovery UI: partial result is explicit",
                find_by_text(lv_screen_active(), J_STR[lang][J_PARTIAL]) != NULL);
            mesh_ui_shot("discovery-partial", lang, wide);
            step("discovery UI: silence is an observation rather than no-mesh claim",
                find_by_text(lv_screen_active(), J_STR[lang][J_QUIET]) != NULL);
            mesh_ui_shot("discovery-quiet", lang, wide);
            audit_all_layers("mesh-discovery-quiet", OS_LANG_LABELS[lang]);
            step("discovery UI: repeat returns to selection", mesh_ui_click(J_STR[lang][J_REPEAT]));
            discovery_wait_ready();
            settle(550);
            discovery_ui_only_public(lv_screen_active());
            mesh_ui_click(J_STR[lang][J_START]);
            discovery_wait_state(SVC_MESH_DISCOVERY_LISTENING);
            discovery_ui_complete(&home, true);
            mesh_ui_shot("discovery-results", lang, wide);
            audit_all_layers("mesh-discovery-results", OS_LANG_LABELS[lang]);
            lv_obj_t *lf = discovery_ui_result(lv_screen_active(), "LongFast");
            step(
                "discovery UI: heard public result opens detail", lf && mesh_ui_click(lv_label_get_text(lf)));
            mesh_ui_shot("discovery-detail", lang, wide);
            audit_all_layers("mesh-discovery-detail", OS_LANG_LABELS[lang]);
            discovery_ui_metrics(J_STR[lang][J_PACKETS]);
            discovery_ui_metrics(J_STR[lang][J_ELAPSED]);
            discovery_ui_centered(J_STR[lang][J_CHANGE]);
            step("discovery UI: changing mesh is a separate confirmed action",
                mesh_ui_click(J_STR[lang][J_CHANGE]) && os_modal_is_open());
            mesh_ui_shot("discovery-apply", lang, wide);
            audit_all_layers("mesh-discovery-apply", OS_LANG_LABELS[lang]);
            discovery_ui_centered(J_STR[lang][J_CHANGE]);
            discovery_ui_centered(J_STR[lang][J_CANCEL]);
            step("discovery UI: cancel leaves home configuration unchanged",
                mesh_ui_click(J_STR[lang][J_CANCEL]));
            mesh_config_t actual;
            mesh_config_load(&actual);
            step("discovery UI: exploring and previews do not change radio settings",
                actual.override_freq_hz == 869617981u && !strcmp(actual.community_profile, "SFNarrow"));
        }
    }
    os_app_home();
    os_radio_set(OS_RADIO_MESH, false);
    settle(500);
}
