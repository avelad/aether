/* Every Settings detail uses the documented margins, typography and targets.
 * The expectations are the design guide's geometry and known user inputs. */
#include "../components/app_settings/settings_internal.h"
static const char *DETAIL_TITLES[6][21] = {
    {"Network", "Bluetooth", "Air traffic", "Meshtastic", "Antennas", "Display", "Sound & haptics",
        "Home & wallpaper", "Control center", "Lock screen", "Notifications", "Language", "Date & time",
        "Keyboard", "GNSS", "Sensors", "Maps", "Power & battery", "Storage", "About", "Factory reset"},
    {"Red", "Bluetooth", "Tráfico aéreo", "Meshtastic", "Antenas", "Pantalla", "Sonido y háptica",
        "Inicio y fondo", "Centro de control", "Bloqueo", "Notificaciones", "Idioma", "Fecha y hora",
        "Teclado", "GNSS", "Sensores", "Mapas", "Energía y batería", "Almacenamiento", "Acerca de",
        "Restablecer de fábrica"},
    {"Réseau", "Bluetooth", "Trafic aérien", "Meshtastic", "Antennes", "Affichage", "Son et vibreur",
        "Accueil et fond", "Centre de contrôle", "Écran de verrouillage", "Notifications", "Langue",
        "Date et heure", "Clavier", "GNSS", "Capteurs", "Cartes", "Alimentation et batterie", "Stockage",
        "À propos", "Réinitialisation d'usine"},
    {"Netzwerk", "Bluetooth", "Flugverkehr", "Meshtastic", "Antennen", "Anzeige", "Ton und Haptik",
        "Start und Hintergrund", "Kontrollzentrum", "Sperrbildschirm", "Mitteilungen", "Sprache",
        "Datum und Uhrzeit", "Tastatur", "GNSS", "Sensoren", "Karten", "Energie und Akku", "Speicher", "Über",
        "Werkseinstellungen"},
    {"Rete", "Bluetooth", "Traffico aereo", "Meshtastic", "Antenne", "Schermo", "Suono e vibrazione",
        "Home e sfondo", "Centro di controllo", "Schermata di blocco", "Notifiche", "Lingua", "Data e ora",
        "Tastiera", "GNSS", "Sensori", "Mappe", "Alimentazione e batteria", "Archiviazione", "Info",
        "Ripristino di fabbrica"},
    {"Rede", "Bluetooth", "Tráfego aéreo", "Meshtastic", "Antenas", "Ecrã", "Som e vibração",
        "Início e fundo", "Centro de controlo", "Ecrã de bloqueio", "Notificações", "Idioma", "Data e hora",
        "Teclado", "GNSS", "Sensores", "Mapas", "Energia e bateria", "Armazenamento", "Acerca de",
        "Restauro de fábrica"},
};
/* Covered views remain mounted, so inspect the most recently pushed one. */
static lv_obj_t *detail_view(lv_obj_t *o, const char *title)
{
    if (lv_obj_check_type(o, &lv_label_class) && !strcmp(lv_label_get_text(o), title) &&
        lv_obj_get_style_text_font(o, 0) == &aether_font_32) {
        return lv_obj_get_parent(o);
    }
    for (uint32_t i = lv_obj_get_child_count(o); i > 0; --i) {
        lv_obj_t *view = detail_view(lv_obj_get_child(o, i - 1), title);
        if (view) {
            return view;
        }
    }
    return NULL;
}
static void detail_shot(const char *name, int lang, int wide, bool bottom)
{
    const char *dir = getenv("AETHER_SETTINGS_SHOTS");
    if (!dir || lang > 1) {
        return;
    }
    char path[512];
    snprintf(path, sizeof path, "%s/%s-%d-%d-%s.bmp", dir, name, lang, wide, bottom ? "bottom" : "top");
    lv_refr_now(NULL);
    step("detail screenshot saved", os_ui_sim_screenshot(path));
}
/* A single-line input deliberately scrolls its text under the field bounds.
 * Its outer field must fit; labels in every other container must fit too. */
