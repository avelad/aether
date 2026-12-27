/* UI expectations come from UI-DESIGN's 88 px floor, the accepted adaptive
 * mockup, and explicit fixture records. Use pointer input for navigation. */
static const char *const CLOCK_SAVE[] = {"Save", "Guardar", "Enregistrer", "Speichern", "Salva", "Guardar"};
static const char *const CLOCK_LABEL[] = {
    "Label", "Etiqueta", "Libellé", "Bezeichnung", "Etichetta", "Etiqueta"};
static const char *const CLOCK_REPEAT[] = {
    "Repeat", "Repetir", "Répéter", "Wiederholen", "Ripeti", "Repetir"};
static const char *const CLOCK_CANCEL[] = {
    "Cancel", "Cancelar", "Annuler", "Abbrechen", "Annulla", "Cancelar"};

static void clocks_shot(const char *name, int lang, bool wide)
{
    const char *dir = getenv("AETHER_CLOCK_SHOTS");
    if (!dir) {
        return;
    }
    char path[512];
    snprintf(path, sizeof(path), "%s/%s-%d-%s.bmp", dir, name, lang, wide ? "landscape" : "portrait");
    lv_refr_now(NULL);
    step("clock capture saved", os_ui_sim_screenshot(path));
}

static lv_obj_t *clocks_class(lv_obj_t *root, const lv_obj_class_t *type, int *skip)
{
    if (!root || lv_obj_is_hidden(root)) {
        return NULL;
    }
    if (lv_obj_check_type(root, type) && (*skip)-- == 0) {
        return root;
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(root); i++) {
        lv_obj_t *found = clocks_class(lv_obj_get_child(root, i), type, skip);
        if (found) {
            return found;
        }
    }
    return NULL;
}

static lv_obj_t *clocks_nth(lv_obj_t *root, const lv_obj_class_t *type, int n)
{
    return clocks_class(root, type, &n);
}

static bool clocks_visible(lv_obj_t *obj, lv_obj_t *viewport)
{
    if (!obj || !viewport) {
        return false;
    }
    lv_area_t a, v;
    lv_obj_get_coords(obj, &a);
    lv_obj_get_coords(viewport, &v);
    return a.x1 >= v.x1 && a.y1 >= v.y1 && a.x2 <= v.x2 && a.y2 <= v.y2;
}

static void clocks_geometry(lv_obj_t *root, const char *name)
{
    int small = s_small_target, clip = s_clip_bad, offscreen = s_offscreen;
    check_touch(root, "clocks", name, 0);
    check_clipping(root, name);
    check_offscreen(root, name, "clock");
    step("clock controls reach the 88 px floor", s_small_target == small);
    step("clock text fits its containers and the panel", s_clip_bad == clip && s_offscreen == offscreen);
    int glyphs = s_audit_bad, theme = s_theme_bad;
    audit_obj(root, name, "clock");
    step("clock text resolves every glyph in the intended font",
        s_audit_bad == glyphs && s_theme_bad == theme);
}

static bool clocks_modal_click(const char *value)
{
    lv_obj_t *target = input_test_action(lv_layer_top(), lv_layer_top(), value);
    if (!target) {
        return false;
    }
    input_test_tap(target);
    return true;
}

#include "timer_tests.inc"

