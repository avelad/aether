/* Production UI and raw-key path, including the persistence deadline. */
#include <pthread.h>
void board_sim_volume_keys(bool up, bool down);

static void volume_wait(unsigned ms)
{
    uint32_t started = (uint32_t)(esp_timer_get_time() / 1000);
    while ((uint32_t)(esp_timer_get_time() / 1000) - started < ms) {
        settle(1);
    }
}

static void *volume_release_thread(void *arg)
{
    usleep((unsigned)(uintptr_t)arg * 1000u);
    board_sim_volume_keys(false, false);
    return NULL;
}

static void volume_press(bool up, unsigned hold_ms)
{
    pthread_t release;
    board_sim_volume_keys(up, !up);
    /* Release at the requested real time even if a relayout takes longer.
     * A physical GPIO likewise changes while the UI task is occupied. */
    pthread_create(&release, NULL, volume_release_thread, (void *)(uintptr_t)hold_ms);
    volume_wait(hold_ms);
    pthread_join(release, NULL);
    /* Leave enough real time for the 40 ms release debounce, including host
     * scheduling while firmware builds or other simulator instances run. */
    volume_wait(120);
}

static lv_obj_t *volume_test_slider(lv_obj_t *obj, int value)
{
    if (lv_obj_check_type(obj, &lv_slider_class) && lv_obj_is_visible(obj) &&
        lv_slider_get_value(obj) == value) {
        return obj;
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(obj); ++i) {
        lv_obj_t *found = volume_test_slider(lv_obj_get_child(obj, i), value);
        if (found) {
            return found;
        }
    }
    return NULL;
}

static int volume_count_sliders(lv_obj_t *obj)
{
    int count = lv_obj_check_type(obj, &lv_slider_class) ? 1 : 0;
    for (uint32_t i = 0; i < lv_obj_get_child_count(obj); ++i) {
        count += volume_count_sliders(lv_obj_get_child(obj, i));
    }
    return count;
}

/* The control centre's rows of an icon and a slider: brightness, and volume where
 * there are no keys. The media block's position is not one of them. */
static int volume_control_sliders(void)
{
    lv_obj_t *icon = find_by_text(lv_layer_top(), LV_SYMBOL_EYE_OPEN);
    if (!icon) {
        return -1;
    }
    lv_obj_t *box = lv_obj_get_parent(lv_obj_get_parent(icon));
    int count = 0;
    for (uint32_t i = 0; i < lv_obj_get_child_count(box); ++i) {
        lv_obj_t *row = lv_obj_get_child(box, i);
        if (lv_obj_get_child_count(row) && lv_obj_check_type(lv_obj_get_child(row, 0), &lv_label_class)) {
            count += volume_count_sliders(row);
        }
    }
    return count;
}

static lv_obj_t *volume_readout(int value)
{
    char text[16];
    os_fmt_percent(text, sizeof text, value, 0);
    return find_by_text(lv_layer_top(), text);
}

static int volume_stored(void)
{
    nvs_handle_t h;
    int32_t value = -1;
    if (nvs_open("audio", NVS_READONLY, &h) == ESP_OK) {
        nvs_get_i32(h, "vol", &value);
        nvs_close(h);
    }
    return value;
}

static void volume_shot(const char *name)
{
    const char *dir = getenv("AETHER_VOLUME_SHOTS");
    if (!dir) {
        return;
    }
    char file[512];
    snprintf(file, sizeof file, "%s/%s-%s-%s-%s.bmp", dir,
        board_info()->target == BOARD_TARGET_T_DISPLAY_P4_AIR ? "air" : "v2",
        getenv("AETHER_PANEL") ? getenv("AETHER_PANEL") : "amoled",
        lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL) ? "landscape"
                                                                                              : "portrait",
        name);
    lv_obj_invalidate(lv_screen_active());
    lv_refr_now(NULL);
    step("volume screenshot written", os_ui_sim_screenshot(file));
}

