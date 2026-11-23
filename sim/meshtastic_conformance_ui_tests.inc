static void run_mesh_conformance_ui_test(void)
{
    os_app_home();
    os_radio_set(OS_RADIO_MESH, false);
    settle(500);
    mesh_config_t cfg;
    mesh_test_config_defaults(&cfg, 0x6b259ffd);
    cfg.signature_policy = MESH_SIGNATURE_BALANCED;
    mesh_config_save(&cfg);
    os_radio_set(OS_RADIO_MESH, true);
    svc_mesh_start();
    svc_mesh_reconfigure();
    settle(1200);
    const uint32_t peer = 0x8a62558c;
    uint8_t pub[32];
    mesh_pkc_public(SECURITY_PEER_PRIV, pub);
    mesh_nodedb_set_user(peer, "Remote node", "RN", 0);
    mesh_nodedb_set_pkc(peer, pub);
    for (int lang = 0; lang < OS_LANG_COUNT; lang++) {
        for (int wide = 0; wide < 2; wide++) {
            os_app_home();
            os_i18n_set_lang(lang);
            os_ui_set_rotation_mode(wide ? 90 : 0);
            settle(80);
            mesh_nodedb_set_messageable(peer, true, true);
            os_notify_drop_ref("meshtastic", "d8a62558c");
            os_notify_drop_ref("meshtastic", "c0");
            os_notify_post_ref("meshtastic", OS_NOTE_INFO, "Remote node", "Message", "d8a62558c");
            os_notify_activate(0);
            settle(350);
            lv_obj_t *note = find_visible(lv_screen_active(), M_STR[lang][M_DM_UNMESSAGEABLE]);
            lv_obj_t *compose = mesh_ui_textarea(lv_screen_active());
            lv_obj_t *send = find_visible(lv_screen_active(), AETHER_SYM_SEND);
            if (send) {
                send = lv_obj_get_parent(send);
            }
            step("composer: peer refusal is visible and disables sending",
                note && mesh_ui_inside(note) && compose && lv_obj_has_state(compose, LV_STATE_DISABLED) &&
                    send && lv_obj_has_state(send, LV_STATE_DISABLED));
            mesh_ui_shot("composer-refused", lang, wide);
            mesh_nodedb_set_messageable(peer, true, false);
            settle(900);
            step("composer: a new acceptance enables an open thread",
                compose && send && !lv_obj_has_state(compose, LV_STATE_DISABLED) &&
                    !lv_obj_has_state(send, LV_STATE_DISABLED));
            os_app_home();
            os_notify_drop_ref("meshtastic", "d8a62558c");
            os_notify_drop_ref("meshtastic", "c0");
            os_notify_post_ref("meshtastic", OS_NOTE_INFO, "LongFast", "Message", "c0");
            os_notify_activate(0);
            settle(300);
            compose = mesh_ui_textarea(lv_screen_active());
            send = find_visible(lv_screen_active(), AETHER_SYM_SEND);
            if (send) {
                send = lv_obj_get_parent(send);
            }
            char draft[170];
            memset(draft, 'x', 169);
            draft[169] = 0;
            if (compose) {
                lv_textarea_set_text(compose, draft);
            }
            settle(80);
            char expected[160];
            snprintf(expected, sizeof expected, M_STR[lang][M_TX_BYTE_LIMIT], 169u, 166u);
            note = find_visible(lv_screen_active(), expected);
            step("composer: actual byte budget blocks sending without discarding the draft",
                note && mesh_ui_inside(note) && compose && !strcmp(lv_textarea_get_text(compose), draft) &&
                    send && lv_obj_has_state(send, LV_STATE_DISABLED));
            mesh_ui_shot("composer-byte-limit", lang, wide);
            if (compose) {
                lv_textarea_set_text(compose, "Within budget");
            }
            settle(50);
            step("composer: reducing the draft restores sending",
                send && !lv_obj_has_state(send, LV_STATE_DISABLED));
        }
    }
    os_app_home();
    os_radio_set(OS_RADIO_MESH, false);
    settle(500);
}
