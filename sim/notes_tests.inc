/* Notes against files whose bytes run_notes.py wrote and knows. The card is the
 * simulator's own directory, so a file is read here without the app. */
static bool notes_file(const char *name, char *out, size_t cap)
{
    char path[160];
    snprintf(path, sizeof path, "/sdcard/notes/%s", name);
    FILE *f = fopen(path, "rb");
    if (!f) {
        return false;
    }
    const size_t n = fread(out, 1, cap - 1, f);
    out[n] = '\0';
    fclose(f);
    return true;
}

static long notes_size(const char *name)
{
    char path[160];
    struct stat st;
    snprintf(path, sizeof path, "/sdcard/notes/%s", name);
    return stat(path, &st) == 0 ? (long)st.st_size : -1;
}

/* Long ago, so that a note written again is told by its time. */
static bool notes_untouched(const char *name)
{
    char path[160];
    struct stat st;
    snprintf(path, sizeof path, "/sdcard/notes/%s", name);
    return stat(path, &st) == 0 && st.st_mtime < 1700000100;
}

/* chmod() is not one of the calls the simulator redirects to its card. */
static void notes_allow(const char *name, mode_t mode)
{
    char path[512];
    snprintf(path, sizeof path, "%s/notes%s", getenv("AETHER_SIM_SD"), name);
    step("fixture permissions", chmod(path, mode) == 0);
}

static lv_obj_t *notes_open(const char *title)
{
    const bool opened = click_text(title);
    settle(40);
    return opened && os_view_depth() == 2 ? files_find_field(input_test_foreground()) : NULL;
}

static void notes_back(void)
{
    os_view_pop();
    settle(60);
}

static void notes_shot(const char *name, bool wide)
{
    const char *dir = getenv("AETHER_NOTES_SHOTS");
    if (dir) {
        char path[320];
        snprintf(path, sizeof path, "%s/%s%s.bmp", dir, name, wide ? "-wide" : "");
        lv_obj_invalidate(lv_screen_active());
        lv_refr_now(NULL);
        os_ui_sim_screenshot(path);
    }
}

static int run_notes_test(void)
{
    static char text[512];
    if (!harness_boot()) {
        return 1;
    }
    os_i18n_set_lang(OS_LANG_EN);
    harness_unlock();
    for (int wide = 0; wide < 2; wide++) {
        os_ui_set_rotation_mode(wide ? 90 : 0);
        settle(60);
        const char *edit = wide ? "edit1.txt" : "edit0.txt";
        const char *cut = wide ? "cut1.txt" : "cut0.txt";
        os_app_open("notes");
        settle(60);

        /* Reading writes nothing. */
        const long whole = notes_size("long.txt");
        lv_obj_t *page = notes_open("Long note");
        step("a 15 KB note opens whole",
            page && whole > 15000 && (long)strlen(lv_textarea_get_text(page)) == whole);
        notes_back();
        step("and leaving it does not write it", notes_size("long.txt") == whole && notes_untouched("long.txt"));

        /* Longer than the editor takes: read only. */
        const long big = notes_size("big.txt");
        page = notes_open("Big note");
        step("a longer one shows its beginning and says so",
            page && strlen(lv_textarea_get_text(page)) == 16384 &&
                find_by_text(lv_screen_active(), "This note is too long to edit here. You are seeing its "
                                                 "beginning, and the file stays as it is."));
        notes_shot("notes-long", wide);
        if (page) {
            lv_textarea_add_text(page, "typed");
        }
        notes_back();
        step("and its file stays as it was",
            os_view_depth() == 1 && notes_size("big.txt") == big && notes_untouched("big.txt"));

        /* There, and it cannot be read. */
        notes_allow("/locked.txt", 0);
        page = notes_open("Locked note");
        step("a note that cannot be read says so",
            page && find_by_text(lv_screen_active(), "This note can't be read. The file stays as it is."));
        notes_shot("notes-unreadable", wide);
        notes_back();
        step("and is not deleted", notes_size("locked.txt") > 0);
        notes_allow("/locked.txt", 0644);

        /* An edit, across a turn of the screen. */
        page = notes_open(wide ? "Edit one" : "Edit zero");
        if (page) {
            lv_textarea_set_cursor_pos(page, LV_TEXTAREA_CURSOR_LAST);
            lv_textarea_add_text(page, "añadido");
        }
        os_ui_set_rotation_mode(wide ? 0 : 90);
        settle(80);
        page = files_find_field(input_test_foreground());
        step("an edit survives turning the screen", page && strstr(lv_textarea_get_text(page), "añadido"));
        os_ui_set_rotation_mode(wide ? 90 : 0);
        settle(80);
        notes_back();
        step("and is saved on the way out",
            notes_file(edit, text, sizeof text) &&
                strcmp(text, wide ? "Edit one\nbodyañadido" : "Edit zero\nbodyañadido") == 0);

        /* A card that refuses the save. */
        notes_allow("", 0555);
        page = notes_open(wide ? "Edit one" : "Edit zero");
        if (page) {
            lv_textarea_add_text(page, "lost");
        }
        notes_back();
        step("a save that fails says so and asks before leaving",
            os_view_depth() == 2 && os_modal_is_open() &&
                find_by_text(lv_screen_active(), "Couldn't write to the card."));
        notes_shot("notes-unsaved", wide);
        notes_allow("", 0755);
        click_text("Discard");
        settle(60);
        step("discarding leaves", os_view_depth() == 1 && !os_modal_is_open());

        /* What a power cut left aside. */
        page = notes_open(wide ? "Cut one" : "Cut zero");
        step("a note a power cut left aside is back in the list", page && notes_size(cut) > 0);
        if (page) {
            lv_textarea_set_text(page, "");
        }
        notes_back();
        step("and an emptied note is gone for good",
            notes_size(cut) < 0 && !find_by_text(lv_screen_active(), wide ? "Cut one" : "Cut zero"));
        os_app_home();
        settle(40);
    }
    printf("Notes: %d failures\n", s_story_fail);
    return s_story_fail ? 1 : 0;
}