static int run_clocks_test(void)
{
    for (int f = 0; f < 3000 && !os_app_count(); f++) {
        settle(1);
    }
    if (!os_app_count()) {
        return 1;
    }
    harness_unlock();
    int failures = s_story_fail;
    os_lang_t lang_was = os_i18n_lang();
    int rot_was = os_ui_rotation_mode();
    os_kb_mode_t kb_was = os_input_kb_mode();
    os_input_set_kb_mode(OS_KB_BOTH);
    os_ui_set_keyboard_landscape(false);
    setenv("AETHER_KEYBOARD", "0", 1);
    while (svc_alarms_count()) {
        svc_alarms_remove(0);
    }
    os_i18n_set_lang(OS_LANG_EN);
    os_ui_set_rotation_mode(0);
    settle(100);
    os_app_open("alarms");
    settle(50);
    step("open the first alarm from the empty state", input_test_click(LV_SYMBOL_PLUS));
    settle(100);
    bool new_open = find_by_text(input_test_foreground(), "Save") != NULL;
    step("first alarm exposes Save", new_open);
    clocks_shot("alarm-first", 0, false);
    if (!new_open) {
        return 1;
    }
    os_view_pop();
    alarm_t fixture = {.hour = 7, .minute = 30, .days = 62, .enabled = false, .vibrate = true};
    /* Monday-Friday are bits 1..5; the literal is the calendar convention,
     * independently of the editor's slot-to-mask mapping. */
    strlcpy(fixture.label, "Entrenamiento de resistencia", sizeof(fixture.label));
    step("clock fixture installed", svc_alarms_add(&fixture) == 0);

    for (int lang = 0; lang < OS_LANG_COUNT; lang++) {
        os_i18n_set_lang((os_lang_t)lang);
        for (int wide = 0; wide < 2; wide++) {
            os_ui_set_rotation_mode(wide ? 90 : 0);
            settle(100);
            os_app_open("alarms");
            settle(130);
            clocks_geometry(input_test_foreground(), "alarm-list");
            clocks_shot("alarm-list", lang, wide);
            step("time-label pointer opens the alarm", input_test_click("07:30"));
            settle(130);
            lv_obj_t *editor = input_test_foreground();
            lv_obj_t *save = input_test_action(editor, editor, CLOCK_SAVE[lang]);
            step("Save is visible without scrolling", clocks_visible(save, editor));
            clocks_geometry(editor, "alarm-editor");
            clocks_shot("alarm-editor", lang, wide);
            if (!wide) {
                step("open repeat picker", input_test_click(CLOCK_REPEAT[lang]));
                settle(100);
                clocks_geometry(lv_layer_top(), "alarm-repeat");
                clocks_shot("alarm-repeat", lang, wide);
                os_modal_close();
            }
            step("open label editor", input_test_click(CLOCK_LABEL[lang]));
            settle(100);
            lv_obj_t *label_root = input_test_foreground();
            lv_obj_t *ta = input_test_field(label_root, false);
            step("label enters without a keyboard", ta && !input_test_up());
            clocks_geometry(label_root, "alarm-label");
            if (ta) {
                input_test_tap(ta);
                step("label keyboard opens", input_test_up());
                step("label remains above the keyboard", input_test_visible(ta));
                lv_obj_t *cancel = input_test_action(label_root, label_root, CLOCK_CANCEL[lang]);
                step("Cancel is visible while typing", clocks_visible(cancel, label_root));
                os_ui_set_rotation_mode(wide ? 0 : 90);
                settle(160);
                step("rotation keeps the active label above the keyboard", input_test_visible(ta));
                step("rotation preserves the active label text",
                    !strcmp(lv_textarea_get_text(ta), "Entrenamiento de resistencia"));
                os_ui_set_rotation_mode(wide ? 90 : 0);
                settle(160);
                clocks_shot("alarm-keyboard", lang, wide);
                os_input_hide();
                settle(70);
            }
            os_view_pop();
            os_view_pop();
            os_app_open("stopwatch");
            settle(100);
            clocks_geometry(input_test_foreground(), "stopwatch");
            clocks_shot("stopwatch", lang, wide);
        }
    }

    os_i18n_set_lang(OS_LANG_EN);
    os_ui_set_rotation_mode(0);
    settle(100);
    os_app_open("alarms");
    settle(100);
    step("open draft for persistence checks", input_test_click("07:30"));
    settle(100);
    lv_obj_t *editor = input_test_foreground();
    lv_obj_t *hour = clocks_nth(editor, &lv_roller_class, 0);
    lv_obj_t *minute = clocks_nth(editor, &lv_roller_class, 1);
    step("both time rollers exist", hour && minute);
    if (hour && minute) {
        lv_roller_set_selected(hour, 13, LV_ANIM_OFF);
        lv_obj_send_event(hour, LV_EVENT_VALUE_CHANGED, NULL);
        lv_roller_set_selected(minute, 37, LV_ANIM_OFF);
        lv_obj_send_event(minute, LV_EVENT_VALUE_CHANGED, NULL);
    }
    step("open repeat draft", input_test_click("Repeat"));
    settle(70);
    step("once preset is tappable", clocks_modal_click("Once"));
    step("weekday preset is tappable", clocks_modal_click("Weekdays"));
    step("repeat selection closes", clocks_modal_click("Done"));
    step("open label draft", input_test_click("Label"));
    settle(70);
    lv_obj_t *ta = input_test_field(input_test_foreground(), false);
    if (ta) {
        lv_textarea_set_text(ta, "Morning café");
    }
    step("accept label draft", input_test_click("Done"));
    settle(80);
    for (int angle = 90; angle <= 360; angle += 90) {
        os_ui_set_rotation_mode(angle % 360);
        settle(160);
        editor = input_test_foreground();
        hour = clocks_nth(editor, &lv_roller_class, 0);
        minute = clocks_nth(editor, &lv_roller_class, 1);
        step("rotation preserves the selected time",
            hour && minute && lv_roller_get_selected(hour) == 13 && lv_roller_get_selected(minute) == 37);
        step("rotation preserves the accepted label", find_by_text(editor, "Morning café") != NULL);
        lv_obj_t *save = input_test_action(editor, editor, "Save");
        step("rotated Save stays inside the viewport", clocks_visible(save, editor));
        clocks_geometry(editor, "alarm-rotation");
    }
    step("save the edited alarm", input_test_click("Save"));
    settle(80);
    alarm_t saved;
    step("saved record matches the explicit draft",
        svc_alarms_get(0, &saved) && saved.hour == 13 && saved.minute == 37 && saved.days == 62 &&
            saved.vibrate && !strcmp(saved.label, "Morning café"));
    /* Force a summary change while a row is pressed. A 360 ms hold spans the
     * periodic refresh but stays below LVGL's 400 ms long-press threshold. */
    lv_obj_t *row = input_test_action(input_test_foreground(), input_test_foreground(), "13:37");
    step("saved row is tappable", row != NULL);
    if (row) {
        lv_area_t a;
        lv_obj_get_coords(row, &a);
        int x = (a.x1 + a.x2) / 2, y = (a.y1 + a.y2) / 2;
        os_ui_sim_touch(x, y, true);
        settle(20);
        svc_alarms_set_enabled(0, false);
        settle(160);
        os_ui_sim_touch(x, y, false);
        settle(100);
    }
    step("summary refresh preserves a press through release",
        find_by_text(input_test_foreground(), "Save") != NULL && os_view_depth() == 2);

    /* Cancel and destructive confirmation must not silently modify storage. */
    step("reopen label", input_test_click("Label"));
    settle(70);
    ta = input_test_field(input_test_foreground(), false);
    if (ta) {
        lv_textarea_set_text(ta, "Discard this edit");
    }
    step("cancel label", input_test_click("Cancel"));
    settle(80);
    step("cancel restores the label", find_by_text(input_test_foreground(), "Morning café") != NULL);
    step("open label for UTF-8 boundary", input_test_click("Label"));
    settle(70);
    ta = input_test_field(input_test_foreground(), false);
    if (ta) {
        input_test_tap(ta);
        /* U+00E9 is two UTF-8 bytes. The 31-byte storage ceiling permits
         * exactly fifteen complete characters, never half of the sixteenth. */
        lv_textarea_set_text(ta, "ééééééééééééééééééééééééééééééé");
    }
    step("keyboard OK accepts and closes label entry",
        mesh_ui_key(LV_SYMBOL_OK) && os_view_depth() == 2 && !input_test_up());
    settle(70);
    step("save UTF-8 label", input_test_click("Save"));
    settle(70);
    /* WAIT FOR THE LIST, THEN FOR THE EDITOR. On a busy host the editor was
     * still in front after a fixed settle, and it shows "13:37" too: the
     * reopen tap landed on the editor's own time and every delete step after
     * it failed (under a parallel firmware build). */
    for (int f = 0; f < 600 && os_view_depth() != 1; f++) {
        settle(1);
    }
    step("stored UTF-8 label ends at a complete character",
        svc_alarms_get(0, &saved) && !strcmp(saved.label, "ééééééééééééééé"));
    svc_alarms_set_enabled(0, false);
    /* Let the list apply that (list_tick, every 250 ms of LVGL time) before
     * tapping it: a refresh just before the press makes os_list treat the tap
     * as the end of a scroll, and whether one lands there depended on the
     * timer's phase, which a busy host moves. */
    for (uint32_t t0 = lv_tick_get(); lv_tick_elaps(t0) < 600;) {
        settle(1);
    }
    step("reopen alarm for delete", os_view_depth() == 1 && input_test_click("13:37"));
    settle(100);
    for (int f = 0;
        f < 600 && !(os_view_depth() == 2 && find_by_text(input_test_foreground(), "Save") != NULL); f++) {
        settle(1);
    }
    step("delete entry reaches the existing alarm editor",
        os_view_depth() == 2 && find_by_text(input_test_foreground(), "Save") != NULL);
    clocks_shot("alarm-delete-entry", 0, false);
    step("open delete confirmation", input_test_click(LV_SYMBOL_TRASH));
    settle(70);
    clocks_geometry(lv_layer_top(), "alarm-delete");
    step("cancel delete", clocks_modal_click("Cancel"));
    step("cancel keeps the alarm", svc_alarms_count() == 1);
    step("request delete again", input_test_click(LV_SYMBOL_TRASH));
    settle(70);
    step("confirm delete", clocks_modal_click("Delete alarm"));
    settle(100);
    step("confirmed delete returns to empty list", svc_alarms_count() == 0 && os_view_depth() == 1);
    clocks_geometry(input_test_foreground(), "alarm-empty");
    step("empty-state New opens the editor by pointer", input_test_click(LV_SYMBOL_PLUS));
    settle(100);
    step("new alarm exposes Save", find_by_text(input_test_foreground(), "Save") != NULL);
    os_view_pop();

    /* Equal times have a documented lowest-index tie break, independent of
     * the host's current hour or weekday. Toggling both off clears the summary. */
    fixture.days = 127;
    fixture.enabled = true;
    svc_alarms_add(&fixture);
    svc_alarms_add(&fixture);
    os_app_open("alarms");
    settle(100);
    step("tied next alarm is the first record", svc_alarms_next_index() == 0);
    lv_obj_t *sw = clocks_nth(input_test_foreground(), &lv_switch_class, 0);
    if (sw) {
        input_test_tap(sw);
    }
    step("toggle changes the next alarm without opening the editor",
        svc_alarms_next_index() == 1 && os_view_depth() == 1);
    sw = clocks_nth(input_test_foreground(), &lv_switch_class, 1);
    if (sw) {
        input_test_tap(sw);
    }
    step("inactive summary updates immediately",
        svc_alarms_next_index() == -1 && find_by_text(input_test_foreground(), "No enabled alarms") != NULL);

    os_app_open("stopwatch");
    settle(100);
    step("start stopwatch", input_test_click("Start"));
    settle(200);
    step("record first lap", input_test_click("Lap"));
    settle(200);
    step("record second lap", input_test_click("Lap"));
    settle(200);
    step("record third lap", input_test_click("Lap"));
    os_ui_set_rotation_mode(90);
    settle(100);
    step("rotation keeps stopwatch running", find_by_text(input_test_foreground(), "Running") != NULL);
    step("stop the watch", input_test_click("Stop"));
    settle(100);
    step("paused state and three laps are visible",
        find_by_text(input_test_foreground(), "Paused") && find_by_text(input_test_foreground(), "3"));
    clocks_geometry(input_test_foreground(), "stopwatch-laps");
    clocks_shot("stopwatch-laps", 0, true);
    os_app_home();
    os_app_open("stopwatch");
    settle(100);
    step("reopening preserves laps and the paused value",
        find_by_text(input_test_foreground(), "3") && find_by_text(input_test_foreground(), "Paused"));
    step("reset watch", input_test_click("Reset"));
    step("reset returns to ready", find_by_text(input_test_foreground(), "Ready") != NULL);

    while (svc_alarms_count()) {
        svc_alarms_remove(0);
    }
    os_app_home();
    run_timer_ui_tests();
    os_i18n_set_lang(lang_was);
    os_ui_set_rotation_mode(rot_was);
    os_input_set_kb_mode(kb_was);
    int bad = s_story_fail - failures;
    printf(
        "clocks: %d failure(s), stopwatch/alarms/timer, both orientations, six languages, pointer input and "
        "rotation\n",
        bad);
    return bad ? 1 : 0;
}
