#include "app_meshtastic_i18n_B.inc"

static lv_obj_t *beacon_ui_dropdown(const char *label)
{
    lv_obj_t *text = find_by_text(lv_screen_active(), label);
    if (!text) {
        return NULL;
    }
    lv_obj_t *parent = lv_obj_get_parent(text);
    for (uint32_t i = 0; i < lv_obj_get_child_count(parent); i++) {
        lv_obj_t *child = lv_obj_get_child(parent, i);
        if (lv_obj_check_type(child, &lv_dropdown_class)) {
            return child;
        }
    }
    return NULL;
}
static void beacon_ui_select(lv_obj_t *dd, uint32_t choice)
{
    step("beacon UI: dropdown is present", dd != NULL);
    if (!dd) {
        return;
    }
    lv_dropdown_set_selected(dd, choice);
    lv_obj_send_event(dd, LV_EVENT_VALUE_CHANGED, NULL);
    settle(50);
}
static void run_mesh_beacon_ui_test(void)
{
    os_app_home();
    os_radio_set(OS_RADIO_MESH, false);
    settle(600);
    for (int lang = 0; lang < OS_LANG_COUNT; lang++) {
        for (int wide = 0; wide < 2; wide++) {
            os_app_home();
            os_i18n_set_lang((os_lang_t)lang);
            os_ui_set_keyboard_landscape(false);
            os_ui_set_rotation_mode(wide ? 90 : 0);
            mesh_config_t cfg;
            mesh_test_config_defaults(&cfg, 0x6b259ffd);
            cfg.channels[1] = cfg.channels[0];
            strcpy(cfg.channels[1].name, "Excursion");
            cfg.channels[1].psk_len = 32;
            memset(cfg.channels[1].psk, 0x42, 32);
            strcpy(cfg.beacon_message, "Join our local mesh.");
            mesh_config_reprepare(&cfg);
            mesh_config_save(&cfg);
            os_app_open("meshtastic");
            settle(60);
            step("beacon UI: entry integrated into My node",
                mesh_ui_click(N_STR[lang][N_MY_NODE]) && mesh_ui_click(B_STR[lang][B_TITLE]));
            mesh_config_load(&cfg);
            step("beacon UI: opening keeps broadcast off and no selected channel",
                !cfg.beacon_enabled && cfg.beacon_channel == UINT8_MAX);
            step("beacon UI: send action is visible",
                find_by_text(lv_screen_active(), B_STR[lang][B_EMIT]) != NULL);
            mesh_ui_shot("beacon-off", lang, wide);
            audit_all_layers("mesh-beacon-off", OS_LANG_LABELS[lang]);
            lv_obj_t *picker = beacon_ui_dropdown(B_STR[lang][B_CHANNEL]);
            if (picker) {
                lv_obj_scroll_to_view_recursive(picker, LV_ANIM_OFF);
                settle(30);
                lv_area_t area;
                lv_obj_get_coords(picker, &area);
                tap((area.x1 + area.x2) / 2, (area.y1 + area.y2) / 2, 80);
                settle(30);
                step("beacon UI: native channel picker opens by touch", lv_dropdown_is_open(picker));
                lv_obj_t *list = lv_dropdown_get_list(picker);
                const int row = lv_font_get_line_height(lv_obj_get_style_text_font(list, LV_PART_MAIN)) +
                                lv_obj_get_style_text_line_space(list, LV_PART_MAIN);
                step("beacon UI: picker rows meet the touch floor", row >= OS_TOUCH_FLOOR);
                lv_area_t bounds;
                lv_obj_get_coords(list, &bounds);
                step("beacon UI: picker remains inside the panel",
                    bounds.x1 >= 0 && bounds.y1 >= 0 &&
                        bounds.x2 < lv_display_get_horizontal_resolution(NULL) &&
                        bounds.y2 < lv_display_get_vertical_resolution(NULL));
                mesh_ui_shot("beacon-picker", lang, wide);
                audit_all_layers("mesh-beacon-picker", OS_LANG_LABELS[lang]);
                lv_dropdown_close(picker);
            }
            beacon_ui_select(picker, 2);
            lv_obj_t *message = mesh_ui_textarea(lv_screen_active());
            step("beacon UI: editable message is present", message != NULL);
            if (message) {
                lv_textarea_set_text(message, "12345678901234567890123456789012345678901234567890123456789ñ");
                step("beacon UI: message limit preserves complete UTF-8",
                    strlen(lv_textarea_get_text(message)) == 59);
                lv_obj_send_event(message, LV_EVENT_READY, NULL);
                mesh_config_load(&cfg);
                step("beacon UI: completed prose is saved", strlen(cfg.beacon_message) == 59);
                lv_textarea_set_text(message, "Join our local mesh.");
                lv_obj_send_event(message, LV_EVENT_READY, NULL);
            }
            step("beacon UI: private key disclosure is explicit",
                find_by_text(lv_screen_active(), B_STR[lang][B_PRIVATE_NOTE]) != NULL);
            step("beacon UI: manual sharing asks for confirmation",
                mesh_ui_click(B_STR[lang][B_EMIT]) && os_modal_is_open());
            mesh_ui_shot("beacon-confirm", lang, wide);
            audit_all_layers("mesh-beacon-confirm", OS_LANG_LABELS[lang]);
            step("beacon UI: cancel leaves the channel unauthorized", mesh_ui_click(B_STR[lang][B_CANCEL]));
            mesh_config_load(&cfg);
            step("beacon UI: canceled dialog does not authorize or schedule",
                !cfg.beacon_enabled && !mesh_beacon_authorized(&cfg));
            step("beacon UI: master label opens disclosure confirmation",
                mesh_air_ui_toggle(B_STR[lang][B_PERIODIC]));
            step("beacon UI: scheduling uses an explicit confirmation",
                os_modal_is_open() && mesh_ui_click(B_STR[lang][B_CONFIRM_PERIODIC]));
            mesh_config_load(&cfg);
            step("beacon UI: confirmed schedule is persisted",
                cfg.beacon_enabled && mesh_beacon_authorized(&cfg));
            beacon_ui_select(beacon_ui_dropdown(B_STR[lang][B_EVERY]), 4);
            mesh_config_load(&cfg);
            step("beacon UI: interval persists independently", cfg.beacon_interval_s == 86400);
            mesh_ui_shot("beacon-periodic", lang, wide);
            audit_all_layers("mesh-beacon-periodic", OS_LANG_LABELS[lang]);
            os_view_pop();
            settle(40);
            char span[40], summary[120];
            svc_mesh_fmt_span(span, sizeof span, 86400);
            snprintf(summary, sizeof summary, "%s · %s", B_STR[lang][B_PERIODIC], span);
            step("beacon UI: My node summary reflects the accepted schedule",
                find_by_text(lv_screen_active(), summary) != NULL);
            step("beacon UI: saved settings can be reopened", mesh_ui_click(B_STR[lang][B_TITLE]));
            step("beacon UI: master label turns the schedule off",
                mesh_air_ui_toggle(B_STR[lang][B_PERIODIC]));
            mesh_config_load(&cfg);
            step("beacon UI: disabling keeps the accepted channel",
                !cfg.beacon_enabled && mesh_beacon_authorized(&cfg));
            step("beacon UI: radio-off send has explicit feedback",
                mesh_ui_click(B_STR[lang][B_EMIT]) &&
                    find_by_text(lv_screen_active(), B_STR[lang][B_NO_RADIO]));
            beacon_ui_select(beacon_ui_dropdown(B_STR[lang][B_CHANNEL]), 1);
            mesh_config_load(&cfg);
            step("beacon UI: selecting a different channel resets disclosure consent",
                !cfg.beacon_enabled && !mesh_beacon_authorized(&cfg));
            os_app_home();

        /* The community generator uses a custom modem and an explicit
         * float32 869.618 MHz. Neither is expressible by a MeshBeacon offer. */
            mesh_test_config_defaults(&cfg, 0x6b259ffd);
            step("beacon UI: community profile applies", mesh_config_apply_community(&cfg, "SFNarrow"));
            cfg.override_freq_hz = 869617981;
            mesh_config_save(&cfg);
            os_app_open("meshtastic");
            settle(60);
            step("beacon UI: SFNarrow still opens My node", mesh_ui_click(N_STR[lang][N_MY_NODE]));
            step("beacon UI: SFNarrow omits the invitation section",
                find_by_text(lv_screen_active(), B_STR[lang][B_TITLE]) == NULL &&
                    find_by_text(lv_screen_active(), "B_UNSUPPORTED") == NULL);
            step("beacon UI: location and telemetry remain accessible",
                find_by_text(lv_screen_active(), N_STR[lang][N_LOCATION]) &&
                    find_by_text(lv_screen_active(), N_STR[lang][N_TELEMETRY]));
            mesh_ui_shot("beacon-sfnarrow-hidden", lang, wide);
            audit_all_layers("mesh-beacon-sfnarrow", OS_LANG_LABELS[lang]);
            mesh_config_load(&cfg);
            step("beacon UI: generator frequency and opt-outs are preserved",
                cfg.override_freq_hz == 869617981 && !cfg.beacon_enabled && !cfg.telemetry_enabled &&
                    !cfg.position_enabled && !strcmp(cfg.channels[0].name, "SFNarrow"));
            os_app_home();
            cfg.override_freq_hz = 0;
            mesh_config_save(&cfg);
            os_app_open("meshtastic");
            settle(60);
            step("beacon UI: exact-slot custom modem also omits invitations",
                mesh_ui_click(N_STR[lang][N_MY_NODE]) &&
                    find_by_text(lv_screen_active(), B_STR[lang][B_TITLE]) == NULL);
            os_app_home();
            mesh_test_config_defaults(&cfg, 0x6b259ffd);
            strcpy(cfg.preset, "LongSlow");
            cfg.override_freq_hz = 869580000;
            mesh_config_save(&cfg);
            os_app_open("meshtastic");
            settle(60);
            step("beacon UI: off-grid standard preset omits invitations",
                mesh_ui_click(N_STR[lang][N_MY_NODE]) &&
                    find_by_text(lv_screen_active(), B_STR[lang][B_TITLE]) == NULL);
            os_app_home();
            mesh_test_config_defaults(&cfg, 0x6b259ffd);
            mesh_config_save(&cfg);
            os_app_open("meshtastic");
            settle(60);
            step("beacon UI: compatible profile restores the invitation section",
                mesh_ui_click(N_STR[lang][N_MY_NODE]) &&
                    find_by_text(lv_screen_active(), B_STR[lang][B_TITLE]) != NULL);
        /* Refuse a stale entry if a profile changes before its callback. */
            cfg.override_freq_hz = 869617981;
            cfg.use_preset = false;
            cfg.bandwidth_hz = 62500;
            cfg.spread_factor = 7;
            cfg.coding_rate = 5;
            mesh_config_save(&cfg);
            const int depth = os_view_depth();
            step("beacon UI: stale invitation entry cannot open unsupported settings",
                mesh_ui_click(B_STR[lang][B_TITLE]) && os_view_depth() == depth &&
                    find_by_text(lv_screen_active(), B_STR[lang][B_EMIT]) == NULL);
            os_app_home();
        }
    }
    os_i18n_set_lang(OS_LANG_EN);
    os_ui_set_rotation_mode(0);
    os_app_home();
}
