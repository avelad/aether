/* Board-specific NFC visibility, real label taps and accessory removal. */
static int run_nfc_test(void)
{
    for (int f = 0; f < 3000 && !os_app_count(); ++f) settle(1);
    if (!os_app_count()) return 1;
    harness_unlock();
    s_story_fail = 0;
    const bool air = board_info()->target == BOARD_TARGET_T_DISPLAY_P4_AIR;
    if (getenv("AETHER_NFC_CANCEL_ONLY")) {
        setenv("AETHER_KEYBOARD", "1", 1);
        setenv("AETHER_NFC", "04A22B5C318000", 1);
        setenv("AETHER_NFC_CLASSIC", "1", 1);
        for (int wide = 0; wide < 2; wide++) {
            os_ui_set_rotation_mode(wide ? 90 : 0);
            os_app_open("nfc"); settle(100);
            step("start a Classic data read", click_text("Read data"));
            step("dictionary progress is visible", says("Trying keys"));
            os_view_pop();
            settle(250);
            step("Back closes safely while Classic data is being read", !strcmp(os_app_current(), "launcher"));
            os_app_open("nfc"); settle(100);
            step("NFC can reopen after cancelled data read", !strcmp(os_app_current(), "nfc"));
            step("restart the Classic data read", click_text("Read data"));
            os_app_home(); settle(250);
            step("Home also cancels the read safely", !strcmp(os_app_current(), "launcher"));
            os_app_open("nfc"); settle(100);
            step("NFC reopens after Home during a data read", !strcmp(os_app_current(), "nfc"));
            os_app_home(); settle(100);
        }
        printf("nfc cancel: %d failures\n", s_story_fail);
        return s_story_fail ? 1 : 0;
    }
    const os_app_t *nfc = os_app_find("nfc");
    step("NFC requires the accessory only on V1/V2", nfc && nfc->needs_keyboard == !air);
    os_ui_set_keyboard_landscape(false);
    unsetenv("AETHER_KEYBOARD");
    os_app_home(); settle(700);
    step("NFC visibility without keyboard follows the fitted reader",
         (launcher_test_tile("nfc") != NULL) == air);
    step("radio visibility follows the fitted hardware",
         (launcher_test_tile("subghz") != NULL) == board_subghz_available() &&
         (launcher_test_tile("espectro") != NULL) == board_lora_spectrum_available());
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
        setenv("AETHER_NFC", "04A22B5C318000", 1);
        os_app_home(); os_app_open("nfc"); settle(100);
        step("NTAG fixture exposes a restore action", says("Write"));
        setenv("AETHER_NFC_WRITE_PARTIAL", "1", 1);
        step("restore opens", click_text("Write")); settle(200);
        step("partial restore is explicit and never says Written",
             says("Partially written") && !find_by_text(lv_screen_active(), "Written"));
        if (getenv("AETHER_NFC_SHOTS")) {
            char file[512];
            snprintf(file, sizeof file, "%s/partial-%s-%s-%s.bmp", getenv("AETHER_NFC_SHOTS"),
                     air ? "air" : board_info()->target == BOARD_TARGET_T_DISPLAY_P4_V2 ? "v2" : "v1",
                     getenv("AETHER_PANEL"), wide ? "landscape" : "portrait");
            lv_obj_invalidate(lv_screen_active()); lv_refr_now(NULL);
            step("partial restore snapshot written", os_ui_sim_screenshot(file));
        }
        unsetenv("AETHER_NFC_WRITE_PARTIAL");
        step("return from restore", click_text("Done")); settle(50);
        mkdir("/sdcard/nfc", 0777);
        mkdir("/sdcard/nfc/04A22B5C318000.anfc", 0777);
        step("save failure is reported", click_text("Save") && says("Could not save"));
        rmdir("/sdcard/nfc/04A22B5C318000.anfc");
        os_app_home();
        setenv("AETHER_NFC_CLASSIC", "1", 1);
        os_app_open("nfc"); settle(100);
        step("UID emulation opens", click_text("Emulate")); settle(100);
        step("UID-only limitation stays visible", says("UID only"));
        unsetenv("AETHER_NFC_CLASSIC"); unsetenv("AETHER_NFC");
        unsetenv("AETHER_KEYBOARD"); settle(700);
        step("removing keyboard closes only accessory NFC",
             !strcmp(os_app_current(), air ? "nfc" : "launcher"));
        os_app_home(); settle(100);
    }
    printf("nfc: %d failures\n", s_story_fail);
    return s_story_fail ? 1 : 0;
}
