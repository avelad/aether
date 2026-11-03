/* Who has which radio chip: the owner registry (os_svc.h), the status bar and
 * control centre that read it, and the LR2021's rule that the app on screen
 * comes first. The board is the simulator's: the ADS-B replay listens while
 * nothing reserves the radio, a sweep takes it (board_sim.c). */
#include "svc_adsb.h"

static bool radio_owner_notice(const char *title, char *body, size_t cap)
{
    for (int i = 0; i < os_notify_count(); i++) {
        os_note_view_t v;
        if (!os_notify_at(i, &v) || strcmp(v.title, title) != 0) continue;
        if (body) snprintf(body, cap, "%s", v.body);
        return true;
    }
    return false;
}

static bool radio_owner_tile(const char *caption)
{
    lv_obj_t *l = find_by_text(lv_layer_top(), caption);
    return l != NULL && !lv_obj_is_hidden(l);
}

/* A tile is [ round button ] [ caption ]: the press goes to the button, which
 * is the caption's sibling, not its parent. */
static bool radio_owner_press(const char *caption)
{
    lv_obj_t *l = find_by_text(lv_layer_top(), caption);
    if (!l) return false;
    lv_obj_t *btn = lv_obj_get_child(lv_obj_get_parent(l), 0);
    if (!btn || !lv_obj_is_clickable(btn)) return false;
    lv_obj_send_event(btn, LV_EVENT_CLICKED, NULL);
    return true;
}

static void radio_owner_shot(const char *name)
{
    const char *dir = getenv("AETHER_TEST_SHOTS");
    if (!dir) return;
    char path[512];
    snprintf(path, sizeof path, "%s/radio-%s-%s.bmp", dir, name, getenv("AETHER_PANEL"));
    lv_obj_invalidate(lv_screen_active());
    lv_refr_now(NULL);
    os_ui_sim_screenshot(path);
}

/* The status tick runs once a second; the notice needs two to go. */
#define RADIO_OWNER_TICK 600

static int run_radio_owner_test(void)
{
    setenv("AETHER_SIM_LORA", "lr2021", 1);
    for (int f = 0; f < 3000 && !os_app_count(); f++) settle(1);
    if (!os_app_count()) return 1;
    const int before = s_story_fail;
    os_i18n_set_lang(OS_LANG_EN);
    harness_unlock();
    os_app_home();
    os_radio_set(OS_RADIO_MESH, true);
    settle(RADIO_OWNER_TICK);

    step("an LR2021 can hear 1090 MHz", svc_adsb_available());
    os_notify_open_shade();
    settle(50);
    step("Meshtastic listening: its tile says Meshtastic", radio_owner_tile("Meshtastic"));
    step("the control centre carries an ADS-B tile", radio_owner_tile("ADS-B"));
    step("and no activity card", find_by_text(lv_layer_top(), "Stop") == NULL);
    radio_owner_shot("shade-idle");

    step("the ADS-B tile switches the receiver on", radio_owner_press("ADS-B"));
    settle(50);
    step("the receiver runs and holds the LR2021",
         svc_adsb_running() && board_lora_lent_to_background());
    settle(RADIO_OWNER_TICK);
    step("Meshtastic's tile says it is paused", radio_owner_tile("Paused"));
    radio_owner_shot("shade-adsb");
    os_notify_toggle_shade();
    settle(RADIO_OWNER_TICK);
    char body[160] = "";
    step("the user is told Meshtastic is paused",
         radio_owner_notice("Meshtastic paused", body, sizeof body));
    step("...and by whom", strstr(body, "ADS-B") != NULL);

    /* An app takes the radio: the receiver waits, both are paused. */
    os_chip_claim(OS_CHIP_LORA, "espectro", false);
    const uint32_t freqs[2] = {433000000u, 434000000u};
    step("an app's sweep takes the LR2021", board_lora_spectrum_start(freqs, 2, 100000, 500, 1));
    settle(RADIO_OWNER_TICK);
    step("ADS-B waits for it", svc_adsb_running() && svc_adsb_state() == SVC_ADSB_BUSY);
    step("the notice names both and the app",
         radio_owner_notice("Meshtastic and ADS-B paused", body, sizeof body) &&
         strstr(body, os_notify_app_name("espectro")) != NULL);
    step("the single-pause notice is gone", !radio_owner_notice("Meshtastic paused", NULL, 0));
    radio_owner_shot("bar-app");

    /* The app closes: the shell drops its claim, ADS-B listens again. */
    board_lora_spectrum_stop();
    os_chip_release_foreground();
    settle(RADIO_OWNER_TICK * 3);
    step("ADS-B listens again once the app lets go", svc_adsb_state() == SVC_ADSB_LISTENING);
    step("and the notice is back to Meshtastic alone",
         radio_owner_notice("Meshtastic paused", NULL, 0) &&
         !radio_owner_notice("Meshtastic and ADS-B paused", NULL, 0));

    /* Settings carries the same switch, in step with the tile. */
    os_app_open("settings");
    settle(100);
    lv_obj_t *row = find_by_text(lv_screen_active(), "ADS-B");
    step("Settings lists ADS-B", row != NULL);
    if (row) lv_obj_scroll_to_view_recursive(row, LV_ANIM_OFF);
    settle(20);
    radio_owner_shot("settings");
    lv_obj_t *sw = NULL;
    for (lv_obj_t *o = row; o && !sw; o = lv_obj_get_parent(o))
        for (uint32_t i = 0; i < lv_obj_get_child_count(o) && !sw; i++)
            if (lv_obj_check_type(lv_obj_get_child(o, i), &lv_switch_class)) sw = lv_obj_get_child(o, i);
    step("its switch reads on", sw && lv_obj_has_state(sw, LV_STATE_CHECKED));
    if (sw) {
        lv_obj_remove_state(sw, LV_STATE_CHECKED);
        lv_obj_send_event(sw, LV_EVENT_VALUE_CHANGED, NULL);
    }
    settle(RADIO_OWNER_TICK * 3);
    step("switching it off stops the receiver", !svc_adsb_running());
    step("Meshtastic has its radio back", !board_lora_lent());
    step("and the notice is taken back", !radio_owner_notice("Meshtastic paused", NULL, 0));

    os_radio_set(OS_RADIO_MESH, false);
    os_app_home();
    unsetenv("AETHER_SIM_LORA");
    return s_story_fail == before ? 0 : 1;
}
