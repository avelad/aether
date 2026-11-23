/* Radar expectations follow the user's GPS preference and an independent
 * valid/invalid NMEA fixture, including the interval before the first fix. */
#include "board_sim.h"

static void traffic_wait_ms(uint32_t ms)
{
    const uint32_t start = lv_tick_get();
    while (lv_tick_elaps(start) < ms) {
        settle(1);
    }
}

static bool traffic_visible(const char *text)
{
    lv_obj_t *label = find_by_text(lv_screen_active(), text);
    return label && lv_obj_is_visible(label);
}

static bool traffic_tap(const char *text)
{
    lv_obj_t *label = find_by_text(lv_screen_active(), text);
    if (!label || !lv_obj_is_visible(label)) {
        return false;
    }
    lv_area_t a;
    lv_obj_get_coords(label, &a);
    tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2, 1);
    /* Let LVGL sample the released pointer (30 ms input period), while
     * staying well below the app's one-second periodic refresh. */
    traffic_wait_ms(60);
    return true;
}

static void traffic_shot(int lang, int wide, const char *state)
{
    const char *dir = getenv("AETHER_TRAFFIC_SHOTS");
    if (!dir) {
        return;
    }
    char path[512];
    snprintf(path, sizeof path, "%s/radar-%d-%d-%s.bmp", dir, lang, wide, state);
    lv_refr_now(NULL);
    step("radar screenshot saved", os_ui_sim_screenshot(path));
}

static void traffic_test_gnss(void)
{
    static const char *const on[] = {
        "Turn GNSS on",
        "Activar GNSS",
        "Activer le GNSS",
        "GNSS einschalten",
        "Attiva GNSS",
        "Ligar GNSS",
    };
    static const char *const waiting[] = {
        "GNSS is on. Waiting for your position…",
        "GNSS activado. Esperando tu posición…",
        "GNSS activé. En attente de votre position…",
        "GNSS ist eingeschaltet. Warte auf deine Position…",
        "GNSS attivo. In attesa della tua posizione…",
        "GNSS ligado. À espera da sua posição…",
    };
    const bool enabled_was = svc_gnss_enabled();
    board_sim_gnss_fix(false);
    for (int lang = 0; lang < OS_LANG_COUNT; lang++) {
        os_i18n_set_lang((os_lang_t)lang);
        for (int wide = 0; wide < 2; wide++) {
            printf("radar GPS: language %d, %s\n", lang, wide ? "landscape" : "portrait");
            os_app_home();
            svc_gnss_set_enabled(false);
            os_ui_set_rotation_mode(wide ? 90 : 0);
            os_app_open("traffic");
            settle(40);
            if (!wide) {
                step("open Radar by its label", traffic_tap("Radar"));
            }
            settle(10);
            step("GPS off offers activation", traffic_visible(on[lang]));
            traffic_shot(lang, wide, "off");
            step("activate GPS by tapping its label", traffic_tap(on[lang]));
            lv_obj_update_layout(lv_screen_active());
            step("activation immediately hides its button before a fix",
                svc_gnss_enabled() && !traffic_visible(on[lang]) && traffic_visible(waiting[lang]));
            traffic_wait_ms(1100);
            step("acquisition keeps the waiting message without the activation button",
                !svc_gnss_recent_fix(30000) && !traffic_visible(on[lang]) && traffic_visible(waiting[lang]));
            traffic_shot(lang, wide, "waiting");
            /* Rebuild while enabled; the button must still exist when the
             * preference is subsequently switched off outside the app. */
            os_ui_set_rotation_mode(wide ? 0 : 90);
            settle(40);
            if (wide) {
                step("show Radar after rotation to portrait", traffic_tap("Radar"));
            }
            svc_gnss_set_enabled(false);
            traffic_wait_ms(1100);
            step("external GPS off restores activation after rotation", traffic_visible(on[lang]));
            step("reactivate GPS after rotation", traffic_tap(on[lang]));
            os_app_home();
        }
    }
    os_i18n_set_lang(OS_LANG_EN);
    os_ui_set_rotation_mode(0);
    svc_gnss_set_enabled(true);
    os_app_open("traffic");
    settle(40);
    step("show Radar with GPS already enabled", traffic_tap("Radar"));
    step("opening with GPS enabled waits without an activation button",
        traffic_visible(waiting[0]) && !traffic_visible(on[0]));
    board_sim_gnss_fix(true);
    traffic_wait_ms(1500);
    step("a position fix replaces the waiting state with the radar",
        svc_gnss_recent_fix(30000) && !traffic_visible(waiting[0]) && !traffic_visible(on[0]));
    traffic_shot(0, 0, "fix");
    os_app_home();
    svc_gnss_set_enabled(enabled_was);
}

static int run_traffic_test(void)
{
    for (int f = 0; f < 3000 && !os_app_count(); f++) {
        settle(1);
    }
    if (!os_app_count()) {
        return 1;
    }
    harness_unlock();
    const int rotation_was = os_ui_rotation_mode();
    const os_lang_t lang_was = os_i18n_lang();
    traffic_test_gnss();
    os_ui_set_rotation_mode(rotation_was);
    os_i18n_set_lang(lang_was);
    printf("traffic: %s\n", s_story_fail ? "FAILED" : "all checks passed");
    return s_story_fail ? 1 : 0;
}
