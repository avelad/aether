/* Included after the simulator's pointer/key helpers. Production LVGL widgets,
 * notification store and input router, not a parallel implementation of lock. */
static lv_tick_get_cb_t s_lock_test_clock_cb;
static uint32_t s_lock_test_offset;
static uint32_t lock_test_clock(void)
{
    return s_lock_test_clock_cb() + s_lock_test_offset;
}

static bool lock_test_says(lv_obj_t *o, const char *text)
{
    if (!lv_obj_is_visible(o)) {
        return false;
    }
    if (lv_obj_check_type(o, &lv_label_class) && strstr(lv_label_get_text(o), text)) {
        return true;
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
        if (lock_test_says(lv_obj_get_child(o, i), text)) {
            return true;
        }
    }
    return false;
}

static void lock_test_refresh(void)
{
    /* The sim uses SDL_GetTicks, so lv_tick_inc alone would do nothing. */
    s_lock_test_offset += 1100;
    settle(12);
}

static int lock_test_dots(lv_obj_t *o)
{
    if (!lv_obj_is_visible(o)) {
        return 0;
    }
    int n = lv_obj_get_width(o) == 16 && lv_obj_get_height(o) == 16 &&
            (lv_color_to_u32(lv_obj_get_style_bg_color(o, LV_PART_MAIN)) & 0xffffff) == 0xffffff;
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
        n += lock_test_dots(lv_obj_get_child(o, i));
    }
    return n;
}

static lv_obj_t *lock_test_unread_dot(lv_obj_t *o)
{
    if (lv_obj_get_width(o) == 8 && lv_obj_get_height(o) == 8 &&
        (lv_color_to_u32(lv_obj_get_style_bg_color(o, LV_PART_MAIN)) & 0xffffff) == OS_C_BAD_FILL) {
        return o;
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
        lv_obj_t *dot = lock_test_unread_dot(lv_obj_get_child(o, i));
        if (dot) {
            return dot;
        }
    }
    return NULL;
}

static bool lock_test_touch(const char *digits)
{
    for (const char *p = digits; *p; p++) {
        char label[] = {*p, 0};
        lv_obj_t *b = calculator_button(lv_layer_top(), label);
        if (!b || !lv_obj_is_visible(b)) {
            return false;
        }
        lv_area_t a;
        lv_obj_get_coords(b, &a);
        tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2, 30);
    }
    return true;
}

/* An actual pointer gesture: do not bypass the overview-to-PIN transition. */
static void lock_test_swipe(void)
{
    int h = lv_display_get_vertical_resolution(NULL);
    /* The left margin avoids media controls and notification cards. */
    os_ui_sim_touch(8, h * 3 / 4, true);
    settle(30);
    for (int k = 1; k <= 3; k++) {
        os_ui_sim_touch(8, h * 3 / 4 - h * k / 6, true);
        settle(20);
    }
    os_ui_sim_touch(8, h / 4, false);
    settle(30);
}

static bool lock_test_pin_visible(void)
{
    lv_obj_t *key = calculator_button(lv_layer_top(), "1");
    return key && lv_obj_is_visible(key);
}

static bool lock_test_back(void)
{
    lv_obj_t *back = calculator_button(lv_layer_top(), AETHER_SYM_BACK);
    if (!back || !lv_obj_is_visible(back)) {
        return false;
    }
    lv_area_t a;
    lv_obj_get_coords(back, &a);
    tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2, 30);
    return true;
}

static bool lock_test_keys_visible(void)
{
    const char *keys[] = {"0", "1", "2", "3", "4", "5", "6", "7", "8", "9", LV_SYMBOL_BACKSPACE};
    int w = lv_display_get_horizontal_resolution(NULL);
    int h = lv_display_get_vertical_resolution(NULL);
    for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++) {
        lv_obj_t *b = calculator_button(lv_layer_top(), keys[i]);
        lv_area_t a;
        if (!b) {
            return false;
        }
        lv_obj_get_coords(b, &a);
        if (lv_obj_get_width(b) != 112 || lv_obj_get_height(b) != 112 || a.x1 < 0 || a.y1 < 0 || a.x2 >= w ||
            a.y2 >= h) {
            return false;
        }
    }
    return true;
}

static void lock_test_clear(void)
{
    const char *apps[] = {"lock-test-a", "lock-test-b", "lock-test-c"};
    for (size_t k = 0; k < sizeof apps / sizeof apps[0]; k++) {
        for (;;) {
            bool found = false;
            for (int i = 0; i < os_notify_count(); i++) {
                os_note_view_t v;
                if (os_notify_at(i, &v) && !strcmp(v.app_id, apps[k])) {
                    found = true;
                    break;
                }
            }
            if (!found) {
                break;
            }
            os_notify_drop(apps[k], NULL);
        }
    }
}

