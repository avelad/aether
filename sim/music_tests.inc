/* Independent APIC colors and directory fixtures come from run_music.py. */
static lv_obj_t *music_catalog_list(void)
{
    lv_obj_t *label = gallery_find_label(lv_screen_active(), "track-0000.wav");
    if (!label) {
        label = gallery_find_label(lv_screen_active(), "Directos");
    }
    if (!label) {
        label = gallery_find_label(lv_screen_active(), "00 Library");
    }
    if (!label) {
        return NULL;
    }
    for (int i = 0; i < 4; i++) {
        label = lv_obj_get_parent(label);
    }
    return label;
}
static int music_images(lv_obj_t *root, int side)
{
    if (!lv_obj_is_visible(root)) {
        return 0;
    }
    int count = 0;
    if (lv_obj_check_type(root, &lv_image_class)) {
        const void *src = lv_image_get_src(root);
        if (src && lv_image_src_get_type(src) == LV_IMAGE_SRC_VARIABLE) {
            const lv_image_dsc_t *d = src;
            if (d->data && d->header.w == (uint32_t)side) {
                count++;
            }
        }
    }
    for (unsigned i = 0; i < lv_obj_get_child_count(root); i++) {
        count += music_images(lv_obj_get_child(root, i), side);
    }
    return count;
}
static bool music_cover_color(lv_obj_t *image, bool blue)
{
    if (!image) {
        return false;
    }
    const lv_image_dsc_t *d = lv_image_get_src(image);
    if (d->header.cf != LV_COLOR_FORMAT_ARGB8888) {
        return false;
    }
    const uint8_t *p = d->data + 4 * 4 + 4 * d->header.stride;
    return blue ? (p[0] == 170 && p[1] == 50 && p[2] == 20) : (p[0] == 20 && p[1] == 70 && p[2] == 170);
}
static bool music_jpeg_edges(lv_obj_t *root, int minimum, int *count)
{
    if (!lv_obj_is_visible(root)) {
        return true;
    }
    if (lv_obj_check_type(root, &lv_image_class)) {
        const void *src = lv_image_get_src(root);
        if (src && lv_image_src_get_type(src) == LV_IMAGE_SRC_VARIABLE) {
            const lv_image_dsc_t *d = src;
            if (d->data && d->header.cf == LV_COLOR_FORMAT_RGB565 && d->header.w >= (unsigned)minimum) {
                (*count)++;
                /* Pillow creates red JPEGs with no black border. Check the
                 * right and bottom edges that a quantized PPA scale left blank. */
                for (unsigned y = 0; y < d->header.h; y++) {
                    uint16_t p;
                    memcpy(&p, d->data + y * d->header.stride + (d->header.w - 1) * 2, 2);
                    if ((p >> 11) < 28 || ((p >> 5) & 63) > 12 || (p & 31) > 4) {
                        return false;
                    }
                }
                const uint8_t *last = d->data + (d->header.h - 1) * d->header.stride;
                for (unsigned x = 0; x < d->header.w; x++) {
                    uint16_t p;
                    memcpy(&p, last + x * 2, 2);
                    if ((p >> 11) < 28 || ((p >> 5) & 63) > 12 || (p & 31) > 4) {
                        return false;
                    }
                }
            }
        }
    }
    for (unsigned i = 0; i < lv_obj_get_child_count(root); i++) {
        if (!music_jpeg_edges(lv_obj_get_child(root, i), minimum, count)) {
            return false;
        }
    }
    return true;
}
static bool music_controls_fit(lv_obj_t *root)
{
    if (!lv_obj_is_visible(root)) {
        return true;
    }
    if (lv_obj_check_type(root, &lv_button_class) && lv_obj_get_width(root) >= 96) {
        lv_area_t a;
        lv_obj_get_coords(root, &a);
        int w = lv_display_get_horizontal_resolution(NULL), h = lv_display_get_vertical_resolution(NULL);
        if (a.x1 < 0 || a.y1 < 0 || a.x2 >= w || a.y2 >= h) {
            return false;
        }
    }
    for (unsigned i = 0; i < lv_obj_get_child_count(root); i++) {
        if (!music_controls_fit(lv_obj_get_child(root, i))) {
            return false;
        }
    }
    return true;
}
static int music_back_controls(lv_obj_t *root)
{
    int count = lv_obj_check_type(root, &lv_label_class) && !strcmp(lv_label_get_text(root), AETHER_SYM_BACK);
    for (unsigned i = 0; i < lv_obj_get_child_count(root); i++) {
        count += music_back_controls(lv_obj_get_child(root, i));
    }
    return count;
}
static bool music_transport_is(lv_obj_t *root, bool prev, bool next)
{
    lv_obj_t *p = gallery_find_label(root, LV_SYMBOL_PREV);
    lv_obj_t *n = gallery_find_label(root, LV_SYMBOL_NEXT);
    if (!p || !n) {
        return false;  /* unavailable controls must remain visible */
    }
    p = lv_obj_get_parent(p);
    n = lv_obj_get_parent(n);
    return lv_obj_has_state(p, LV_STATE_DISABLED) == !prev &&
           lv_obj_has_state(n, LV_STATE_DISABLED) == !next &&
           (lv_obj_get_style_opa(p, 0) == LV_OPA_COVER) == prev &&
           (lv_obj_get_style_opa(n, 0) == LV_OPA_COVER) == next;
}
static bool music_system_geometry(lv_obj_t *surface)
{
    lv_obj_t *play = gallery_find_label(surface, LV_SYMBOL_PAUSE);
    if (!play) {
        play = gallery_find_label(surface, LV_SYMBOL_PLAY);
    }
    lv_obj_t *prev = gallery_find_label(surface, LV_SYMBOL_PREV);
    lv_obj_t *next = gallery_find_label(surface, LV_SYMBOL_NEXT);
    lv_obj_t *stop = gallery_find_label(surface, LV_SYMBOL_STOP);
    if (!play || !prev || !next || !stop) {
        return false;
    }
    lv_obj_t *button = lv_obj_get_parent(play);
    lv_obj_t *card = lv_obj_get_parent(lv_obj_get_parent(button));
    lv_obj_t *mark = lv_obj_get_parent(stop);
    lv_obj_t *stop_target = lv_obj_get_parent(mark);
    lv_area_t c, p, s;
    lv_obj_get_coords(card, &c);
    lv_obj_get_coords(button, &p);
    lv_obj_get_coords(stop_target, &s);
    return lv_obj_get_width(button) == 112 && lv_obj_get_height(button) == 112 &&
           lv_obj_get_width(lv_obj_get_parent(prev)) == 96 &&
           lv_obj_get_height(lv_obj_get_parent(prev)) == 96 &&
           lv_obj_get_width(lv_obj_get_parent(next)) == 96 &&
           lv_obj_get_height(lv_obj_get_parent(next)) == 96 && lv_obj_get_width(mark) == 64 &&
           lv_obj_get_height(mark) == 64 && lv_obj_get_width(stop_target) == 96 &&
           lv_obj_get_height(stop_target) == 96 && s.x2 >= c.x2 - 20 && s.x1 > (c.x1 + c.x2) / 2 &&
           s.y1 <= c.y1 + 24 && s.y2 < p.y1 && abs((p.x1 + p.x2) - (c.x1 + c.x2)) <= 2 &&
           music_controls_fit(surface);
}
static lv_obj_t *music_system_cover(lv_obj_t *surface)
{
    lv_obj_t *image = NULL;
    for (int i = 0; i < 50 && !image; i++) {
        gallery_wait(20);
        image = images_find(surface, LV_COLOR_FORMAT_ARGB8888, 80);
    }
    return image;
}
static bool music_sliders_above_card(lv_obj_t *surface)
{
    lv_obj_t *prev = gallery_find_label(surface, LV_SYMBOL_PREV);
    if (!prev) {
        return false;
    }
    lv_obj_t *card = lv_obj_get_parent(lv_obj_get_parent(lv_obj_get_parent(prev)));
    lv_obj_t *box = lv_obj_get_parent(card);
    lv_obj_t *brightness = lv_obj_get_child(box, 1), *volume = lv_obj_get_child(box, 2);
    lv_area_t b, v, c;
    lv_obj_get_coords(brightness, &b);
    lv_obj_get_coords(volume, &v);
    lv_obj_get_coords(card, &c);
    return lv_obj_get_height(brightness) == 52 && lv_obj_get_height(volume) == 52 &&
           lv_obj_get_width(brightness) == lv_obj_get_width(card) &&
           lv_obj_get_width(volume) == lv_obj_get_width(card) && b.y2 < v.y1 && v.y2 < c.y1;
}
/* Both clock lines share the media column's center. Without a PIN, portrait
 * pins the clock to the top and landscape centers it above previews/player. */
