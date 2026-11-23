/* Pointer-level seek checks with known 200-second UI vectors, followed by
 * actual WAV/MP3 playback through Music's asynchronous seek request. */
static unsigned np_seek_calls;
static uint32_t np_seek_seconds;
static void np_seek_record(uint32_t seconds)
{
    np_seek_calls++;
    np_seek_seconds = seconds;
}

static lv_obj_t *np_seek_track(lv_obj_t *surface, const char *title)
{
    lv_obj_t *text = gallery_find_label(surface, title);
    if (!text) {
        return NULL;
    }
    lv_obj_t *card = lv_obj_get_parent(lv_obj_get_parent(lv_obj_get_parent(text)));
    lv_obj_t *track = lv_obj_get_child(lv_obj_get_child(card, 1), 0);
    return lv_obj_check_type(track, &lv_slider_class) ? track : NULL;
}

static void np_seek_touch(lv_obj_t *track, int value, bool down)
{
    lv_area_t a;
    lv_obj_get_coords(track, &a);
    os_ui_sim_touch(a.x1 + lv_area_get_width(&a) * value / 1000, (a.y1 + a.y2) / 2, down);
    gallery_wait(40);
}

static void np_seek_tap(lv_obj_t *track, int value)
{
    np_seek_touch(track, value, true);
    np_seek_touch(track, value, false);
}

