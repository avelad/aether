/* Accepted reset design: 26 px body, 112/96 px actions, explicit cancellation.
 * Pointer presses exercise the labels; NVS sentinel values detect accidental erasure. */
#include "nvs.h"
#include "os_modal.h"

static bool reset_test_press(lv_obj_t *root, const char *text)
{
    lv_obj_t *label = find_by_text(root, text);
    if (!label) {
        return false;
    }
    lv_obj_scroll_to_view_recursive(label, LV_ANIM_OFF);
    settle(40);
    lv_area_t a;
    lv_obj_get_coords(label, &a);
    tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2, 40);
    return true;
}

static void reset_test_shot(const char *state, int language, int wide)
{
    const char *dir = getenv("AETHER_RESET_SHOTS");
    if (!dir) {
        return;
    }
    char path[512];
    snprintf(
        path, sizeof(path), "%s/reset-%d-%s-%s.bmp", dir, language, wide ? "landscape" : "portrait", state);
    lv_refr_now(NULL);
    step("reset screenshot saved", os_ui_sim_screenshot(path));
}

static void run_settings_reset_test(void)
{
    const char *titles[] = {"Factory reset", "Restablecer de fábrica", "Réinitialisation d'usine",
        "Werkseinstellungen", "Ripristino di fabbrica", "Restauro de fábrica"};
    const char *actions[] = {"Reset settings", "Restablecer ajustes", "Réinitialiser les réglages",
        "Einstellungen zurücksetzen", "Ripristina impostazioni", "Repor definições"};
    const char *cancel[] = {"Cancel", "Cancelar", "Annuler", "Abbrechen", "Annulla", "Cancelar"};
    const char *confirm[] = {"Reset", "Restablecer", "Réinitialiser", "Zurücksetzen", "Ripristina", "Repor"};
    nvs_handle_t sentinel;
    step("reset sentinel opens", nvs_open("reset_test", NVS_READWRITE, &sentinel) == ESP_OK);
    nvs_set_i32(sentinel, "keep", 731);
    nvs_commit(sentinel);
    for (int lang = 0; lang < OS_LANG_COUNT; ++lang) {
        os_i18n_set_lang((os_lang_t)lang);
        for (int wide = 0; wide < 2; ++wide) {
            os_ui_set_rotation_mode(wide ? 90 : 0);
            os_app_open("settings");
            settle(80);
            lv_obj_t *row = settings_test_row(titles[lang]);
            step("reset opens by pointer on the settings label",
                row && reset_test_press(row, titles[lang]) && os_view_depth() == 2);
            lv_obj_t *label = find_by_text(lv_screen_active(), actions[lang]);
            step("reset uses a 112 px action and 26 px type",
                label && lv_obj_get_height(lv_obj_get_parent(label)) == 112 &&
                    lv_obj_get_style_text_font(label, LV_PART_MAIN) == &aether_font_26);
            reset_test_shot("detail", lang, wide);
            step("reset opens confirmation by pointer",
                reset_test_press(lv_screen_active(), actions[lang]) && os_modal_is_open());
            lv_obj_t *yes = find_by_text(lv_layer_top(), confirm[lang]);
            lv_obj_t *no = find_by_text(lv_layer_top(), cancel[lang]);
            bool layout = yes && no;
            if (layout) {
                lv_area_t a, b;
                lv_obj_get_coords(lv_obj_get_parent(no), &a);
                lv_obj_get_coords(lv_obj_get_parent(yes), &b);
                layout = lv_area_get_height(&a) >= 96 && lv_area_get_height(&b) >= 96 &&
                         (wide ? a.y1 == b.y1 && a.x2 + 16 <= b.x1 : a.y2 + 16 <= b.y1);
            }
            step("confirmation uses separate 96 px actions with 16 px gap", layout);
            int glyphs = s_audit_bad + s_theme_bad;
            audit_obj(lv_layer_top(), "settings-reset", OS_LANG_LABELS[lang]);
            step("reset confirmation resolves all localized glyphs", s_audit_bad + s_theme_bad == glyphs);
            int clipped = s_clip_bad;
            check_clipping(lv_layer_top(), "settings-reset");
            step("reset confirmation text fits", s_clip_bad == clipped);
            reset_test_shot("confirm", lang, wide);
            step("Cancel dismisses by pointer", reset_test_press(lv_layer_top(), cancel[lang]) &&
                                                    !os_modal_is_open() && os_view_depth() == 2);
            step("reset can reopen after Cancel",
                reset_test_press(lv_screen_active(), actions[lang]) && os_modal_is_open());
            tap(4, lv_display_get_vertical_resolution(NULL) / 2, 40);
            step("outside tap dismisses confirmation", !os_modal_is_open());
            step("reset can reopen after outside dismissal",
                reset_test_press(lv_screen_active(), actions[lang]) && os_modal_is_open());
            os_ui_set_rotation_mode(wide ? 0 : 90);
            settle(80);
            step("confirmation survives rotation", os_modal_is_open());
            step("rotated confirmation can be cancelled",
                reset_test_press(lv_layer_top(), cancel[lang]) && !os_modal_is_open());
            int32_t value = 0;
            step("cancellation preserves saved settings",
                nvs_get_i32(sentinel, "keep", &value) == ESP_OK && value == 731);
        }
    }
    nvs_erase_key(sentinel, "keep");
    nvs_commit(sentinel);
    nvs_close(sentinel);
}