static bool music_lock_clock_centered(lv_obj_t *surface, bool no_pin)
{
    lv_obj_t *head = lv_obj_get_child(surface, 0);
    lv_obj_t *row = lv_obj_get_child(head, 0);
    lv_obj_t *clock = lv_obj_get_child(row, 0), *date = lv_obj_get_child(row, 1);
    lv_obj_t *next = NULL;
    for (unsigned i = 1; i < lv_obj_get_child_count(head) && !next; i++) {
        lv_obj_t *child = lv_obj_get_child(head, i);
        if (lv_obj_is_visible(child)) {
            next = child;
        }
    }
    if (!clock || !date || !next) {
        return false;
    }
    lv_area_t c, d, n, a;
    lv_obj_get_coords(clock, &c);
    lv_obj_get_coords(date, &d);
    lv_obj_get_coords(next, &n);
    lv_obj_get_coords(head, &a);
    int w = lv_display_get_horizontal_resolution(NULL), h = lv_display_get_vertical_resolution(NULL);
    int top = w > h ? 20 : 64, gap = w > h ? 8 : 24;
    /* The portrait clock starts below the TFT's camera hole (os_lock.c
     * portrait_top()). */
    const int portrait_top = os_ui_camera_cutout() ? OS_CUTOUT_SAFE_TOP + 16 : 64;
    return abs(c.x1 + c.x2 - (a.x1 + a.x2)) <= 2 && abs(d.x1 + d.x2 - (a.x1 + a.x2)) <= 2 && d.y1 > c.y2 &&
           c.y1 >= a.y1 && d.y2 < n.y1 &&
           (!no_pin ||
               (w > h ? abs(c.y1 + d.y2 - (top + n.y1 - gap - 1)) <= 2 : abs(c.y1 - portrait_top) <= 1));
}
static void music_system_transport_test(bool wide)
{
    /* Four ordered fixture songs: the first has no previous, the middle two
     * have both, and the fourth has no next with repeat off. */
    for (int locked = 0; locked < 3; locked++) {
        os_lock_set_pin(locked == 2 ? "123456" : "");
        if (locked) {
            for (int i = 0; i < 3; i++) {
                char app[24];
                snprintf(app, sizeof app, "music-test-%d", i);
                os_notify_post_ref(app, OS_NOTE_INFO, "PRIVATE TITLE", "SECRET BODY", "music");
            }
        }
        if (locked) {
            os_lock_lock();
        } else {
            os_notify_open_shade();
        }
        gallery_wait(100);
        lv_obj_t *surface = lv_obj_get_child(lv_layer_top(), -1);
        gallery_check(
            "system card has round controls and a small upper-right Stop", music_system_geometry(surface));
        if (!locked) {
            gallery_check(
                "original full-width sliders precede the music card", music_sliders_above_card(surface));
        }
        if (locked) {
            gallery_check("overview clock layout is independent of the configured PIN",
                music_lock_clock_centered(surface, true));
        }
        lv_obj_t *art = music_system_cover(surface);
        gallery_check("system card draws this song's known artwork at native size",
            music_cover_color(art, false) && lv_image_get_scale_x(art) == 256);
        if (locked == 2) {
            gallery_check("PIN privacy survives the media card", !gallery_find_label(surface, "SECRET"));
            gallery_check("media overview has no PIN keys", !lock_test_pin_visible());
        }
        os_nowplaying_set_progress(65, 200);
        gallery_check("system progress formats known elapsed and remaining times",
            gallery_find_label(surface, "1:05") && gallery_find_label(surface, "−2:15"));
        gallery_check(locked ? "lock: first song disables Previous" : "control: first song disables Previous",
            music_transport_is(surface, false, true));
        int depth = os_view_depth();
        gallery_pointer_label(LV_SYMBOL_PREV);
        gallery_check("disabled Previous neither changes the song nor opens Music",
            lv_obj_is_in_widget_tree(surface) && os_view_depth() == depth &&
                gallery_find_label(surface, "Amber nights") && music_transport_is(surface, false, true));
        lv_obj_t *play = gallery_find_label(surface, LV_SYMBOL_PAUSE);
        lv_area_t play_before = {0};
        if (play) {
            lv_obj_get_coords(play, &play_before);
        }
        gallery_shot(locked == 2 ? (wide ? "music-lock-pin-wide" : "music-lock-pin")
                     : locked    ? (wide ? "music-lock-first-wide" : "music-lock-first")
                                 : (wide ? "music-control-first-wide" : "music-control-first"));
        gallery_check("system Next accepts a physical tap", gallery_pointer_label(LV_SYMBOL_NEXT));
        gallery_check("existing system card enables Previous on the middle song",
            music_transport_is(surface, true, true));
        gallery_check(
            "system artwork follows the new song", music_cover_color(music_system_cover(surface), true));
        play = gallery_find_label(surface, LV_SYMBOL_PAUSE);
        lv_area_t play_after = {0};
        if (play) {
            lv_obj_get_coords(play, &play_after);
        }
        gallery_check("Play/Pause stays in place when step availability changes",
            play && play_before.x1 == play_after.x1 && play_before.y1 == play_after.y1);
        gallery_pointer_label(LV_SYMBOL_NEXT);
        gallery_pointer_label(LV_SYMBOL_NEXT);
        gallery_check(locked ? "lock: last song disables Next" : "control: last song disables Next",
            music_transport_is(surface, true, false));
        gallery_pointer_label(LV_SYMBOL_NEXT);
        gallery_check("disabled Next neither changes the song nor opens Music",
            lv_obj_is_in_widget_tree(surface) && os_view_depth() == depth &&
                gallery_find_label(surface, "04-no-cover.wav") && music_transport_is(surface, true, false));
        gallery_check("system card shows a note rather than the folder cover",
            !images_find(surface, LV_COLOR_FORMAT_ARGB8888, 80) &&
                gallery_find_label(surface, AETHER_SYM_MUSIC));
        gallery_shot(locked ? (wide ? "music-lock-last-wide" : "music-lock-last")
                            : (wide ? "music-control-last-wide" : "music-control-last"));
        gallery_pointer_label(LV_SYMBOL_PREV);
        gallery_check(
            "existing system card restores Next when stepping back", music_transport_is(surface, true, true));
        gallery_pointer_label(LV_SYMBOL_PREV);
        gallery_pointer_label(LV_SYMBOL_PREV);
        gallery_check(
            "returning to the first song disables Previous again", music_transport_is(surface, false, true));
        if (locked == 2) {
            gallery_pointer_label("Amber nights");
            gallery_check("tapping the PIN-protected metadata cannot open Music",
                os_lock_is_locked() && os_view_depth() == depth);
            lock_test_swipe();
            gallery_wait(80);
            gallery_check("the unlock gesture opens only the PIN keypad",
                lock_test_keys_visible() && !gallery_find_label(lv_layer_top(), "Amber nights") &&
                    !gallery_find_label(lv_layer_top(), LV_SYMBOL_PREV));
            gallery_shot(wide ? "music-pin-page-wide" : "music-pin-page");
            lv_obj_t *digit = calculator_button(lv_layer_top(), "1");
            if (digit) {
                lv_area_t a;
                lv_obj_get_coords(digit, &a);
                tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2, 30);
            }
            os_ui_set_rotation_mode(wide ? 0 : 90);
            gallery_wait(200);
            gallery_check("rotation retains the dedicated keypad and partial PIN",
                lock_test_dots(lv_layer_top()) == 1 && lock_test_keys_visible());
            gallery_check("Back restores the playing track and clears the attempt",
                lock_test_back() && gallery_find_label(surface, "Amber nights") &&
                    gallery_find_label(surface, LV_SYMBOL_PAUSE) && lock_test_dots(lv_layer_top()) == 0 &&
                    music_system_geometry(surface) && music_lock_clock_centered(surface, true));
            os_ui_set_rotation_mode(wide ? 90 : 0);
            gallery_wait(200);
        }
        for (int i = 0; i < 3; i++) {
            char app[24];
            snprintf(app, sizeof app, "music-test-%d", i);
            os_notify_drop_ref(app, "music");
        }
        if (locked == 1) {
            gallery_wait(1100);
            gallery_check("removing previews centers the clock above the player",
                music_lock_clock_centered(surface, true));
            gallery_shot(wide ? "music-lock-clear-wide" : "music-lock-clear");
            os_ui_set_rotation_mode(wide ? 0 : 90);
            gallery_wait(200);
            gallery_check("no-PIN clock stays centered after live rotation",
                music_lock_clock_centered(surface, true) && music_system_geometry(surface));
            os_ui_set_rotation_mode(wide ? 90 : 0);
            gallery_wait(200);
        }
        if (locked) {
            os_lock_unlock();
        } else {
            os_notify_close_shade();
        }
        os_lock_set_pin("");
        gallery_wait(50);
    }
    gallery_pointer_label(LV_SYMBOL_LOOP);  /* repeat all */
    os_notify_open_shade();
    gallery_wait(80);
    lv_obj_t *shade = lv_obj_get_child(lv_layer_top(), -1);
    gallery_check(
        "repeat all exposes both directions at the first song", music_transport_is(shade, true, true));
    os_lock_lock();
    gallery_wait(80);
    gallery_pointer_label(LV_SYMBOL_PREV);  /* wrap to the last song */
    gallery_check("repeat all wraps and keeps Next available",
        gallery_find_label(lv_layer_top(), "04-no-cover.wav") &&
            music_transport_is(lv_obj_get_child(lv_layer_top(), -1), true, true));
    gallery_pointer_label(LV_SYMBOL_NEXT);
    os_lock_unlock();
    os_notify_close_shade();
    gallery_pointer_label(LV_SYMBOL_LOOP);  /* repeat one */
    os_notify_open_shade();
    gallery_wait(80);
    gallery_check("repeat one still respects the queue boundaries",
        music_transport_is(lv_obj_get_child(lv_layer_top(), -1), false, true));
    os_notify_close_shade();
    gallery_pointer_label(LV_SYMBOL_LOOP);  /* repeat off */
}
static int run_music_test(void)
{
    for (int i = 0; i < 2500 && !os_app_count(); i++) {
        sim_tick();
        usleep(2000);
    }
    harness_unlock();
    gallery_failures = 0;
    for (int wide = 0; wide < 2; wide++) {
        os_app_home();
        os_ui_set_rotation_mode(wide ? 90 : 0);
        gallery_wait(100);
        os_app_open("music");
        gallery_check("catalog worker publishes the opening folder", gallery_until("01 Folder", 4000));
        gallery_check("catalog has only the system Back", music_back_controls(lv_screen_active()) == 1);
        lv_obj_t *list = music_catalog_list();
        gallery_check("root catalog has a real scrollable list", list != NULL);
        if (list) {
            lv_obj_scroll_to_y(list, 100000, LV_ANIM_OFF);
            gallery_wait(250);
        }
        int32_t saved = list ? lv_obj_get_scroll_y(list) : 0;
        gallery_check("tap on a folder label enters that folder", gallery_pointer_label("Mezcla"));
        gallery_check("mixed catalog loads track tags", gallery_until("Amber nights", 4000));
        gallery_wait(500);
        gallery_check(
            "two songs in one folder have independent artwork", music_images(lv_screen_active(), 80) == 2);
        gallery_check("missing title falls back to the filename",
            gallery_find_label(lv_screen_active(), "03-untagged.mp3") != NULL);
        gallery_shot(wide ? "music-catalog-wide" : "music-catalog");
        gallery_check("nested folder opens by its label", gallery_pointer_label("Directos"));
        gallery_until("No audio", 3000);
        os_view_pop();
        gallery_check("native Back restores the parent folder", gallery_until("Amber nights", 4000));
        gallery_check("song label opens the full player", gallery_pointer_label("Amber nights"));
        lv_obj_t *cover = images_until(LV_COLOR_FORMAT_ARGB8888, 100, 4000);
        gallery_check("player draws the selected song's known cover",
            os_view_depth() == 2 && music_cover_color(cover, false));
        gallery_check("player has only the system Back", music_back_controls(lv_screen_active()) == 1);
        gallery_check("Queue and Stop use centered icons without captions",
            !gallery_find_label(lv_screen_active(), "Queue") &&
                !gallery_find_label(lv_screen_active(), "Stop"));
        lv_obj_t *title = gallery_find_label(lv_screen_active(), "Amber nights");
        gallery_wait(1500);
        gallery_check("a fitting title stays still after the marquee delay",
            title && lv_obj_get_content_height(title) >= aether_font_32.line_height &&
                ((lv_label_t *)title)->offset.x == 0 && ((lv_label_t *)title)->offset.y == 0);
        gallery_check("player cover is native size", cover && lv_image_get_scale_x(cover) == 256);
        gallery_check("all player controls remain on screen", music_controls_fit(lv_screen_active()));
        gallery_shot(wide ? "music-player-wide" : "music-player");
        music_system_transport_test(wide);
        gallery_check("Queue button opens the next view", gallery_pointer_label(LV_SYMBOL_LIST));
        gallery_check("queue is on the view stack", os_view_depth() == 3);
        gallery_shot(wide ? "music-queue-wide" : "music-queue");
        gallery_check("queue track tap changes the current song", gallery_pointer_label("Blue river"));
        gallery_wait(400);
        cover = images_until(LV_COLOR_FORMAT_ARGB8888, 100, 3000);
        gallery_check("queue selection returns to the player with its own artwork",
            os_view_depth() == 2 && music_cover_color(cover, true));
        os_ui_set_rotation_mode(wide ? 0 : 90);
        gallery_wait(500);
        cover = images_until(LV_COLOR_FORMAT_ARGB8888, 100, 3000);
        gallery_check("rotation keeps a sharp visible cover",
            cover && lv_image_get_scale_x(cover) == 256 && music_controls_fit(lv_screen_active()));
        os_ui_set_rotation_mode(wide ? 90 : 0);
        gallery_wait(300);
        os_view_pop();
        gallery_wait(100);
        gallery_check("Back from player keeps the catalog and mini-player",
            os_view_depth() == 1 && gallery_find_label(lv_screen_active(), "Amber nights") != NULL &&
                music_images(lv_screen_active(), 80) >= 3);
        gallery_shot(wide ? "music-mini-wide" : "music-mini");
        gallery_check("mini-player title reopens the player", gallery_pointer_label("Blue river"));
        gallery_wait(200);
        gallery_check("Stop is visible and stops playback", gallery_pointer_label(LV_SYMBOL_STOP));
        gallery_wait(150);
        gallery_check("Stop returns to the catalog and removes the mini-player",
            os_view_depth() == 1 && music_images(lv_screen_active(), 80) == 2);
        lv_obj_t *song = gallery_find_label(lv_screen_active(), "Amber nights");
        if (song) {
            lv_area_t area;
            lv_obj_get_coords(song, &area);
            int x = (area.x1 + area.x2) / 2, y = (area.y1 + area.y2) / 2;
            os_ui_sim_touch(x, y, true);
            gallery_wait(40);
            for (int i = 1; i <= 12; i++) {
                os_ui_sim_touch(x, y + 200 * i / 12, true);
                gallery_wait(15);
            }
            os_ui_sim_touch(x, y + 200, false);
            gallery_wait(150);
        }
        /* Nothing here scrolls, so a drag LVGL reads as fast enough is the
         * screen's downward swipe and opens the shade over the taps below. */
        os_notify_close_shade();
        gallery_wait(150);
        gallery_check("a vertical drag in a short list cannot start a song", os_view_depth() == 1);
        gallery_check("WAV without APIC can play", gallery_pointer_label("04-no-cover.wav"));
        gallery_wait(300);
        gallery_check("a folder cover is never inherited by a song",
            images_find(lv_screen_active(), LV_COLOR_FORMAT_ARGB8888, 100) == NULL);
        gallery_pointer_label(LV_SYMBOL_STOP);
        os_view_pop();
        gallery_wait(200);
        gallery_check("Back restores the root folder's scroll position", gallery_until("Mezcla", 3000));
        lv_obj_t *root_folder = gallery_find_label(lv_screen_active(), "Mezcla");
        if (root_folder) {
            for (int i = 0; i < 4; i++) {
                root_folder = lv_obj_get_parent(root_folder);
            }
        }
        gallery_check(
            "parent scroll is restored exactly", root_folder && lv_obj_get_scroll_y(root_folder) == saved);
        os_app_home();
        os_app_open("music");
        gallery_until("01 Folder", 3000);
        gallery_pointer_label("00 Library");
        gallery_check("large catalog finishes asynchronously", gallery_until("track-0000.wav", 10000));
        list = music_catalog_list();
        int before = gallery_object_count(lv_screen_active());
        if (list) {
            lv_obj_scroll_to_y(list, 4000 / (wide ? 2 : 1) * 120, LV_ANIM_OFF);
            gallery_wait(400);
        }
        gallery_check("5000 tracks mount bounded widget counts",
            before < 600 && gallery_object_count(lv_screen_active()) < 600);
        gallery_check("distant catalog entries are reachable",
            gallery_find_label(lv_screen_active(), "track-4000.wav") != NULL);
        gallery_shot(wide ? "music-large-wide" : "music-large");
        os_app_home();
        os_app_open("music");
        os_app_home();
        gallery_wait(200);
        os_app_open("music");
        gallery_check("late worker completion cannot replace a new screen", gallery_until("01 Folder", 4000));
        list = music_catalog_list();
        if (list) {
            lv_obj_update_layout(list);
            lv_obj_scroll_to_y(list, 100000, LV_ANIM_OFF);
            gallery_wait(200);
        }
        gallery_check(
            "long-title fixture folder opens after rapid reopen", gallery_pointer_label("Long titles"));
        gallery_check("long-title folder publishes its track", gallery_until("A very long song", 3000));
        gallery_shot(wide ? "music-long-catalog-wide" : "music-long-catalog");
        gallery_pointer_label("A very long song");
        gallery_wait(400);
        lv_obj_t *long_title = gallery_find_label(lv_screen_active(), "A very long song");
        gallery_check("long title stays inside its metadata area",
            long_title && lv_label_get_long_mode(long_title) == LV_LABEL_LONG_MODE_SCROLL_CIRCULAR &&
                lv_obj_get_width(long_title) <= lv_obj_get_content_width(lv_obj_get_parent(long_title)) &&
                music_controls_fit(lv_screen_active()));
        gallery_shot(wide ? "music-long-player-wide" : "music-long-player");
        gallery_wait(1400);
        gallery_check("an overflowing title scrolls horizontally only",
            long_title && ((lv_label_t *)long_title)->offset.x < 0 &&
                ((lv_label_t *)long_title)->offset.y == 0);
        gallery_shot(wide ? "music-long-player-scrolled-wide" : "music-long-player-scrolled");
        for (int repeat = 0; repeat < 2; repeat++) {
            if (repeat) {
                gallery_pointer_label(LV_SYMBOL_LOOP);
            }
            for (int locked = 0; locked < 2; locked++) {
                if (locked) {
                    os_lock_lock();
                } else {
                    os_notify_open_shade();
                }
                gallery_wait(80);
                gallery_check("a single-song queue offers neither step, even with repeat all",
                    music_transport_is(lv_obj_get_child(lv_layer_top(), -1), false, false));
                lv_obj_t *title = gallery_find_label(lv_layer_top(), "A very long song");
                gallery_check("system titles use Home's circular scrolling",
                    title && lv_label_get_long_mode(title) == LV_LABEL_LONG_MODE_SCROLL_CIRCULAR &&
                        lv_obj_get_width(title) <= lv_obj_get_content_width(lv_obj_get_parent(title)));
                if (locked) {
                    os_lock_unlock();
                } else {
                    os_notify_close_shade();
                }
            }
        }
        gallery_pointer_label(LV_SYMBOL_LOOP);
        gallery_pointer_label(LV_SYMBOL_LOOP);
        gallery_pointer_label(LV_SYMBOL_STOP);
    }
    for (int wide = 0; wide < 2; wide++) {
        os_app_home();
        os_ui_set_rotation_mode(wide ? 90 : 0);
        os_app_open("music");
        gallery_until("01 Folder", 3000);
        lv_obj_t *list = music_catalog_list();
        if (list) {
            lv_obj_scroll_to_y(list, 100000, LV_ANIM_OFF);
            gallery_wait(200);
        }
        gallery_check("JPEG artwork fixtures open",
            gallery_pointer_label("JPEG covers") && gallery_until("01-software.mp3", 3000));
        gallery_wait(500);
        int count = 0;
        gallery_check("all three JPEG catalog covers have painted edges",
            music_jpeg_edges(lv_screen_active(), 80, &count) && count == 3);
        gallery_shot(wide ? "music-jpeg-catalog-wide" : "music-jpeg-catalog");
        static const char *const jpeg_songs[] = {"01-software.mp3", "02-hardware.mp3", "03-progressive.mp3"};
        for (int song = 0; song < 3; song++) {
            gallery_pointer_label(jpeg_songs[song]);
            images_until(LV_COLOR_FORMAT_RGB565, 100, 3000);
            count = 0;
            gallery_check("JPEG player cover retains its right and bottom edges",
                music_jpeg_edges(lv_screen_active(), 100, &count) && count == 1);
            gallery_shot(wide ? "music-jpeg-player-wide" : "music-jpeg-player");
            gallery_pointer_label(LV_SYMBOL_LIST);
            gallery_wait(100);
            count = 0;
            lv_obj_t *heading = gallery_find_label(lv_screen_active(), "Up next");
            lv_obj_t *queue = heading ? lv_obj_get_parent(lv_obj_get_parent(heading)) : NULL;
            gallery_check("JPEG queue covers retain their right and bottom edges",
                queue && music_jpeg_edges(queue, 80, &count) && count == 3 - song);
            os_view_pop();
            gallery_pointer_label(LV_SYMBOL_STOP);
            gallery_wait(600);
        }
    }
    os_app_home();
    os_app_open("music");
    gallery_until("01 Folder", 3000);
    lv_obj_t *opening = music_catalog_list();
    if (opening) {
        /* 00 Library + 20 numbered folders precede this fixture. Keep its
         * complete row inside the viewport, clear of the clipped top row. */
        int columns =
            lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL) ? 2 : 1;
        lv_obj_scroll_to_y(opening, (21 / columns - 1) * 120, LV_ANIM_OFF);
        gallery_wait(250);
    }
    gallery_check("automatic-transition fixture opens", gallery_pointer_label("Auto advance"));
    gallery_check("automatic-transition folder finishes loading", gallery_until("01-first.wav", 3000));
    for (int locked = 0; locked < 2; locked++) {
        gallery_pointer_label("01-first.wav");
        if (locked) {
            os_lock_lock();
        } else {
            os_notify_open_shade();
        }
        gallery_wait(80);
        gallery_check("automatic queue starts with only Next available",
            music_transport_is(lv_obj_get_child(lv_layer_top(), -1), false, true));
        for (int i = 0; i < 120 && !gallery_find_label(lv_layer_top(), "02-last.wav"); i++) {
            gallery_wait(50);
        }
        gallery_check("automatic advance updates the existing system card and its buttons",
            gallery_find_label(lv_layer_top(), "02-last.wav") &&
                music_transport_is(lv_obj_get_child(lv_layer_top(), -1), true, false));
        gallery_check("small system Stop accepts a physical tap", gallery_pointer_label(LV_SYMBOL_STOP));
        gallery_check(
            "Stop removes the existing system card", !gallery_find_label(lv_layer_top(), LV_SYMBOL_PREV));
        lv_obj_t *surface = lv_obj_get_child(lv_layer_top(), -1);
        int sw = lv_display_get_horizontal_resolution(NULL), sh = lv_display_get_vertical_resolution(NULL);
        if (locked) {
            int width = sw > sh ? (sw - 48) / 2 - 24 : sw - 48;
            gallery_check("Stop restores the original lock layout immediately",
                lv_obj_get_width(lv_obj_get_child(surface, 0)) == width);
        } else {
            gallery_check("Stop restores the original control-center height",
                abs(lv_obj_get_height(lv_obj_get_child(surface, 0)) - sh * 74 / 100) <= 1);
        }
        if (locked) {
            os_lock_unlock();
        } else {
            os_notify_close_shade();
        }
        gallery_pointer_label(LV_SYMBOL_STOP);
    }
    int audit_before = s_audit_bad + s_theme_bad;
    for (int language = 0; language < OS_LANG_COUNT; language++) {
        os_i18n_set_lang((os_lang_t)language);
        os_app_home();
        os_app_open("music");
        gallery_until("01 Folder", 3000);
        lv_obj_t *list = music_catalog_list();
        if (list) {
            lv_obj_update_layout(list);
            lv_obj_scroll_to_y(list, 100000, LV_ANIM_OFF);
            gallery_wait(200);
        }
        gallery_pointer_label("Mezcla");
        gallery_until("Amber nights", 3000);
        audit_all_layers("music", OS_LANG_LABELS[language]);
        gallery_pointer_label("Amber nights");
        gallery_wait(200);
        audit_all_layers("music", OS_LANG_LABELS[language]);
        for (int wide = 0; wide < 2; wide++) {
            os_ui_set_rotation_mode(wide ? 90 : 0);
            gallery_wait(60);
            os_notify_open_shade();
            gallery_wait(60);
            audit_all_layers("system-music", OS_LANG_LABELS[language]);
            os_notify_close_shade();
            for (int pin = 0; pin < 2; pin++) {
                os_lock_set_pin(pin ? "123456" : "");
                os_lock_lock();
                gallery_wait(60);
                audit_all_layers("system-music", OS_LANG_LABELS[language]);
                if (pin) {
                    lock_test_swipe();
                    audit_all_layers("system-pin", OS_LANG_LABELS[language]);
                    lock_test_touch("000000");
                    lv_obj_t *error = gallery_find_label(lv_layer_top(), "PIN");
                    gallery_check("localized PIN error fits above the full-size keypad",
                        error &&
                            lv_obj_get_height(error) <=
                                (wide ? aether_font_20.line_height : 2 * aether_font_26.line_height) &&
                            lock_test_keys_visible());
                    audit_all_layers("system-music-error", OS_LANG_LABELS[language]);
                    gallery_shot(language == OS_LANG_ES ? "music-pin-error-es-wide" : "music-pin-error-wide");
                    lock_test_touch("1");
                    gallery_check("typing restores the PIN prompt and dots",
                        lock_test_dots(lv_layer_top()) == 1 && lock_test_keys_visible());
                    gallery_check("Back returns to media after localized PIN feedback",
                        lock_test_back() && gallery_find_label(lv_layer_top(), LV_SYMBOL_PAUSE));
                }
                os_lock_unlock();
            }
            os_lock_set_pin("");
        }
        gallery_pointer_label(LV_SYMBOL_LIST);
        gallery_wait(100);
        audit_all_layers("music", OS_LANG_LABELS[language]);
        if (language == OS_LANG_ES) {
            for (int wide = 0; wide < 2; wide++) {
                os_ui_set_rotation_mode(wide ? 90 : 0);
                gallery_wait(250);
                gallery_shot(wide ? "music-queue-es-wide" : "music-queue-es");
            }
            os_view_pop();
            for (int wide = 0; wide < 2; wide++) {
                os_ui_set_rotation_mode(wide ? 90 : 0);
                gallery_wait(350);
                gallery_shot(wide ? "music-player-es-wide" : "music-player-es");
            }
            os_view_pop();
            for (int wide = 0; wide < 2; wide++) {
                os_ui_set_rotation_mode(wide ? 90 : 0);
                gallery_wait(250);
                gallery_shot(wide ? "music-mini-es-wide" : "music-mini-es");
            }
            gallery_pointer_label("Amber nights");
            gallery_wait(100);
            gallery_pointer_label(LV_SYMBOL_STOP);
            for (int wide = 0; wide < 2; wide++) {
                os_ui_set_rotation_mode(wide ? 90 : 0);
                gallery_wait(250);
                gallery_shot(wide ? "music-catalog-es-wide" : "music-catalog-es");
            }
        } else {
            os_view_pop();
            gallery_pointer_label(LV_SYMBOL_STOP);
        }
    }
    gallery_check(
        "catalog/player/queue support all six language fonts", s_audit_bad + s_theme_bad == audit_before);
    os_app_home();
    printf("Music: %d failure(s)\n", gallery_failures);
    return gallery_failures ? 1 : 0;
}