static int run_nowplaying_seek_test(void)
{
    for (int i = 0; i < 2500 && !os_app_count(); i++) {
        sim_tick();
        usleep(2000);
    }
    harness_unlock();
    gallery_wait(100);
    gallery_failures = 0;
    for (int wide = 0; wide < 2; wide++) {
        os_app_home();
        os_ui_set_rotation_mode(wide ? 90 : 0);
        gallery_wait(80);
        for (int locked = 0; locked < 3; locked++) {
            os_lock_set_pin(locked == 2 ? "123456" : "");
            os_nowplaying_set_seek(np_seek_record);
            os_nowplaying_set("Seek fixture", "Known 200-second track", true);
            os_nowplaying_set_progress(65, 200);
            if (locked) {
                os_lock_lock();
            } else {
                os_notify_open_shade();
            }
            gallery_wait(100);
            lv_obj_t *surface = lv_obj_get_child(lv_layer_top(), -1);
            lv_obj_t *track = np_seek_track(surface, "Seek fixture");
            gallery_check("system progress is an enabled seek slider",
                track && !lv_obj_has_state(track, LV_STATE_DISABLED));
            if (!track) {
                return 1;
            }
            unsigned before = np_seek_calls;
            np_seek_tap(track, 750);
            gallery_check("a three-quarter tap seeks once to 150 of 200 seconds",
                np_seek_calls == before + 1 && np_seek_seconds >= 149 && np_seek_seconds <= 150);
            np_seek_touch(track, 750, true);
            np_seek_touch(track, 250, true);
            int value = lv_slider_get_value(track);
            os_nowplaying_set_progress(66, 200);
            gallery_wait(300);
            gallery_check("playback updates preserve the dragged position and preview",
                lv_slider_get_value(track) == value && value >= 245 && value <= 255 &&
                    (gallery_find_label(surface, "0:49") || gallery_find_label(surface, "0:50")));
            gallery_check("dragging does not seek before release", np_seek_calls == before + 1);
            np_seek_touch(track, 250, false);
            gallery_check("release seeks once to 50 seconds",
                np_seek_calls == before + 2 && np_seek_seconds >= 49 && np_seek_seconds <= 50);
            gallery_check("seeking keeps the shade or lock open and never opens Music",
                lv_obj_is_in_widget_tree(surface) && os_lock_is_locked() == (locked != 0) &&
                    !lock_test_pin_visible() && strcmp(os_app_current(), "music"));
            char shot[64];
            snprintf(shot, sizeof shot, "seek-%s-%s",
                locked == 2 ? "pin-lock"
                : locked    ? "lock"
                            : "control",
                wide ? "wide" : "portrait");
            gallery_shot(shot);

            np_seek_tap(track, 0);
            gallery_check(
                "the left endpoint seeks to zero", np_seek_seconds == 0 && np_seek_calls == before + 3);
            np_seek_touch(track, 750, true);
            np_seek_touch(track, 1100, true);
            np_seek_touch(track, 1100, false);
            gallery_check("the right endpoint seeks to duration",
                np_seek_seconds == 200 && np_seek_calls == before + 4);
            before = np_seek_calls;
            np_seek_touch(track, 500, true);
            np_seek_touch(track, 250, true);
            lv_obj_send_event(track, LV_EVENT_PRESS_LOST, NULL);
            np_seek_touch(track, 250, false);
            gallery_check("a lost press cancels the seek", np_seek_calls == before);
            np_seek_touch(track, 500, true);
            np_seek_touch(track, 250, true);
            os_nowplaying_set("Replacement track", "Different song", true);
            np_seek_touch(track, 250, false);
            gallery_check("a track change cancels an in-flight seek", np_seek_calls == before);
            os_nowplaying_set_progress(0, 0);
            np_seek_tap(track, 750);
            gallery_check("unknown duration disables seeking without opening the card",
                lv_obj_has_state(track, LV_STATE_DISABLED) && np_seek_calls == before &&
                    lv_obj_is_in_widget_tree(surface) && strcmp(os_app_current(), "music"));
            os_nowplaying_set_progress(65, 200);
            os_nowplaying_set_seek(NULL);
            np_seek_tap(track, 750);
            gallery_check("a missing seek handler disables the slider and consumes taps",
                lv_obj_has_state(track, LV_STATE_DISABLED) && np_seek_calls == before &&
                    lv_obj_is_in_widget_tree(surface) && strcmp(os_app_current(), "music"));
            if (locked) {
                os_lock_unlock();
            } else {
                os_notify_close_shade();
            }
            os_nowplaying_clear();
            gallery_wait(60);
        }
    }
    os_lock_set_pin("");
    for (int wide = 0; wide < 2; wide++) {
        for (int mp3 = 0; mp3 < 2; mp3++) {
            os_app_home();
            os_ui_set_rotation_mode(wide ? 90 : 0);
            gallery_wait(80);
            const char *title = mp3 ? "seek.mp3" : "seek.wav";
        /* The runner writes 120 seconds of PCM or twelve copies of the
         * independently measured two-second MP3 fixture. Seeking uses whole
         * seconds, so a pixel just left of 25% can land one second earlier. */
            int duration = mp3 ? 24 : 120;
            int quarter_min = (duration / 4 - 1) * 1000 / duration;
            gallery_check("Music accepts the seek fixture",
                app_music_play_file(mp3 ? "/sdcard/Music/seek.mp3" : "/sdcard/Music/seek.wav", NULL));
            gallery_check("Music opens the real player", gallery_until(title, 4000));
            gallery_wait(400);
            os_lock_set_pin(wide ? "123456" : "");
            if (wide) {
                os_lock_lock();
            } else {
                os_notify_open_shade();
            }
            gallery_wait(100);
            lv_obj_t *surface = lv_obj_get_child(lv_layer_top(), -1);
            lv_obj_t *track = np_seek_track(surface, title);
            gallery_check(
                "Music registers its seek handler", track && !lv_obj_has_state(track, LV_STATE_DISABLED));
            if (!track) {
                return 1;
            }
            np_seek_tap(track, 500);
            gallery_wait(600);
            gallery_check(mp3 ? "MP3 decoder advances to the requested half"
                              : "WAV decoder advances to the requested half",
                lv_slider_get_value(track) >= 480 && lv_slider_get_value(track) <= 600);
            gallery_pointer_label(LV_SYMBOL_PAUSE);
            for (int i = 0; i < 20 && !gallery_find_label(surface, LV_SYMBOL_PLAY); i++) {
                gallery_wait(50);
            }
            gallery_check(
                "Pause takes effect before seeking", gallery_find_label(surface, LV_SYMBOL_PLAY) != NULL);
            np_seek_tap(track, 250);
            gallery_wait(600);
            if (lv_slider_get_value(track) < quarter_min || lv_slider_get_value(track) > 255 ||
                !gallery_find_label(surface, LV_SYMBOL_PLAY)) {
                printf("  paused seek: slider=%ld play=%d\n", (long)lv_slider_get_value(track),
                    gallery_find_label(surface, LV_SYMBOL_PLAY) != NULL);
            }
            gallery_check("a paused seek stays at the requested quarter without resuming",
                lv_slider_get_value(track) >= quarter_min && lv_slider_get_value(track) <= 255 &&
                    gallery_find_label(surface, LV_SYMBOL_PLAY));
            gallery_pointer_label(LV_SYMBOL_PLAY);
            gallery_wait(600);
            gallery_check("resuming applies the queued seek to the decoder",
                lv_slider_get_value(track) >= quarter_min && lv_slider_get_value(track) <= 350 &&
                    gallery_find_label(surface, LV_SYMBOL_PAUSE));
            gallery_pointer_label(LV_SYMBOL_STOP);
            gallery_wait(150);
            if (wide) {
                os_lock_unlock();
            } else {
                os_notify_close_shade();
            }
            os_lock_set_pin("");
        }
    }
    os_app_home();
    printf("Now-playing seek: %d failure(s)\n", gallery_failures);
    return gallery_failures ? 1 : 0;
}