static int run_lock_test(void)
{
    if (!harness_boot()) {
        return 1;
    }
    char pin_was[9] = "";
    nvs_handle_t nvs;
    if (nvs_open("lock", NVS_READONLY, &nvs) == ESP_OK) {
        size_t len = sizeof pin_was;
        nvs_get_str(nvs, "pin", pin_was, &len);
        nvs_close(nvs);
    }
    int rot_was = os_ui_rotation_mode(), banner_was = os_notify_banner_seconds();
    os_lang_t lang_was = os_i18n_lang();
    os_kb_mode_t kb_was = os_input_kb_mode();
    bool kbd_rot_was = os_ui_keyboard_landscape();
    const char *env = getenv("AETHER_KEYBOARD");
    char *keyboard_was = env ? strdup(env) : NULL;
    harness_unlock();
    s_lock_test_clock_cb = lv_tick_get_cb();
    s_lock_test_offset = 0;
    lv_tick_set_cb(lock_test_clock);
    os_i18n_set_lang(OS_LANG_EN);
    os_input_set_kb_mode(OS_KB_BOTH);
    os_ui_set_keyboard_landscape(false); /* explicitly exercise both layouts */
    os_notify_set_banner_seconds(5);
    for (int accessory = 0; accessory < 2; accessory++) {
        setenv("AETHER_KEYBOARD", accessory ? "1" : "0", 1);
        step("optional keyboard presence follows hardware", board_keyboard_present() == (bool)accessory);
        os_app_open("nfc");
        step("NFC access follows the board's fitted reader",
            (!strcmp(os_app_current(), "nfc")) ==
                ((bool)accessory || board_info()->target == BOARD_TARGET_T_DISPLAY_P4_AIR));
        os_app_home();
        for (int wide = 0; wide < 2; wide++) {
            os_lock_unlock(); /* a failed assertion must not poison the next fixture */
            os_ui_set_rotation_mode(wide ? 90 : 0);
            lock_test_clear();
            os_notify_post_ref("lock-test-a", OS_NOTE_INFO, "PRIVATE A", "SECRET BODY A", "a");
            settle(12);
            step("banner shows the notification body before locking",
                lock_test_says(lv_layer_top(), "SECRET BODY A"));
            os_lock_set_pin("123456");
            os_lock_lock();
            settle(12);
            step("existing banner closes when locking", !lock_test_says(lv_layer_top(), "PRIVATE"));
            step("PIN cards show neither title nor body", !lock_test_says(lv_layer_top(), "SECRET"));
            step("PIN starts on the information screen without keys", !lock_test_pin_visible());
            type_keys("123456");
            step("digits cannot skip the unlock gesture", os_lock_is_locked() && !lock_test_pin_visible());
            lock_test_swipe();
            step("upward swipe opens the dedicated PIN page", os_lock_is_locked() && lock_test_pin_visible());
            step("PIN touch keypad fits in both orientations", lock_test_keys_visible());
            step("touch digits work without the accessory",
                lock_test_touch("12") && lock_test_dots(lv_layer_top()) == 2);
            os_ui_set_rotation_mode(wide ? 0 : 90);
            settle(30);
            os_ui_set_rotation_mode(wide ? 90 : 0);
            settle(30);
            step("rotation preserves the partial PIN and keypad",
                lock_test_dots(lv_layer_top()) == 2 && lock_test_keys_visible());
            uint32_t revision = os_notify_revision();
            os_notify_post_ref("lock-test-b", OS_NOTE_INFO, "PRIVATE B", "SECRET BODY B", "b");
            os_notify_post_ref("lock-test-c", OS_NOTE_INFO, "PRIVATE C", "SECRET BODY C", "c");
            lock_test_refresh();
            step("late notifications leave only the PIN page visible",
                os_notify_revision() != revision && !lock_test_says(lv_layer_top(), "lock-test-c") &&
                    lock_test_dots(lv_layer_top()) == 2);
            step("late banners cannot expose PIN notification contents",
                !lock_test_says(lv_layer_top(), "PRIVATE") && !lock_test_says(lv_layer_top(), "SECRET"));
            step("three PIN summaries retain all 112px keys", lock_test_keys_visible());
            os_notify_open_shade();
            step("shade cannot reveal content while locked", !lock_test_says(lv_layer_top(), "SECRET"));
            os_note_view_t note;
            os_notify_at(0, &note);
            step("activation is blocked until unlock", !os_notify_activate_id(note.id));
            void sim_key_push(int key, char ch);
            if (accessory) { /* without one nobody reads them, and they would wait for the next round */
                sim_key_push(BOARD_KEY_LOGO, 0);
                sim_key_push(BOARD_KEY_RECORD, 0);
            }
            settle(30);
            step("accessory system keys cannot bypass PIN",
                os_lock_is_locked() && !strcmp(os_app_current(), "launcher"));
            step("touch finishes the existing PIN", lock_test_touch("3456") && !os_lock_is_locked());
            os_lock_lock();
            settle(12);
            lock_test_swipe();
            step("incorrect touch PIN stays locked with feedback",
                lock_test_touch("000000") && os_lock_is_locked() &&
                    lock_test_says(lv_layer_top(), "Incorrect PIN"));
            step("new digit clears incorrect-PIN feedback",
                lock_test_touch("1") && !lock_test_says(lv_layer_top(), "Incorrect PIN") &&
                    lock_test_dots(lv_layer_top()) == 1);
            step("Back cancels the attempt and restores private summaries",
                lock_test_back() && os_lock_is_locked() && !lock_test_pin_visible() &&
                    lock_test_says(lv_layer_top(), "lock-test-c") && lock_test_dots(lv_layer_top()) == 0);
            lock_test_swipe();
            step("a new gesture starts an empty PIN attempt",
                lock_test_dots(lv_layer_top()) == 0 && lock_test_pin_visible());
            lock_test_touch("1");
            int timeout_was = os_power_screen_timeout();
            os_power_set_screen_timeout(15);
            os_power_wake_unlock();
            lv_display_trigger_activity(os_ui_display());
            s_lock_test_offset += 16000;
            settle(30);
            step("sleep cancels partial PIN entry",
                !os_power_screen_is_on() && !lock_test_pin_visible() && lock_test_dots(lv_layer_top()) == 0);
            os_ui_sim_touch(8, 200, true);
            settle(30);
            os_ui_sim_touch(8, 200, false);
            settle(30);
            step("the wake touch returns to overview without entering a PIN",
                os_power_screen_is_on() && os_lock_is_locked() && !lock_test_pin_visible());
            os_power_wake_lock();
            os_power_set_screen_timeout(timeout_was);
            lock_test_swipe();
            step("gesture after waking opens an empty keypad",
                lock_test_pin_visible() && lock_test_dots(lv_layer_top()) == 0);
            lock_test_touch("000000");
            os_power_set_screen_timeout(15);
            os_power_wake_unlock();
            lv_display_trigger_activity(os_ui_display());
            s_lock_test_offset += 16000;
            settle(30);
            os_power_wake();
            settle(30);
            step("programmatic wake also discards incorrect-PIN feedback",
                os_power_screen_is_on() && os_lock_is_locked() && !lock_test_pin_visible() &&
                    !lock_test_says(lv_layer_top(), "Incorrect PIN"));
            os_power_wake_lock();
            os_power_set_screen_timeout(timeout_was);
            if (accessory) {
                type_keys("\\n");
            } else {
                lock_test_swipe();
            }
            step("accessory Enter also opens the PIN phase", lock_test_pin_visible());
            lock_test_touch("1");
            if (accessory) {
                type_keys("\\b123456");
                step("optional physical keyboard shares PIN entry and delete", !os_lock_is_locked());
            } else {
                step("touch-only PIN unlock works", lock_test_touch("23456") && !os_lock_is_locked());
            }
            lock_test_clear();
            os_lock_unlock();
            os_lock_set_pin("");
            os_lock_lock();
            os_notify_post_ref("lock-test-a", OS_NOTE_INFO, "Preview A", "Readable body", "a");
            lock_test_refresh();
            lv_obj_t *label = find_by_text(lv_layer_top(), "Preview A: Readable body");
            step("no-PIN preview updates live using body font",
                label && lv_obj_get_style_text_font(label, LV_PART_MAIN) == &aether_font_26);
            os_notify_post_ref("lock-test-b", OS_NOTE_INFO, "Preview B", "Body B", "b");
            os_notify_post_ref("lock-test-c", OS_NOTE_INFO, "Preview C", "Body C", "c");
            lock_test_refresh();
            step("unchanged card survives new arrivals",
                label && label == find_by_text(lv_layer_top(), "Preview A: Readable body"));
            lv_area_t a = {0};
            if (label) {
                lv_obj_get_coords(lv_obj_get_parent(label), &a);
            }
            step("third preview remains visible and touch sized",
                label && a.y1 >= 0 && a.y2 < lv_display_get_vertical_resolution(NULL) &&
                    lv_obj_get_height(lv_obj_get_parent(label)) >= 96);
            revision = os_notify_revision();
            os_notify_update("lock-test-b", "Preview B", "Updated body");
            lock_test_refresh();
            step("body-only updates refresh with an unchanged count",
                os_notify_revision() != revision && lock_test_says(lv_layer_top(), "Updated body"));
            if (accessory) {
                type_keys("123456z");
                sim_key_push(BOARD_KEY_LOGO, 0);
                settle(30);
                step("no-PIN lock also claims physical typing and Home", os_lock_is_locked());
            }
            /* Delete the first entry BEFORE cards refresh. A ring-index callback
             * would now activate B/C instead. The stale id must activate none. */
            os_notify_drop_ref("lock-test-a", "a");
            int count = os_notify_count();
            if (label) {
                lv_obj_send_event(lv_obj_get_parent(label), LV_EVENT_CLICKED, NULL);
            }
            step("stale preview cannot open a different notification",
                !os_lock_is_locked() && os_notify_count() == count &&
                    os_notify_take_ref("lock-test-b") == NULL);
            os_lock_lock();
            lock_test_refresh();
            label = find_by_text(lv_layer_top(), "Preview B: Updated body");
            if (label) {
                lv_obj_send_event(lv_obj_get_parent(label), LV_EVENT_CLICKED, NULL);
            }
            const char *ref = os_notify_take_ref("lock-test-b");
            step("preview unlocks first and activates its stable reference",
                !os_lock_is_locked() && ref && !strcmp(ref, "b"));
            step("opening a lock-screen preview clears its unread indicator", os_notify_unread() == 1);
            lock_test_clear();
            step("clearing the remaining notification removes the unread indicator", os_notify_unread() == 0);
            os_notify_post_ref("lock-test-a", OS_NOTE_INFO, "Old", "Old body", "replace");
            os_notify_at(0, &note);
            uint32_t old_id = note.id;
            count = os_notify_count();
            revision = os_notify_revision();
            os_notify_post_ref("lock-test-a", OS_NOTE_INFO, "New", "New body", "replace");
            /* Updating a card by reference changes its preview in place. Its
             * identity remains valid until that card is actually removed. */
            step("same-reference update preserves the card identity",
                os_notify_count() == count && os_notify_revision() != revision && os_notify_at(0, &note) &&
                    note.id == old_id);
            lock_test_clear();
            os_lock_lock();
            settle(30);
            int w = lv_display_get_horizontal_resolution(NULL);
            int h = lv_display_get_vertical_resolution(NULL);
            os_ui_sim_touch(w / 2, h * 3 / 4, true);
            settle(30);
            /* Keep each sample through a full indev polling interval. A tiny
             * per-frame drift depends on host scheduling/gesture velocity. */
            for (int k = 1; k <= 3; k++) {
                os_ui_sim_touch(w / 2, h * 3 / 4 - h * k / 6, true);
                settle(20);
            }
            os_ui_sim_touch(w / 2, h / 4, false);
            settle(30);
            step("empty no-PIN lock unlocks with a real upward swipe", !os_lock_is_locked());
        }
    }
    os_lock_unlock();
    lock_test_clear();
    os_notify_open_shade();
    os_notify_close_shade();
    int notes_before = os_notify_count();
    os_notify_post_ref("lock-test-a", OS_NOTE_INFO, "Banner tap", "Open me", "banner");
    lock_test_refresh();
    lv_obj_t *unread_dot = lock_test_unread_dot(lv_screen_active());
    step("status indicator appears for an unread notification", unread_dot && !lv_obj_is_hidden(unread_dot));
    lv_obj_t *banner_title = find_by_text(lv_layer_top(), "Banner tap");
    if (banner_title) {
        lv_obj_t *banner = lv_obj_get_parent(lv_obj_get_parent(banner_title));
        lv_obj_send_event(banner, LV_EVENT_CLICKED, NULL);
        settle(12);
    }
    lock_test_refresh();
    lock_test_refresh();
    step("opening a banner removes its last unread notification",
        banner_title && os_notify_count() == notes_before && os_notify_unread() == 0);
    step("status indicator disappears after opening the last notification",
        unread_dot && lv_obj_is_hidden(unread_dot));
    os_notify_post_ref("lock-test-a", OS_NOTE_INFO, "Banner other", "Keep", "other");
    os_notify_post_ref("lock-test-a", OS_NOTE_INFO, "Banner drop", "Withdraw me", "drop");
    os_notify_drop_ref("lock-test-a", "other");
    step("dropping another notification keeps the banner",
        find_by_text(lv_layer_top(), "Banner drop") != NULL);
    os_notify_drop_ref("lock-test-a", "drop");
    step("dropping a notification closes its banner", !find_by_text(lv_layer_top(), "Banner drop"));
    lock_test_clear();
    os_notify_post_ref("lock-test-a", OS_NOTE_INFO, "Read card", "", "read");
    os_notify_open_shade();
    os_notify_close_shade();
    os_notify_post_ref("lock-test-b", OS_NOTE_INFO, "Unread card", "", "unread");
    os_notify_drop_ref("lock-test-a", "read");
    step("removing a read card preserves a newer unread indicator", os_notify_unread() == 1);
    os_notify_drop_ref("lock-test-b", "unread");
    step("removing the last unread card clears the indicator", os_notify_unread() == 0);
    lv_tick_set_cb(s_lock_test_clock_cb);
    os_notify_post_ref("lock-test-a", OS_NOTE_INFO, "Same title", "First", "one");
    os_note_view_t v;
    os_notify_at(0, &v);
    uint32_t first_id = v.id;
    os_notify_post_ref("lock-test-a", OS_NOTE_INFO, "Same title", "Middle", "two");
    os_notify_post_ref("lock-test-a", OS_NOTE_INFO, "Same title", "Newest", "three");
    os_notify_at(0, &v);
    uint32_t newest_id = v.id;
    os_notify_drop_ref("lock-test-a", "two");
    step("removing a middle entry preserves newest identity",
        os_notify_at(0, &v) && v.id == newest_id && os_notify_count() == 2);
    step("removing a middle entry preserves oldest identity", os_notify_at(1, &v) && v.id == first_id);
    bool activated = os_notify_activate_id(first_id);
    const char *ref = os_notify_take_ref("lock-test-a");
    step("duplicate titles still activate exactly the selected identity",
        activated && ref && !strcmp(ref, "one") && os_notify_at(0, &v) && v.id == newest_id);
    for (int i = 0; i < 20; i++) {
        char key[16];
        snprintf(key, sizeof key, "ring-%d", i);
        os_notify_post_ref("lock-test-a", OS_NOTE_INFO, key, "Overflow", key);
    }
    step("ring overflow never activates an evicted identity",
        os_notify_count() == 16 && !os_notify_activate_id(newest_id));
    step("ring overflow never leaves more unread than stored", os_notify_unread() <= os_notify_count());
    os_notify_drop_ref("lock-test-a", "ring-4");
    step("oldest deletion after wrap preserves the newest entry",
        os_notify_at(0, &v) && !strcmp(v.ref, "ring-19") && os_notify_count() == 15);
    lock_test_clear();
    const char *languages[] = {"EN", "ES", "FR", "DE", "IT", "PT"};
    int glyphs_was = s_audit_bad, theme_was = s_theme_bad;
    s_on_top_layer = true;
    for (int lang = 0; lang < OS_LANG_COUNT; lang++) {
        os_i18n_set_lang((os_lang_t)lang);
        for (int wide = 0; wide < 2; wide++) {
            os_ui_set_rotation_mode(wide ? 90 : 0);
            os_lock_set_pin("123456");
            os_lock_lock();
            settle(12);
            lock_test_swipe();
            for (int i = 0; i < 6; i++) {
                lv_obj_t *zero = calculator_button(lv_layer_top(), "0");
                if (zero) {
                    lv_obj_send_event(zero, LV_EVENT_CLICKED, NULL);
                }
            }
            audit_obj(lv_layer_top(), "lock", languages[lang]);
            step("localized PIN/error glyphs and touch geometry",
                s_audit_bad == glyphs_was && s_theme_bad == theme_was && os_lock_is_locked() &&
                    lock_test_keys_visible());
            os_lock_unlock();
        }
    }
    s_on_top_layer = false;
    os_lock_set_pin(pin_was);
    os_notify_set_banner_seconds(banner_was);
    os_input_set_kb_mode(kb_was);
    os_ui_set_keyboard_landscape(kbd_rot_was);
    os_ui_set_rotation_mode(rot_was);
    os_i18n_set_lang(lang_was);
    if (keyboard_was) {
        setenv("AETHER_KEYBOARD", keyboard_was, 1);
        free(keyboard_was);
    } else {
        unsetenv("AETHER_KEYBOARD");
    }
    printf("lock: %s\n", s_story_fail ? "FAILED" : "all checks passed");
    return s_story_fail ? 1 : 0;
}
