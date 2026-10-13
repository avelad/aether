/* Board-specific NFC visibility, real label taps and accessory removal. */
static int run_nfc_test(void)
{
    for (int f = 0; f < 3000 && !os_app_count(); ++f) settle(1);
    if (!os_app_count()) return 1;
    harness_unlock();
    s_story_fail = 0;
    const bool air = board_info()->target == BOARD_TARGET_T_DISPLAY_P4_AIR;
    const os_app_t *nfc = os_app_find("nfc");
    step("NFC requires the accessory only on V1/V2", nfc && nfc->needs_keyboard == !air);
    os_ui_set_keyboard_landscape(false);
    unsetenv("AETHER_KEYBOARD");
    os_app_home(); settle(700);
    step("NFC visibility without keyboard follows the fitted reader",
         (launcher_test_tile("nfc") != NULL) == air);
    step("accessory radios stay hidden without keyboard",
         !launcher_test_tile("subghz") && !launcher_test_tile("espectro"));
    os_app_open("nfc"); settle(100);
    step("onboard NFC opens without keyboard; accessory NFC stays gated",
         (!strcmp(os_app_current(), "nfc")) == air);
    os_app_home();

    for (int wide = 0; wide < 2; ++wide) {
        if (!air) setenv("AETHER_KEYBOARD", "1", 1);
        os_ui_set_rotation_mode(wide ? 90 : 0);
        os_app_home(); settle(700);
        lv_obj_t *label = launcher_test_label(lv_screen_active(), nfc->name());
        step("NFC tile is visible with its required hardware", label != NULL);
        if (!label) continue;
        lv_area_t bounds; lv_obj_get_coords(label, &bounds);
        tap((bounds.x1 + bounds.x2) / 2, (bounds.y1 + bounds.y2) / 2, 100);
        step("tapping the NFC label opens the app", !strcmp(os_app_current(), "nfc"));
        if (getenv("AETHER_NFC_SHOTS")) {
            char file[512];
            snprintf(file, sizeof file, "%s/nfc-%s-%s-%s.bmp",
                     getenv("AETHER_NFC_SHOTS"), air ? "air" :
                     board_info()->target == BOARD_TARGET_T_DISPLAY_P4_V2 ? "v2" : "v1",
                     getenv("AETHER_PANEL"), wide ? "landscape" : "portrait");
            lv_obj_invalidate(lv_screen_active()); lv_refr_now(NULL);
            step("NFC snapshot written", os_ui_sim_screenshot(file));
        }
        unsetenv("AETHER_KEYBOARD"); settle(700);
        step("removing keyboard closes only accessory NFC",
             !strcmp(os_app_current(), air ? "nfc" : "launcher"));
        os_app_home(); settle(100);
    }
    printf("nfc: %d failures\n", s_story_fail);
    return s_story_fail ? 1 : 0;
}