static int run_volume_test(void)
{
    if (!harness_boot()) {
        return 1;
    }
    os_i18n_set_lang(OS_LANG_EN);
    harness_unlock();
    s_story_fail = 0;
    if (!os_volume_supported()) {
        int value = os_audio_volume();
        volume_press(true, 100);
        step("V1 has no volume-key handler or panel",
            os_audio_volume() == value && !os_volume_panel_visible());
        os_notify_open_shade();
        volume_wait(100);
        step("V1 retains brightness and volume in the control centre", volume_control_sliders() == 2);
        os_notify_close_shade();
        printf("volume: %d failures\n", s_story_fail);
        return s_story_fail ? 1 : 0;
    }
    if (!board_audio_ready()) {
        int value = os_audio_volume();
        volume_press(true, 100);
        step("unavailable audio ignores physical keys",
            os_audio_volume() == value && !os_volume_panel_visible());
        os_notify_open_shade();
        volume_wait(100);
        step("unavailable audio leaves only brightness in the control centre", volume_control_sliders() == 1);
        os_notify_close_shade();
        os_app_open("settings");
        settle(200);
        click_text("Sound & haptics");
        volume_wait(120);
        lv_obj_t *slider = os_volume_settings_control();
        step("unavailable audio hides the Settings volume", slider && !lv_obj_is_visible(slider));
        volume_shot("unavailable");
        printf("volume: %d failures\n", s_story_fail);
        return s_story_fail ? 1 : 0;
    }
    for (int wide = 0; wide < 2; ++wide) {
        os_ui_set_rotation_mode(wide ? 90 : 0);
        os_app_home();
        settle(150);
        os_audio_set_volume(50);
        volume_press(true, 160);
        step("short press adjusts by two and shows the lateral panel",
            os_audio_volume() == 52 && os_volume_panel_visible());
        volume_shot("panel");
        lv_obj_t *readout = volume_readout(52);
        lv_obj_t *mute = NULL;
        if (readout) {
            lv_obj_t *panel = lv_obj_get_parent(readout);
            lv_obj_t *track = volume_test_slider(panel, 52);
            if (track) {
                lv_area_t bounds;
                lv_obj_get_coords(track, &bounds);
                int x = (bounds.x1 + bounds.x2) / 2;
                int y = bounds.y2 - (bounds.y2 - bounds.y1) * 52 / 100;
                os_ui_sim_touch(x, y, true);
                volume_wait(60);
                /* Drag beyond the track endpoint, within its touch area,
                 * to test the maximum rather than pixel rounding at 99. */
                os_ui_sim_touch(x, bounds.y1 - 16, true);
                volume_wait(60);
                os_ui_sim_touch(x, bounds.y1 - 16, false);
                volume_wait(60);
                step("dragging the compact vertical slider upward reaches 100", os_audio_volume() == 100);
                os_audio_set_volume(52);
                volume_wait(60);
            } else {
                step("panel track is present", false);
            }
            for (uint32_t i = 0; i < lv_obj_get_child_count(panel); ++i) {
                lv_obj_t *child = lv_obj_get_child(panel, i);
                if (lv_obj_check_type(child, &lv_button_class)) {
                    mute = child;
                }
            }
        }
        if (mute) {
            lv_area_t bounds;
            lv_obj_get_coords(mute, &bounds);
            tap((bounds.x1 + bounds.x2) / 2, (bounds.y1 + bounds.y2) / 2, 40);
            step("tapping the panel icon mutes media", os_audio_volume() == 0);
            tap((bounds.x1 + bounds.x2) / 2, (bounds.y1 + bounds.y2) / 2, 40);
            step("tapping again restores the previous volume", os_audio_volume() == 52);
        } else {
            step("panel mute target is present", false);
        }
        if (wide) {
            os_nowplaying_set("Volume media fixture", "System card", true);
        }
        os_notify_open_shade();
        volume_wait(100);
        volume_press(true, 160);
        step("control centre retains only its brightness slider", volume_control_sliders() == 1);
        step("keys show the lateral panel over the control centre",
            os_audio_volume() == 54 && os_volume_panel_visible());
        volume_shot("control");
        os_audio_set_volume(56);
        os_notify_close_shade();
        os_nowplaying_clear();
        os_app_open("settings");
        settle(200);
        click_text("Sound & haptics");
        volume_wait(100);
        volume_press(false, 160);
        lv_obj_t *slider = os_volume_settings_control();
        step("Settings mirrors keys without a duplicate panel",
            slider && lv_slider_get_value(slider) == 54 && !os_volume_panel_visible());
        volume_shot("settings");
        if (slider) {
            lv_obj_add_state(slider, LV_STATE_PRESSED);
            lv_obj_send_event(slider, LV_EVENT_PRESSED, NULL);
            volume_press(true, 160);
            step("touch drag owns the volume; ignored key steps are not queued", os_audio_volume() == 54);
            lv_obj_remove_state(slider, LV_STATE_PRESSED);
            lv_obj_send_event(slider, LV_EVENT_RELEASED, NULL);
            lv_obj_send_event(slider, LV_EVENT_PRESSED, NULL);
            os_app_home();
            volume_press(true, 160);
            step("deleting a dragged control releases volume ownership", os_audio_volume() == 56);
            os_app_open("settings");
            settle(200);
            click_text("Sound & haptics");
            volume_wait(100);
            os_notify_open_shade();
            volume_wait(100);
            volume_press(false, 160);
            step("shade over Settings still uses the lateral panel",
                os_audio_volume() == 54 && os_volume_panel_visible() && volume_control_sliders() == 1);
            os_notify_close_shade();
            volume_wait(100);
            step("closing the shade restores Settings feedback", !os_volume_panel_visible());
        }
        os_app_home();
        os_lock_lock();
        volume_press(false, 160);
        step("locked volume changes without unlocking",
            os_lock_is_locked() && os_audio_volume() == 52 && os_volume_panel_visible());
        volume_shot("locked");
        readout = volume_readout(52);
        if (readout) {
            lv_area_t bounds;
            lv_obj_get_coords(lv_obj_get_parent(readout), &bounds);
            int x = (bounds.x1 + bounds.x2) / 2;
            os_ui_sim_touch(x, bounds.y2 - 48, true);
            volume_wait(60);
            os_ui_sim_touch(x, bounds.y1 + 48, true);
            volume_wait(60);
            os_ui_sim_touch(x, bounds.y1 + 48, false);
            volume_wait(60);
            step("swiping the informational panel cannot unlock or change volume",
                os_lock_is_locked() && os_audio_volume() == 52);
        } else {
            step("locked panel target is present", false);
        }
        os_lock_unlock();
        volume_wait(1900);
        step("panel expires after inactivity", !os_volume_panel_visible());
    }
    os_audio_set_volume(98);
    volume_press(true, 600);
    step("holding repeats and clamps at 100", os_audio_volume() == 100);
    os_audio_set_volume(2);
    volume_press(false, 600);
    step("holding down clamps at zero", os_audio_volume() == 0);
    os_audio_set_volume(42);
    int before = volume_stored();
    volume_wait(2000);
    step("flash is not written on change or release", volume_stored() == before);
    os_audio_set_volume(44);
    volume_wait(3500);
    step("another change restarts the five-second flash deadline", volume_stored() == before);
    volume_wait(1700);
    step("flash stores the latest value after five quiet seconds", volume_stored() == 44);
    int timeout = os_power_screen_timeout();
    /* The screen timeout is polled once a second, so allow the next poll
     * after one complete second of inactivity, regardless of timer phase. */
    os_power_wake_unlock();
    os_power_set_screen_timeout(1);
    volume_wait(2200);
    step("inactivity turns the screen off", !os_power_screen_is_on());
    volume_press(true, 160);
    step("volume keys do not wake the screen or expose a panel",
        !os_power_screen_is_on() && os_audio_volume() == 46 && !os_volume_panel_visible());
    os_power_wake();
    os_power_wake_lock();
    os_power_set_screen_timeout(timeout);
    for (int lang = 0; lang < OS_LANG_COUNT; ++lang) {
        os_i18n_set_lang((os_lang_t)lang);
        volume_press(true, 160);
        audit_all_layers("volume", OS_LANG_LABELS[lang]);
    }
    step("volume panel has no missing glyphs or default-font text", s_audit_bad == 0 && s_theme_bad == 0);
    printf("volume: %d failures\n", s_story_fail);
    return s_story_fail ? 1 : 0;
}
