/* Approved personal-settings layouts: pointer actions, persistence and lifecycle. */
static void personal_wait_ms(uint32_t ms)
{
    uint32_t start = lv_tick_get();
    while (lv_tick_elaps(start) < ms) {
        settle(1);
    }
}
static lv_obj_t *personal_view(lv_obj_t *o, const char *title)
{
    if (lv_obj_check_type(o, &lv_label_class) && !strcmp(lv_label_get_text(o), title) &&
        lv_obj_get_style_text_font(o, LV_PART_MAIN) == &aether_font_32) {
        return lv_obj_get_parent(o);
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); ++i) {
        lv_obj_t *view = personal_view(lv_obj_get_child(o, i), title);
        if (view) {
            return view;
        }
    }
    return NULL;
}
static lv_obj_t *personal_button(lv_obj_t *root, const char *text)
{
    if (lv_obj_check_type(root, &lv_label_class) && !strcmp(lv_label_get_text(root), text) &&
        lv_obj_check_type(lv_obj_get_parent(root), &lv_button_class)) {
        return lv_obj_get_parent(root);
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(root); ++i) {
        lv_obj_t *b = personal_button(lv_obj_get_child(root, i), text);
        if (b) {
            return b;
        }
    }
    return NULL;
}
static bool personal_press(lv_obj_t *root, const char *text)
{
    lv_obj_t *b = personal_button(root, text);
    return reset_test_press(b ? b : root, text);
}
static void personal_test_shot(const char *name, int lang, int wide)
{
    const char *dir = getenv("AETHER_PERSONAL_SHOTS");
    if (!dir) {
        return;
    }
    char path[512];
    snprintf(path, sizeof path, "%s/%s-%d-%d.bmp", dir, name, lang, wide);
    lv_refr_now(NULL);
    step("personal screenshot saved", os_ui_sim_screenshot(path));
}
static lv_obj_t *personal_test_field(lv_obj_t *o, int *index)
{
    if (lv_obj_check_type(o, &lv_textarea_class) && (*index)-- == 0) {
        return o;
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); ++i) {
        lv_obj_t *found = personal_test_field(lv_obj_get_child(o, i), index);
        if (found) {
            return found;
        }
    }
    return NULL;
}
static lv_obj_t *personal_field(int index)
{
    return personal_test_field(lv_screen_active(), &index);
}
static void personal_open(const char *title)
{
    while (os_view_depth() > 1) {
        os_view_pop();
    }
    os_app_open("settings");
    app_settings_open_section(title);
    settle(80);
    step("personal detail opens", os_view_depth() == 2);
}
static int run_settings_personal_test(void)
{
    for (int f = 0; f < 3000 && !os_app_count(); ++f) {
        settle(1);
    }
    if (!os_app_count()) {
        return 1;
    }
    harness_unlock();
    s_story_fail = 0;
    const char *titles[6][3] = {
        {"Home & wallpaper", "Lock screen", "GNSS"},
        {"Inicio y fondo", "Bloqueo", "GNSS"},
        {"Accueil et fond", "Écran de verrouillage", "GNSS"},
        {"Start und Hintergrund", "Sperrbildschirm", "GNSS"},
        {"Home e sfondo", "Schermata di blocco", "GNSS"},
        {"Início e fundo", "Ecrã de bloqueio", "GNSS"},
    };
    uint32_t bg_was = app_launcher_bg();
    bool gps_was = svc_gnss_enabled();
    int rotation_was = os_ui_rotation_mode();
    os_lang_t lang_was = os_i18n_lang();
    bool kbd_was = os_ui_keyboard_landscape();
    os_ui_set_keyboard_landscape(false);
    char pin_was[16] = "";
    nvs_handle_t saved_nvs;
    if (nvs_open("lock", NVS_READONLY, &saved_nvs) == ESP_OK) {
        size_t length = sizeof pin_was;
        nvs_get_str(saved_nvs, "pin", pin_was, &length);
        nvs_close(saved_nvs);
    }
    os_lock_set_pin("");
    const char *restart_titles[] = {"Restart receiver", "Reiniciar receptor", "Redémarrer le récepteur",
        "Empfänger neu starten", "Riavvia ricevitore", "Reiniciar recetor"};
    const char *cancel_titles[] = {"Cancel", "Cancelar", "Annuler", "Abbrechen", "Annulla", "Cancelar"};
    for (int lang = 0; lang < 6; ++lang) {
        os_i18n_set_lang((os_lang_t)lang);
        for (int w = 0; w < 2; ++w) {
            os_ui_set_rotation_mode(w ? 90 : 0);
            for (int page = 0; page < 3; ++page) {
                personal_open(titles[lang][page]);
                lv_obj_t *view = personal_view(lv_screen_active(), titles[lang][page]);
                int fonts = s_audit_bad + s_theme_bad, clipped = s_clip_bad, small = s_small_target;
                audit_obj(view, "settings-personal", LANG_NAME[lang]);
                check_clipping(view, "settings-personal");
                check_touch(view, "settings", "personal", 0);
                step("personal localized fonts fit", s_audit_bad + s_theme_bad == fonts);
                step("personal labels fit their containers", s_clip_bad == clipped);
                step("personal touch targets meet 88px", s_small_target == small);
                char name[32];
                snprintf(name, sizeof name, "detail-%d", page);
                personal_test_shot(name, lang, w);
                if (page == 2) {
                    svc_gnss_set_enabled(true);
                    settle(240);
                    step("localized diagnostics opens",
                        personal_press(view, restart_titles[lang]) && os_modal_is_open());
                    int modal_fonts = s_audit_bad + s_theme_bad, modal_small = s_small_target;
                    audit_obj(lv_layer_top(), "settings-personal-modal", LANG_NAME[lang]);
                    check_touch(lv_layer_top(), "settings", "modal", 0);
                    step("localized restart modal fonts and targets",
                        modal_fonts == s_audit_bad + s_theme_bad && modal_small == s_small_target);
                    personal_test_shot("restart-localized", lang, w);
                    step("localized Cancel closes diagnostics",
                        personal_press(lv_layer_top(), cancel_titles[lang]) && !os_modal_is_open());
                }
                if (page == 1) {
                    lv_obj_t *a = personal_field(0), *b = personal_field(1);
                    step("PIN has two password fields",
                        a && b && lv_textarea_get_password_mode(a) && lv_textarea_get_password_mode(b));
                    if (a && b) {
                        lv_textarea_set_text(a, "123456");
                        lv_textarea_set_text(b, "654321");
                        os_ui_set_rotation_mode(w ? 0 : 90);
                        settle(80);
                        step("rotation preserves PIN widgets and drafts",
                            a == personal_field(0) && b == personal_field(1) &&
                                !strcmp(lv_textarea_get_text(a), "123456") &&
                                !strcmp(lv_textarea_get_text(b), "654321"));
                        os_ui_set_rotation_mode(w ? 90 : 0);
                        settle(80);
                    }
                }
            }
        }
    }
    os_i18n_set_lang(OS_LANG_EN);
    os_ui_set_rotation_mode(0);
    personal_open("Home & wallpaper");
    step("color label is a pointer target", personal_press(lv_screen_active(), "Blue"));
    step("selected color is persisted", app_launcher_bg() == 0x14243a);
    step("reset is named for the order", personal_press(lv_screen_active(), "Reset order"));
    step("reset shows local success", find_by_text(lv_screen_active(), "Order reset") &&
                                          lv_obj_is_visible(find_by_text(lv_screen_active(), "Order reset")));
    step("reset preserves background", app_launcher_bg() == 0x14243a);
    lv_obj_t *reset_button = find_by_text(lv_screen_active(), "Reset order");
    personal_wait_ms(1000);
    step("success remains readable for one second",
        lv_obj_is_visible(find_by_text(lv_screen_active(), "Order reset")));
    personal_press(lv_screen_active(), "Reset order");
    personal_wait_ms(2200);
    step("repeated action restarts success lifetime",
        lv_obj_is_visible(find_by_text(lv_screen_active(), "Order reset")));
    personal_wait_ms(1000);
    step("success expires after three seconds",
        !lv_obj_is_visible(find_by_text(lv_screen_active(), "Order reset")));
    step("action label is stable", reset_button == find_by_text(lv_screen_active(), "Reset order"));
    personal_open("Lock screen");
    lv_obj_t *a = personal_field(0), *b = personal_field(1);
    lv_textarea_set_text(a, "123456");
    lv_textarea_set_text(b, "654321");
    step("PIN mismatch is submitted by pointer", personal_press(lv_screen_active(), "Save PIN"));
    step("mismatch keeps the PIN unset",
        !os_lock_has_pin() && find_by_text(lv_screen_active(), "The PINs do not match."));
    lv_textarea_set_text(b, "123456");
    personal_press(lv_screen_active(), "Save PIN");
    step("matching PIN is applied and drafts cleared", os_lock_check_pin("123456") && os_lock_has_pin() &&
                                                           !lv_textarea_get_text(a)[0] &&
                                                           !lv_textarea_get_text(b)[0]);
    nvs_handle_t h;
    char persisted[16] = "";
    size_t len = sizeof persisted;
    if (nvs_open("lock", NVS_READONLY, &h) == ESP_OK) {
        nvs_get_str(h, "pin", persisted, &len);
        nvs_close(h);
    }
    step("saved PIN matches independent NVS value", !strcmp(persisted, "123456"));
    /* Exhaust host NVS with a missing PIN key to exercise a real write failure. */
    nvs_handle_t full_nvs, pin_nvs;
    if (nvs_open("personal_full", NVS_READWRITE, &full_nvs) == ESP_OK &&
        nvs_open("lock", NVS_READWRITE, &pin_nvs) == ESP_OK) {
        nvs_erase_key(pin_nvs, "pin");
        int filled = 0;
        char key[24];
        for (; filled < 512; ++filled) {
            snprintf(key, sizeof key, "fill%d", filled);
            if (nvs_set_i32(full_nvs, key, filled) != ESP_OK) {
                break;
            }
        }
        step("storage failure fixture reaches capacity", filled > 0 && filled < 512);
        lv_textarea_set_text(a, "654321");
        lv_textarea_set_text(b, "654321");
        personal_press(lv_screen_active(), "Save PIN");
        step("failed save preserves the active PIN and reports the error",
            os_lock_check_pin("123456") && !os_lock_check_pin("654321") &&
                find_by_text(lv_screen_active(), "Could not save. Try again."));
        for (int i = 0; i < filled; ++i) {
            snprintf(key, sizeof key, "fill%d", i);
            nvs_erase_key(full_nvs, key);
        }
        nvs_close(full_nvs);
        nvs_close(pin_nvs);
        step("PIN storage recovers after freeing space", os_lock_set_pin("123456"));
        lv_textarea_set_text(a, "");
        lv_textarea_set_text(b, "");
    } else {
        step("storage failure fixture opens", false);
    }
    personal_press(lv_screen_active(), "Remove PIN");
    step("removal opens a modal", os_modal_is_open());
    int index = 0;
    lv_obj_t *current = personal_test_field(lv_layer_top(), &index);
    if (current) {
        lv_textarea_set_text(current, "000000");
        personal_press(lv_layer_top(), "Remove PIN");
        step("wrong current PIN cannot remove protection",
            os_lock_has_pin() && find_by_text(lv_layer_top(), "Incorrect PIN."));
        lv_textarea_set_text(current, "123456");
        personal_press(lv_layer_top(), "Remove PIN");
        step("correct current PIN removes protection", !os_lock_has_pin() && !os_modal_is_open());
    } else {
        step("current PIN field exists", false);
    }
    svc_gnss_set_enabled(true);
    for (int w = 0; w < 2; ++w) {
        os_ui_set_rotation_mode(w ? 90 : 0);
        personal_open("GNSS");
        step("diagnostics opens by label pointer",
            personal_press(lv_screen_active(), "Restart receiver") && os_modal_is_open());
        personal_test_shot("restart-options", 0, w);
        int fonts = s_audit_bad + s_theme_bad, small = s_small_target;
        audit_obj(lv_layer_top(), "settings-personal-modal", "EN");
        check_touch(lv_layer_top(), "settings", "modal", 0);
        step(
            "restart modal fonts and targets", fonts == s_audit_bad + s_theme_bad && small == s_small_target);
        step("Cancel closes diagnostics", personal_press(lv_layer_top(), "Cancel") && !os_modal_is_open());
        personal_press(lv_screen_active(), "Restart receiver");
        personal_press(lv_layer_top(), "Factory defaults");
        personal_press(lv_layer_top(), "Restart");
        step("factory mode requires confirmation",
            os_modal_is_open() && find_by_text(lv_layer_top(), "Reset receiver"));
        personal_test_shot("factory-confirm", 0, w);
        personal_press(lv_layer_top(), "Cancel");
        personal_press(lv_screen_active(), "Restart receiver");
        os_app_open("launcher");
        settle(80);
        step("leaving settings tears down its modal", !os_modal_is_open());
    }
    os_lock_set_pin(pin_was);
    app_launcher_set_bg(bg_was);
    svc_gnss_set_enabled(gps_was);
    os_ui_set_keyboard_landscape(kbd_was);
    os_i18n_set_lang(lang_was);
    os_ui_set_rotation_mode(rotation_was);
    printf("settings personal: %d failed\n", s_story_fail);
    return s_story_fail ? 1 : 0;
}
