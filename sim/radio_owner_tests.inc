/* Who has which radio chip: the owner registry (os_svc.h), the status bar and
 * control centre that read it, and the LR2021's rule that the app on screen
 * comes first. The board is the simulator's: the ADS-B replay listens while
 * nothing reserves the radio, a sweep takes it (board_sim.c). */
#include "svc_adsb.h"
#include "svc_air.h"

static bool radio_owner_notice(const char *title, char *body, size_t cap)
{
    for (int i = 0; i < os_notify_count(); i++) {
        os_note_view_t v;
        if (!os_notify_at(i, &v) || strcmp(v.title, title) != 0) {
            continue;
        }
        if (body) {
            snprintf(body, cap, "%s", v.body);
        }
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
    if (!l) {
        return false;
    }
    lv_obj_t *btn = lv_obj_get_child(lv_obj_get_parent(l), 0);
    if (!btn || !lv_obj_is_clickable(btn)) {
        return false;
    }
    lv_obj_send_event(btn, LV_EVENT_CLICKED, NULL);
    return true;
}

static void radio_owner_shot(const char *name)
{
    const char *dir = getenv("AETHER_TEST_SHOTS");
    if (!dir) {
        return;
    }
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
    for (int f = 0; f < 3000 && !os_app_count(); f++) {
        settle(1);
    }
    if (!os_app_count()) {
        return 1;
    }
    const int before = s_story_fail;
    os_i18n_set_lang(OS_LANG_EN);
    harness_unlock();
    /* Keep the notifications in the shade without covering the Settings switch. */
    const int banner_was = os_notify_banner_seconds();
    os_notify_set_banner_seconds(0);
    os_app_home();
    os_radio_set(OS_RADIO_MESH, true);
    settle(RADIO_OWNER_TICK);

    step("an LR2021 can hear air traffic", svc_air_lr_available() && svc_adsb_available());
    /* Remote ID is the co-processor's and has no part in who holds the LR2021. */
    os_radio_set(OS_RADIO_RID, false);
    os_notify_open_shade();
    settle(50);
    step("Meshtastic listening: its tile says Meshtastic", radio_owner_tile("Meshtastic"));
    step("the control centre carries an air traffic tile", radio_owner_tile("Traffic"));
    step("and no activity card", find_by_text(lv_layer_top(), "Stop") == NULL);
    radio_owner_shot("shade-idle");

    /* Nothing chosen yet this session: the tile restores the default, ADS-B. */
    step("the traffic tile switches the receiver on", radio_owner_press("Traffic"));
    settle(50);
    step("it starts the session's choice, ADS-B, and Remote ID",
        svc_air_lr() == SVC_AIR_LR_ADSB && os_radio_on(OS_RADIO_RID));
    step("the receiver runs and holds the LR2021", svc_adsb_running() && board_lora_lent_to_background());
    settle(RADIO_OWNER_TICK);
    step("Meshtastic's tile says it is paused", radio_owner_tile("Paused"));
    radio_owner_shot("shade-traffic");
    os_notify_toggle_shade();
    settle(RADIO_OWNER_TICK);
    char body[160] = "";
    step("the user is told Meshtastic is paused", radio_owner_notice("Meshtastic paused", body, sizeof body));
    step("...and by whom", strstr(body, os_notify_app_name(SVC_AIR_OWNER)) != NULL);

    /* An app takes the radio: the receiver waits, both are paused. */
    os_chip_claim(OS_CHIP_LORA, "espectro", false);
    const uint32_t freqs[2] = {433000000u, 434000000u};
    step("an app's sweep takes the LR2021", board_lora_spectrum_start(freqs, 2, 100000, 500, 1));
    settle(RADIO_OWNER_TICK);
    step("air traffic waits for it", svc_adsb_running() && svc_air_lr_state() == SVC_AIR_BUSY);
    step("the notice names both and the app",
        radio_owner_notice("Meshtastic and air traffic paused", body, sizeof body) &&
            strstr(body, os_notify_app_name("espectro")) != NULL);
    step("the single-pause notice is gone", !radio_owner_notice("Meshtastic paused", NULL, 0));
    radio_owner_shot("bar-app");

    /* The app closes: the shell drops its claim, ADS-B listens again. */
    board_lora_spectrum_stop();
    os_chip_release_foreground();
    settle(RADIO_OWNER_TICK * 3);
    step("air traffic listens again once the app lets go", svc_air_lr_state() == SVC_AIR_LISTENING);
    step("and the notice is back to Meshtastic alone",
        radio_owner_notice("Meshtastic paused", NULL, 0) &&
            !radio_owner_notice("Meshtastic and air traffic paused", NULL, 0));

    /* FLARM and ADS-L take the chip from ADS-B: one choice at a time. */
    step("switching to FLARM and ADS-L", svc_air_set_lr(SVC_AIR_LR_FSK));
    settle(50);
    step("ADS-B stops and the 868 receiver listens",
        !svc_adsb_running() && board_lora_air868_listening() && board_lora_lent_to_background());
    step("FANET is a choice of its own",
        svc_air_set_lr(SVC_AIR_LR_FANET) && svc_air_lr_hz(SVC_AIR_LR_FANET) == 868200000u);
    settle(50);

    /* Settings: one Air traffic row; the LR2021 choice is inside it and
     * mirrors the app's sheet and the control centre. */
    os_app_open("settings");
    settle(100);
    lv_obj_t *label = find_by_text(lv_screen_active(), "Air traffic");
    lv_obj_t *row = label ? lv_obj_get_parent(lv_obj_get_parent(label)) : NULL;
    step("Connections has one Air traffic row",
        row != NULL && find_by_text(lv_screen_active(), "ADS-B") == NULL);
    step("its summary names the choice", row && find_by_text(row, "Remote ID + FANET"));
    radio_owner_shot("settings");
    if (label) {
        lv_obj_scroll_to_view_recursive(label, LV_ANIM_OFF);
        settle(20);
        lv_area_t area;
        lv_obj_get_coords(label, &area);
        tap((area.x1 + area.x2) / 2, (area.y1 + area.y2) / 2, 80);
    }
    step("tapping it opens its detail", os_view_depth() == 2);
    step("the detail lists the LR2021's choices", find_by_text(lv_screen_active(), "ADS-B") &&
                                                      find_by_text(lv_screen_active(), "FLARM and ADS-L") &&
                                                      find_by_text(lv_screen_active(), "FANET"));
    radio_owner_shot("settings-traffic");
    step("choosing Nothing", click_text("Nothing"));
    settle(RADIO_OWNER_TICK * 3);
    step("switching it off stops the receiver",
        svc_air_lr() == SVC_AIR_LR_OFF && !svc_adsb_running() && !board_lora_air868_running());
    step("Meshtastic has its radio back", !board_lora_lent());
    step("and the notice is taken back", !radio_owner_notice("Meshtastic paused", NULL, 0));
    if (os_view_depth() == 2) {
        os_view_pop();
    }
    settle(20);
    label = find_by_text(lv_screen_active(), "Air traffic");
    row = label ? lv_obj_get_parent(lv_obj_get_parent(label)) : NULL;
    step("the summary updates on return", row && find_by_text(row, "Remote ID"));

    os_radio_set(OS_RADIO_MESH, false);
    os_app_home();
    os_notify_set_banner_seconds(banner_was);
    unsetenv("AETHER_SIM_LORA");
    return s_story_fail == before ? 0 : 1;
}