static void detail_clipping(lv_obj_t *o, const char *name)
{
    if (lv_obj_is_hidden(o)) {
        return;
    }
    if (lv_obj_check_type(o, &lv_label_class) || lv_obj_check_type(o, &lv_textarea_class)) {
        lv_obj_t *parent = lv_obj_get_parent(o);
        if (parent && lv_obj_get_width(o) > lv_obj_get_content_width(parent) + 2) {
            printf("E details: %s \"%s\" (%d) exceeds its container (%d)\n", name,
                lv_obj_check_type(o, &lv_label_class) ? lv_label_get_text(o) : "field", (int)lv_obj_get_width(o),
                (int)lv_obj_get_content_width(parent));
            s_clip_bad++;
        }
    }
    if (lv_obj_check_type(o, &lv_textarea_class)) {
        return;
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); ++i) {
        detail_clipping(lv_obj_get_child(o, i), name);
    }
}
static void detail_validate(lv_obj_t *view, const char *name, int lang, int wide)
{
    step("named detail exists", view != NULL);
    if (!view) {
        return;
    }
    int fonts = s_audit_bad + s_theme_bad, clip = s_clip_bad, small = s_small_target, off = s_offscreen;
    audit_obj(view, name, LANG_NAME[lang]);
    detail_clipping(view, name);
    check_touch(view, "settings", name, 0);
    check_offscreen(view, name, LANG_NAME[lang]);
    step("detail fonts contain all localized glyphs", fonts == s_audit_bad + s_theme_bad);
    step("detail labels fit containers", clip == s_clip_bad && off == s_offscreen);
    step("detail controls meet 88px target floor", small == s_small_target);
    step("detail has 32px lateral margins",
        lv_obj_get_style_pad_left(view, 0) == 32 && lv_obj_get_style_pad_right(view, 0) == 32);
    detail_shot(name, lang, wide, false);
    int bottom = lv_obj_get_scroll_bottom(view);
    if (bottom > 0) {
        lv_obj_scroll_to_y(view, LV_COORD_MAX, LV_ANIM_OFF);
        settle(12);
        step("detail bottom is reachable", lv_obj_get_scroll_bottom(view) <= 1);
        detail_shot(name, lang, wide, true);
        lv_obj_scroll_to_y(view, 0, LV_ANIM_OFF);
        settle(5);
    }
}
static void detail_reset(void)
{
    while (os_view_depth() > 1) {
        os_view_pop();
    }
    os_app_open("settings");
    settle(5);
}
static void detail_push(void (*create)(lv_obj_t *), const char *title, const char *name, int lang, int wide)
{
    detail_reset();
    const os_view_t v = {.on_create = create};
    os_view_push(&v);
    settle(30);
    detail_validate(detail_view(lv_screen_active(), title), name, lang, wide);
}
static bool detail_saved_string(const char *ns, const char *key, const char *expected)
{
    nvs_handle_t h;
    char value[256] = "";
    size_t length = sizeof value;
    if (nvs_open(ns, NVS_READONLY, &h) != ESP_OK) {
        return false;
    }
    esp_err_t err = nvs_get_str(h, key, value, &length);
    nvs_close(h);
    return err == ESP_OK && !strcmp(value, expected);
}
static int run_settings_details_test(void)
{
    if (!harness_boot()) {
        return 1;
    }
    harness_unlock();
    s_story_fail = 0;
    os_ui_set_keyboard_landscape(false);
    setenv("AETHER_KEYBOARD", "1", 1);
    os_airplane_set(false);
    os_radio_set(OS_RADIO_WIFI, true);
    svc_scan_start();
    settle(600);
    svc_scan_poll(lv_tick_get());
    if (!getenv("AETHER_SETTINGS_FORMS_ONLY")) {
        for (int lang = 0; lang < 6; ++lang) {
            os_i18n_set_lang((os_lang_t)lang);
            for (int wide = 0; wide < 2; ++wide) {
                os_ui_set_rotation_mode(wide ? 90 : 0);
                settle(20);
                for (int page = 0; page < 21; ++page) {
                    if (page == 4 && !settings_antenna_present()) {
                        continue;
                    }
                    detail_reset();
                    app_settings_open_section(DETAIL_TITLES[lang][page]);
                    settle(30);
                    printf("I details: lang=%d wide=%d page=%s\n", lang, wide, DETAIL_TITLES[lang][page]);
                    step("detail opens", os_view_depth() == 2);
                    char name[24];
                    snprintf(name, sizeof name, "page-%02d", page);
                    detail_validate(
                        detail_view(lv_screen_active(), DETAIL_TITLES[lang][page]), name, lang, wide);
                }
                detail_push(settings_vendor_detail, settings_d(D_VDB), "vendors", lang, wide);
                detail_push(settings_aircraft_detail, settings_d(D_ADB), "aircraft", lang, wide);
                detail_push(settings_eth_detail, settings_d(D_ETH), "ethernet", lang, wide);
                detail_push(settings_wifi_detail, settings_d(D_WIFI), "wifi", lang, wide);
                lv_obj_t *wifi = detail_view(lv_screen_active(), settings_d(D_WIFI));
                step("network info opens by pointer", personal_press(wifi, AETHER_SYM_INFO));
                settle(30);
                detail_validate(
                    detail_view(lv_screen_active(), "Aether-layout-test"), "network-info", lang, wide);
                os_view_pop();
                settle(20);
                step("hidden-network entry opens", click_text(settings_d(D_JOIN_HIDDEN)));
                settle(30);
                detail_validate(
                    detail_view(lv_screen_active(), settings_d(D_JOIN_HIDDEN)), "hidden", lang, wide);
                for (int cred = 0; cred < 3; ++cred) {
                    detail_reset();
                    app_settings_open_wifi_join("Aether-layout-test", cred);
                    settle(30);
                    char name[24];
                    snprintf(name, sizeof name, "join-%d", cred);
                    detail_validate(detail_view(lv_screen_active(), "Aether-layout-test"), name, lang, wide);
                }
                detail_reset();
                step("connected fixture joins", svc_net_wifi_join("Aether-layout-test", "known-password"));
                wifi_test_wait_join();
                detail_push(settings_wifi_detail, settings_d(D_WIFI), "wifi-connected", lang, wide);
                lv_obj_t *connected = detail_view(lv_screen_active(), settings_d(D_WIFI));
                step("connected network opens by pointer", reset_test_press(connected, "Aether-layout-test"));
                settle(30);
                detail_validate(
                    detail_view(lv_screen_active(), "Aether-layout-test"), "connected-network", lang, wide);
                svc_net_wifi_disconnect();
            }
        }
    }
    os_i18n_set_lang(OS_LANG_EN);
    os_ui_set_rotation_mode(0);
    personal_open("About");
    lv_obj_t *view = detail_view(lv_screen_active(), "About");
    int index = 0;
    lv_obj_t *name = personal_test_field(view, &index);
    step("device name field exists", name != NULL);
    if (name) {
        lv_textarea_set_text(name, "Aether test");
        step("name saves by real pointer", personal_press(view, "Save"));
        step("name saved feedback matches the operation",
            wifi_test_visible("Name saved") && !strcmp(os_setup_device_name(), "Aether test"));
        step("name matches independent NVS record", detail_saved_string("setup", "name", "Aether test"));
        personal_wait_ms(3200);
        step("name success expires", !wifi_test_visible("Name saved"));
    }
    personal_open("Language");
    view = detail_view(lv_screen_active(), "Language");
    lv_obj_t *dd = settings_test_dropdown(view), *apply = personal_button(view, "Apply and restart");
    step("language requires an explicit action", dd && apply && lv_obj_has_state(apply, LV_STATE_DISABLED));
    if (dd && apply) {
        lv_dropdown_set_selected(dd, OS_LANG_ES);
        lv_obj_send_event(dd, LV_EVENT_VALUE_CHANGED, NULL);
        step("language selection is a draft",
            os_i18n_lang() == OS_LANG_EN && !lv_obj_has_state(apply, LV_STATE_DISABLED));
        os_ui_set_rotation_mode(90);
        settle(30);
        step("rotation preserves language draft", lv_dropdown_get_selected(dd) == OS_LANG_ES);
    }
    personal_open("Maps");
    view = detail_view(lv_screen_active(), "Maps");
    if (board_sd_mounted()) {
        index = 0;
        lv_obj_t *url = personal_test_field(view, &index);
        index = 1;
        lv_obj_t *key = personal_test_field(view, &index);
        step("provider fields exist", url && key);
        if (url && key) {
            lv_textarea_set_text(url, "https://example.org/{z}/{x}/{y}.jpg");
            lv_textarea_set_text(key, "Exact-case-Key");
            step("provider Save pointer works", personal_press(view, "Save"));
            step("provider stores both fields",
                !strcmp(svc_tiles_url(), "https://example.org/{z}/{x}/{y}.jpg") &&
                    !strcmp(svc_tiles_apikey(), "Exact-case-Key"));
            step("provider matches independent NVS records",
                detail_saved_string("tiles", "url", "https://example.org/{z}/{x}/{y}.jpg") &&
                    detail_saved_string("tiles", "key", "Exact-case-Key"));
            personal_wait_ms(3200);
            step("provider success expires", !wifi_test_visible("Changes saved"));
            step("cache delete asks by real pointer",
                personal_press(view, "Delete cached tiles") && find_by_text(lv_layer_top(), "Delete the saved tiles?") != NULL);
            step("cancelling the cache delete closes the question",
                personal_press(lv_layer_top(), "Cancel") && !os_modal_is_open() &&
                    !wifi_test_visible("Deleted"));
            personal_press(view, "Delete cached tiles");
            personal_press(lv_layer_top(), "Delete");
            step("cache delete keeps its detail open", os_view_depth() == 2 && wifi_test_visible("Deleted"));
            personal_wait_ms(3200);
            step("delete success expires", !wifi_test_visible("Deleted"));
            lv_textarea_set_text(url, "invalid-provider");
            personal_press(view, "Save");
            step("invalid provider preserves saved configuration",
                !strcmp(svc_tiles_url(), "https://example.org/{z}/{x}/{y}.jpg") &&
                    wifi_test_visible("Enter an HTTP or HTTPS URL with {z}, {x} and {y}."));
        }
    }
    /* Exhaust the host NVS with missing destination keys. Successful memory
     * changes alone are insufficient evidence that the form was persisted. */
    nvs_handle_t full, setup, tiles;
    if (nvs_open("details_full", NVS_READWRITE, &full) == ESP_OK &&
        nvs_open("setup", NVS_READWRITE, &setup) == ESP_OK &&
        nvs_open("tiles", NVS_READWRITE, &tiles) == ESP_OK) {
        nvs_erase_key(setup, "name");
        nvs_erase_key(tiles, "url");
        nvs_erase_key(tiles, "key");
        int filled = 0;
        char key[24];
        for (; filled < 512; ++filled) {
            snprintf(key, sizeof key, "fill%d", filled);
            if (nvs_set_i32(full, key, filled) != ESP_OK) {
                break;
            }
        }
        step("form storage failure fixture reaches capacity", filled > 0 && filled < 512);
        step("failed identity save preserves the active name",
            !os_setup_set_device_name("Rejected name") && !strcmp(os_setup_device_name(), "Aether test"));
        step("failed provider save preserves active configuration",
            !svc_tiles_set_provider("https://rejected.test/{z}/{x}/{y}.jpg", "rejected") &&
                !strcmp(svc_tiles_url(), "https://example.org/{z}/{x}/{y}.jpg") &&
                !strcmp(svc_tiles_apikey(), "Exact-case-Key"));
        for (int i = 0; i < filled; ++i) {
            snprintf(key, sizeof key, "fill%d", i);
            nvs_erase_key(full, key);
        }
        nvs_close(full);
        nvs_close(setup);
        nvs_close(tiles);
        step("identity storage recovers", os_setup_set_device_name("Aether test"));
        step("provider storage recovers",
            svc_tiles_set_provider("https://example.org/{z}/{x}/{y}.jpg", "Exact-case-Key"));
    } else {
        step("form storage failure fixture opens", false);
    }
    detail_reset();
    printf("settings details: %d failed\n", s_story_fail);
    return s_story_fail ? 1 : 0;
}
