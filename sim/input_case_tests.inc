/* Known typing expectations, exercised through real pointer/key routing. */
static bool input_case_button(lv_obj_t *matrix, const char *text, int hold)
{
    if (!matrix) {
        return false;
    }
    lv_obj_update_layout(matrix);
    lv_buttonmatrix_t *m = (lv_buttonmatrix_t *)matrix;
    lv_area_t bounds;
    lv_obj_get_coords(matrix, &bounds);
    for (uint32_t i = 0; i < m->btn_cnt; i++) {
        const char *t = lv_buttonmatrix_get_button_text(matrix, i);
        if (!t || strcmp(t, text)) {
            continue;
        }
        lv_area_t a = m->button_areas[i];
        int x = bounds.x1 + (a.x1 + a.x2) / 2, y = bounds.y1 + (a.y1 + a.y2) / 2;
        os_ui_sim_touch(x, y, true);
        settle(hold);
        os_ui_sim_touch(x, y, false);
        settle(40);
        return true;
    }
    printf("  missing case-test key: %s\n", text);
    return false;
}

static bool input_case_key(const char *text)
{
    return input_case_button(input_test_keyboard(lv_layer_top()), text, 45);
}

static void input_case_physical(const char *text)
{
    for (; *text; text++) {
        sim_key_push(*text == '\n' ? BOARD_KEY_ENTER : BOARD_KEY_CHAR, *text);
        settle(35);
    }
}

static void input_case_reset(lv_obj_t *ta, const char *text)
{
    os_input_hide();
    lv_textarea_set_text(ta, text);
    os_input_focus(ta);
    settle(60);
}

