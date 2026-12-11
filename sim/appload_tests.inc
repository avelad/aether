/* --test-appload: os_appload with real apps on the card.
 *
 * test/host/run_appload_ui.py builds test/apps/probe as host shared objects
 * into a scratch card -- probe (leaks one of everything it can), missing
 * (imports a name outside the API), newer (asks for API 1.9), older (built
 * for API 0.9, an older major), crasher -- and,
 * for the safe-mode pass, leaves the "opening" mark for crasher with
 * AETHER_SIM_RESET_REASON=panic, as a crash while opening it would. The
 * expectations are what the screen says and what is left over, not what the
 * loader reports about itself. */

#include <dlfcn.h>

/* Timers whose callback is an app's code: Home's own timers come and go, so a
 * plain count says nothing. appload_sim.c loads each app from /tmp/aether-app-*. */
static unsigned appload_app_timers(void)
{
    unsigned n = 0;
    for (lv_timer_t *t = lv_timer_get_next(NULL); t; t = lv_timer_get_next(t)) {
        Dl_info info;
        if (dladdr((const void *)(uintptr_t)t->timer_cb, &info) && info.dli_fname &&
            strstr(info.dli_fname, "/aether-app-")) {
            n++;
        }
    }
    return n;
}

static void appload_shot(const char *name)
{
    const char *directory = getenv("AETHER_APPLOAD_SHOTS");
    if (directory) {
        char path[384];
        snprintf(path, sizeof(path), "%s/%s.bmp", directory, name);
        step("write appload screenshot", os_ui_sim_screenshot(path));
    }
}

static int run_appload_test(void)
{
    for (int i = 0; i < 3000 && !os_app_count(); i++) {
        settle(1);
    }
    harness_unlock();
    os_i18n_set_lang(OS_LANG_EN);
    settle(60);
    const bool safe_mode = getenv("AETHER_SIM_RESET_REASON") != NULL;
    if (safe_mode) {
        step("crasher is paused after the crash", os_appload_paused("crasher"));
        step("probe is not paused", !os_appload_paused("probe"));
        os_app_open("crasher");
        settle(60);
        step("paused screen names the app", sg_contains(lv_screen_active(), "Crasher is paused") != NULL);
        appload_shot("paused");
        step("open anyway", sg_click("Open anyway"));
        settle(60);
        step("crasher runs once opened anyway", sg_find(lv_screen_active(), "Probe app") != NULL);
        step("crasher no longer paused", !os_appload_paused("crasher"));
        os_app_home();
        settle(60);
        return s_story_fail ? 1 : 0;
    }

    step("eight apps registered from the card", os_appload_count() == 8);
    const os_app_t *signed_app = os_app_find("signed");
    step("a package has its icon", signed_app && signed_app->icon_img != NULL);
    const os_app_t *probe = os_app_find("probe");
    step("probe registered", probe != NULL);
    step("probe has the card's icon", probe && probe->icon_img != NULL);
    step("probe needs the card", probe && probe->needs_sd);
    step("probe name from the manifest", probe && !strcmp(os_app_name(probe), "Probe"));
    os_i18n_set_lang(OS_LANG_ES);
    step("probe name follows the language", probe && !strcmp(os_app_name(probe), "Sonda"));
    os_i18n_set_lang(OS_LANG_EN);
    appload_shot("home");

    const uint32_t top = lv_obj_get_child_count(lv_layer_top());
    os_app_open("probe");
    settle(60);
    step("probe opens", !strcmp(os_app_current(), "probe"));
    step("probe draws", sg_find(lv_screen_active(), "Probe app") != NULL);
    lv_obj_t *ticks = sg_contains(lv_screen_active(), "Ticks: ");
    step("probe timer runs", ticks && strcmp(lv_label_get_text(ticks), "Ticks: 0") != 0);
    appload_shot("probe");
    step("probe's timer and top-layer object exist", appload_app_timers() == 1 &&
                                                         lv_obj_get_child_count(lv_layer_top()) == top + 1);
    os_app_home();
    settle(60);
    step("leaked timer released", appload_app_timers() == 0);
    step("leaked top-layer object released", lv_obj_get_child_count(lv_layer_top()) == top);

    os_app_open("probe");
    settle(60);
    step("probe opens a second time from scratch", sg_find(lv_screen_active(), "Probe app") != NULL);
    os_app_home();
    settle(60);

    os_app_open("missing");
    settle(60);
    step("missing: can't open", sg_find(lv_screen_active(), "Can't open Missing") != NULL);
    step("missing: names the import", sg_contains(lv_screen_active(), "esp_flash_erase_chip") != NULL);
    appload_shot("missing");
    os_app_home();
    settle(60);

    os_app_open("newer");
    settle(60);
    step("newer: needs a newer Aether", sg_contains(lv_screen_active(), "It needs a newer Aether (API 1.9; this one has 1.0)") != NULL);
    appload_shot("newer");
    os_app_home();
    settle(60);

    os_app_open("older");
    settle(60);
    step("older: built for an older Aether",
        sg_contains(lv_screen_active(), "It was built for an older Aether (API 0.9; this one has 1.0)") != NULL);
    appload_shot("older");
    os_app_home();
    settle(60);

    os_app_open("signed");
    settle(60);
    step("signed package opens", sg_find(lv_screen_active(), "Probe app") != NULL);
    os_app_home();
    settle(60);
    step("signed package's leaked timer released", appload_app_timers() == 0);

    os_app_open("tampered");
    settle(60);
    step("tampered package refused", sg_contains(lv_screen_active(), "changed after it was signed") != NULL);
    appload_shot("tampered");
    os_app_home();
    settle(60);

    os_app_open("stranger");
    settle(60);
    step("stranger's package refused", sg_contains(lv_screen_active(), "isn't signed by a publisher") != NULL);
    appload_shot("stranger");
    os_app_home();
    settle(60);

    os_ui_set_rotation_mode(90);
    settle(160);
    appload_shot("home-landscape");
    os_app_open("missing");
    settle(60);
    step("landscape: the error fits", sg_contains(lv_screen_active(), "esp_flash_erase_chip") != NULL);
    appload_shot("missing-landscape");
    os_app_open("probe");
    settle(60);
    step("landscape: probe draws", sg_find(lv_screen_active(), "Probe app") != NULL);
    os_app_home();
    os_ui_set_rotation_mode(0);
    settle(160);
    return s_story_fail ? 1 : 0;
}