static void input_case_pass(int wide)
{
    const os_view_t fixture = {.on_create = input_test_create};
    os_notify_close_shade();
    os_app_open("settings");
    os_ui_set_rotation_mode(wide ? 90 : 0);
    setenv("AETHER_KEYBOARD", "1", 1);
    os_input_set_kb_mode(OS_KB_BOTH);
    os_view_push(&fixture);
    settle(650);
    lv_obj_t *ta = input_test_first;
    lv_textarea_set_max_length(ta, 120);
    os_input_set_autocap(ta, true);
    input_case_reset(ta, "");
    lv_obj_t *kb = input_test_keyboard(lv_layer_top());
    step("empty prose starts with uppercase key labels",
        lv_keyboard_get_mode(kb) == LV_KEYBOARD_MODE_TEXT_UPPER);
    input_test_shot("case-start", wide);
    step("touch types capital then lowercase", input_case_key("H") && input_case_key("o") &&
                                                   input_case_key("l") && input_case_key("a") &&
                                                   !strcmp(lv_textarea_get_text(ta), "Hola"));
    step("sentence boundary raises uppercase labels",
        input_case_key(".") && input_case_key(" ") &&
            lv_keyboard_get_mode(kb) == LV_KEYBOARD_MODE_TEXT_UPPER);
    input_case_physical("que tal? bien! otra");
    step("physical typing shares sentence casing with touch",
        !strcmp(lv_textarea_get_text(ta), "Hola. Que tal? Bien! Otra"));
    input_test_shot("case-mixed-keyboards", wide);

    input_case_reset(ta, "");
    step("down arrow overrides the automatic initial capital",
        input_case_key(LV_SYMBOL_DOWN) && input_case_key("a") && !strcmp(lv_textarea_get_text(ta), "a"));
    input_case_physical(". b");
    step("manual lowercase override ends after its letter", !strcmp(lv_textarea_get_text(ta), "a. B"));
    step("explicit uppercase remains available", input_case_key(LV_SYMBOL_UP) && input_case_key("C") &&
                                                     input_case_key("D") &&
                                                     !strcmp(lv_textarea_get_text(ta), "a. BCD"));
    step("down arrow exits uppercase lock", input_case_key(LV_SYMBOL_DOWN) && input_case_key("e") &&
                                                input_case_key("f") &&
                                                !strcmp(lv_textarea_get_text(ta), "a. BCDef"));

    for (int lower = 0; lower < 2; lower++) {
        input_case_reset(ta, "");
        if (lower) {
            step("select lowercase before holding an accent", input_case_key(LV_SYMBOL_DOWN));
        }
        step("hold a real letter key", input_case_button(kb, lower ? "a" : "A", 350));
        lv_obj_t *palette = NULL;
        for (uint32_t i = 0; i < lv_obj_get_child_count(lv_layer_top()); i++) {
            lv_obj_t *o = lv_obj_get_child(lv_layer_top(), i);
            if (lv_obj_check_type(o, &lv_buttonmatrix_class) && !lv_obj_is_hidden(o)) {
                palette = o;
            }
        }
        step("long press opens accent palette", palette != NULL);
        input_test_shot(lower ? "case-lower-accent" : "case-upper-accent", wide);
        step("accent preserves held letter case", input_case_button(palette, lower ? "á" : "Á", 45) &&
                                                      !strcmp(lv_textarea_get_text(ta), lower ? "á" : "Á"));
        step(
            "accent completes the one-shot capital", lv_keyboard_get_mode(kb) == LV_KEYBOARD_MODE_TEXT_LOWER);
    }

    input_case_reset(ta, "Hola. ");
    step("symbol page can return to automatic letters",
        input_case_key("123") && input_case_key("abc") &&
            lv_keyboard_get_mode(kb) == LV_KEYBOARD_MODE_TEXT_UPPER);
    lv_textarea_set_cursor_pos(ta, 2);
    settle(60);
    step("cursor inside a word uses lowercase", lv_keyboard_get_mode(kb) == LV_KEYBOARD_MODE_TEXT_LOWER);
    lv_textarea_set_cursor_pos(ta, 0);
    settle(60);
    step("cursor at text start uses uppercase", lv_keyboard_get_mode(kb) == LV_KEYBOARD_MODE_TEXT_UPPER);
    input_case_reset(ta, "");
    step("delete initial letter restores capital",
        input_case_key("A") && input_case_key(LV_SYMBOL_BACKSPACE) && !*lv_textarea_get_text(ta) &&
            lv_keyboard_get_mode(kb) == LV_KEYBOARD_MODE_TEXT_UPPER);
    lv_textarea_set_text(ta, "lowercase draft. still lowercase");
    lv_textarea_add_text(ta, " paste stays lowercase");
    settle(60);
    step("loading and pasting preserve literal case with a character limit",
        !strcmp(lv_textarea_get_text(ta), "lowercase draft. still lowercase paste stays lowercase"));

    for (int lang = OS_LANG_EN; lang < OS_LANG_COUNT; lang++) {
        os_i18n_set_lang((os_lang_t)lang);
        input_case_reset(ta, "");
        step("language map keeps automatic case",
            input_case_key("A") && input_case_key("b") && !strcmp(lv_textarea_get_text(ta), "Ab"));
    }
    os_i18n_set_lang(OS_LANG_EN);

    lv_textarea_set_one_line(ta, false);
    os_input_bind_multiline(ta);
    for (int mode = OS_KB_PHYSICAL; mode <= OS_KB_BOTH; mode++) {
        os_input_set_kb_mode((os_kb_mode_t)mode);
        input_case_reset(ta, "");
        input_case_physical("hello. world\nnext! yes");
        step("accessory capitalizes in both and physical-only modes",
            !strcmp(lv_textarea_get_text(ta), "Hello. World\nNext! Yes"));
        step(
            "accessory mode keeps its keyboard visibility contract", input_test_up() == (mode == OS_KB_BOTH));
        input_test_shot(mode == OS_KB_PHYSICAL ? "case-physical-only" : "case-both", wide);
    }
    os_input_set_kb_mode(OS_KB_ONSCREEN);
    input_case_reset(ta, "");
    input_case_physical("ignored");
    step("onscreen-only still ignores accessory text", !*lv_textarea_get_text(ta));
    os_input_set_kb_mode(OS_KB_BOTH);

    os_input_set_autocap(ta, false);
    input_case_reset(ta, "");
    input_case_physical("literal\ncode");
    step("multiline literal content can opt out", !strcmp(lv_textarea_get_text(ta), "literal\ncode"));
    os_input_set_autocap(ta, true);
    os_input_hide();
    sim_key_push(BOARD_KEY_DOWN, 0);
    settle(40);
    /* The first arrow reaches the fixture's first field; typing starts editing. */
    lv_textarea_set_text(ta, "");
    input_case_physical("first");
    step("first character that starts editing also capitalizes", !strcmp(lv_textarea_get_text(ta), "First"));

    os_input_bind(ta);
    lv_textarea_set_one_line(ta, true);
    input_case_reset(ta, "");
    input_case_physical("user@example.com");
    step("plain rebind resets policy for literal fields",
        !strcmp(lv_textarea_get_text(ta), "user@example.com"));
    os_input_set_autocap(ta, true);
    lv_textarea_set_password_mode(ta, true);
    input_case_reset(ta, "");
    input_case_physical("secret. key");
    step("password mode suppresses capitalization even when enabled",
        !strcmp(lv_textarea_get_text(ta), "secret. key"));
    os_input_set_autocap(ta, false);
    lv_textarea_set_password_mode(ta, false);
    input_case_reset(ta, "");
    input_case_physical("secret");
    step("revealed password keeps its literal policy", !strcmp(lv_textarea_get_text(ta), "secret"));
    os_input_bind_number(ta);
    os_input_set_autocap(ta, true);
    input_case_reset(ta, "");
    step("numeric binding keeps numeric keys",
        lv_keyboard_get_mode(kb) == LV_KEYBOARD_MODE_NUMBER && input_case_key("7"));
    os_input_hide();
    os_view_pop();
    os_app_home();
}
