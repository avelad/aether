/* An isolated card supplies known file bytes; all actions use real widgets
 * and pointer events. No app-private state is inspected. */
static bool files_tap(lv_obj_t *obj)
{
    if (!obj) {
        return false;
    }
    lv_obj_update_layout(obj);
    lv_area_t box;
    lv_obj_get_coords(obj, &box);
    int x = (box.x1 + box.x2) / 2, y = (box.y1 + box.y2) / 2;
    os_ui_sim_touch(x, y, true);
    gallery_wait(35);
    os_ui_sim_touch(x, y, false);
    gallery_wait(160);
    return true;
}
static lv_obj_t *files_find_field(lv_obj_t *root)
{
    if (!lv_obj_is_visible(root)) {
        return NULL;
    }
    if (lv_obj_check_type(root, &lv_textarea_class)) {
        return root;
    }
    for (unsigned i = 0; i < lv_obj_get_child_count(root); i++) {
        lv_obj_t *field = files_find_field(lv_obj_get_child(root, i));
        if (field) {
            return field;
        }
    }
    return NULL;
}
/* The list over a name: four levels up, or three while rows are chosen, which are
 * not swiped aside. */
static lv_obj_t *files_list_of(lv_obj_t *name)
{
    lv_obj_t *node = name;
    for (int i = 1; i <= 4 && node; i++) {
        node = lv_obj_get_parent(node);
        if (i >= 3 && node && lv_obj_is_scrollable(node) && lv_obj_get_user_data(node)) {
            return node;
        }
    }
    return NULL;
}
static lv_obj_t *files_find_row(lv_obj_t *root, const char *name)
{
    if (!lv_obj_is_visible(root)) {
        return NULL;
    }
    if (lv_obj_check_type(root, &lv_label_class) && (!name || !strcmp(lv_label_get_text(root), name))) {
        if (files_list_of(root)) {
            return root;
        }
    }
    for (unsigned i = 0; i < lv_obj_get_child_count(root); i++) {
        lv_obj_t *found = files_find_row(lv_obj_get_child(root, i), name);
        if (found) {
            return found;
        }
    }
    return NULL;
}
static lv_obj_t *files_test_list(void)
{
    lv_obj_t *row = files_find_row(lv_screen_active(), NULL);
    return row ? files_list_of(row) : NULL;
}
static lv_obj_t *files_row(const char *name)
{
    for (int i = 0; i < 70; i++) {
        lv_obj_t *found = files_find_row(lv_screen_active(), name);
        if (found) {
            lv_obj_t *row = lv_obj_get_parent(lv_obj_get_parent(found));
            /* Let the list finish its scroll/tap guard before a new press. */
            lv_obj_scroll_to_view(row, LV_ANIM_OFF);
            gallery_wait(180);
            return files_find_row(lv_screen_active(), name);
        }
        lv_obj_t *list = files_test_list();
        if (!list) {
            break;
        }
        int32_t before = lv_obj_get_scroll_y(list);
        lv_obj_scroll_by(list, 0, -180, LV_ANIM_OFF);
        gallery_wait(40);
        if (lv_obj_get_scroll_y(list) == before) {
            break;
        }
    }
    return NULL;
}
static bool files_open_row(const char *name)
{
    return files_tap(files_row(name));
}
static bool files_more(const char *name)
{
    lv_obj_t *label = files_row(name);
    if (!label) {
        return false;
    }
    lv_obj_t *row = lv_obj_get_parent(lv_obj_get_parent(label));
    return files_tap(lv_obj_get_child(row, -1));
}
/* The header's button: the search field has a magnifier too, but answers nothing. */
static lv_obj_t *files_search_button(lv_obj_t *o)
{
    if (lv_obj_check_type(o, &lv_button_class)) {
        return gallery_find_label(o, AETHER_SYM_SEARCH) ? o : NULL;
    }
    lv_obj_t *found = NULL;
    for (uint32_t i = 0; i < lv_obj_get_child_count(o) && !found; i++) {
        found = files_search_button(lv_obj_get_child(o, i));
    }
    return found;
}
static bool files_global_more(void)
{
    lv_obj_t *search = files_search_button(lv_screen_active());
    if (!search) {
        return false;
    }
    lv_obj_t *head = lv_obj_get_parent(search);
    return files_tap(lv_obj_get_child(head, -1));
}
static bool files_filter(const char *query)
{
    lv_obj_t *field = files_find_field(lv_screen_active());
    if (!field) {
        if (!gallery_pointer_label(AETHER_SYM_SEARCH)) {
            return false;
        }
        field = files_find_field(lv_screen_active());
    }
    if (!field) {
        return false;
    }
    lv_textarea_set_text(field, query);
    os_input_hide();
    gallery_wait(120);
    return true;
}
static bool files_name(const char *name)
{
    lv_obj_t *field = files_find_field(lv_layer_top());
    if (!field) {
        return false;
    }
    lv_textarea_set_text(field, name);
    os_input_hide();
    gallery_wait(30);
    return true;
}
static bool files_exists(const char *path)
{
    struct stat status;
    return stat(path, &status) == 0;
}
static bool files_known_bytes(const char *path, const char *expected)
{
    char data[256];
    FILE *file = fopen(path, "rb");
    if (!file) {
        return false;
    }
    size_t n = fread(data, 1, sizeof data, file);
    fclose(file);
    return n == strlen(expected) && !memcmp(data, expected, n);
}
static bool files_wait_ready(const char *name)
{
    return gallery_until(name, 5000);
}
static bool files_wait_modal(const char *text)
{
    int64_t end = esp_timer_get_time() + 5000000;
    do {
        if (gallery_find_label(lv_layer_top(), text)) {
            return true;
        }
        gallery_wait(20);
    } while (esp_timer_get_time() < end);
    return false;
}
static int files_label_count(lv_obj_t *root, const char *text)
{
    if (!lv_obj_is_visible(root)) {
        return 0;
    }
    int n = lv_obj_check_type(root, &lv_label_class) && !strcmp(lv_label_get_text(root), text);
    for (unsigned i = 0; i < lv_obj_get_child_count(root); i++) {
        n += files_label_count(lv_obj_get_child(root, i), text);
    }
    return n;
}
static lv_obj_t *files_field(lv_obj_t *root)
{
    if (!lv_obj_is_visible(root)) {
        return NULL;
    }
    lv_obj_t *found = lv_obj_check_type(root, &lv_textarea_class) ? root : NULL;
    for (unsigned i = 0; !found && i < lv_obj_get_child_count(root); i++) {
        found = files_field(lv_obj_get_child(root, i));
    }
    return found;
}
static void files_shot(const char *name)
{
    const char *folder = getenv("AETHER_FILES_SHOTS");
    if (!folder) {
        return;
    }
    char path[768];
    snprintf(path, sizeof path, "%s/%s-%s.bmp", folder, getenv("AETHER_PANEL"), name);
    os_ui_sim_screenshot(path);
}
static void files_reopen(void)
{
    os_app_home();
    os_app_open("files");
    files_wait_ready("00 Ops portrait");
    gallery_wait(80);
}
static int run_files_test(void)
{
    if (!getenv("AETHER_SIM_SD") || !strstr(getenv("AETHER_SIM_SD"), "aether-files-test-")) {
        fprintf(stderr, "Files tests require their isolated runner card.\n");
        return 1;
    }
    for (int i = 0; i < 2500 && !os_app_count(); i++) {
        sim_tick();
        usleep(2000);
    }
    setvbuf(stdout, NULL, _IOLBF, 0);
    harness_unlock();
    gallery_failures = 0;
    for (int wide = 0; wide < 2; wide++) {
        const char *ops = wide ? "01 Ops landscape" : "00 Ops portrait";
        os_app_home();
        os_ui_set_rotation_mode(wide ? 90 : 0);
        gallery_wait(120);
        files_reopen();
        gallery_check("Files loads the real card asynchronously", files_wait_ready("00 Ops portrait"));
        gallery_check("sorting has one visible entry", files_label_count(lv_screen_active(), "Sort") == 1);
        gallery_check("Files has no preset locations", !gallery_find_label(lv_screen_active(), "Locations") &&
                                                           !gallery_find_label(lv_screen_active(), "Photos"));
        files_shot(wide ? "files-home-wide" : "files-home");
        gallery_check("folder menu opens with a physical tap", files_global_more());
        gallery_check("folder menu does not duplicate sorting or locations",
            !gallery_find_label(lv_layer_top(), "Name") && !gallery_find_label(lv_layer_top(), "Locations"));
        gallery_pointer_label("Cancel");
        gallery_check(
            "folder labels open their contents", files_open_row(ops) && files_wait_ready("Destination"));
        files_filter("a.txt");
        gallery_check("filename opens its content", files_open_row("a.txt"));
        gallery_check("known text bytes reach the reader", files_wait_ready("Independent alpha bytes"));
        gallery_check(
            "reading has no Information action", !gallery_find_label(lv_layer_top(), "Information") &&
                                                     !gallery_find_label(lv_screen_active(), "Information"));
        files_shot(wide ? "files-text-wide" : "files-text");
        if (os_view_depth() > 1) {
            os_view_pop();
        }
        gallery_check("row menu opens independently of its text", files_more("a.txt"));
        gallery_check("row menu has no duplicate Open action", !gallery_find_label(lv_layer_top(), "Open"));
        gallery_pointer_label("Copy");
        os_view_pop(); /* Clear the search, keeping the containing folder. */
        gallery_check("copy destination can be chosen by its label", files_open_row("Destination"));
        files_wait_ready("This folder is empty");
        files_global_more();
        gallery_pointer_label("Paste here");
        gallery_check("copy completes and refreshes the destination", files_wait_ready("a.txt"));
        char original[512], target[512];
        snprintf(original, sizeof original, "/sdcard/%s/a.txt", ops);
        snprintf(target, sizeof target, "/sdcard/%s/Destination/a.txt", ops);
        gallery_check("copy preserves independent expected bytes at both paths",
            files_known_bytes(original, "Independent alpha bytes\n") &&
                files_known_bytes(target, "Independent alpha bytes\n"));
        os_view_pop();
        files_wait_ready("Destination");
        files_filter("a.txt");
        files_more("a.txt");
        gallery_pointer_label("Move");
        os_view_pop();
        files_open_row("Destination");
        files_wait_ready("a.txt");
        files_global_more();
        gallery_pointer_label("Paste here");
        gallery_check(
            "an existing destination reports a collision", files_wait_modal("already has this name"));
        gallery_check("a failed move preserves source and destination",
            files_known_bytes(original, "Independent alpha bytes\n") &&
                files_known_bytes(target, "Independent alpha bytes\n"));
        gallery_pointer_label("Close");
        os_view_pop();
        files_wait_ready("Destination");
        files_filter("move-me.txt");
        files_more("move-me.txt");
        gallery_pointer_label("Move");
        os_view_pop();
        files_open_row("Destination");
        files_wait_ready("a.txt");
        files_global_more();
        gallery_pointer_label("Paste here");
        gallery_check("moving to a new name refreshes the destination", files_wait_ready("move-me.txt"));
        char moved[512], move_source[512];
        snprintf(moved, sizeof moved, "/sdcard/%s/Destination/move-me.txt", ops);
        snprintf(move_source, sizeof move_source, "/sdcard/%s/move-me.txt", ops);
        gallery_check("successful move preserves known bytes and removes its old path",
            files_known_bytes(moved, "Independent moved bytes\n") && !files_exists(move_source));
        os_view_pop();
        files_wait_ready("Destination");
        files_filter("b.txt");
        files_more("b.txt");
        gallery_pointer_label("Rename");
        gallery_check("rename uses the shared text field", files_name("renamed.txt"));
        gallery_pointer_label("Save name");
        gallery_wait(400);
        char renamed[512], old[512];
        snprintf(renamed, sizeof renamed, "/sdcard/%s/renamed.txt", ops);
        snprintf(old, sizeof old, "/sdcard/%s/b.txt", ops);
        gallery_check("rename changes only the selected path",
            files_known_bytes(renamed, "Independent beta bytes\n") && !files_exists(old));
        os_view_pop();
        files_global_more();
        gallery_pointer_label("New folder");
        files_name("Created here");
        gallery_pointer_label("Create folder");
        gallery_check("create-folder refreshes the listing", files_wait_ready("Created here"));
        files_filter("renamed.txt");
        files_more("renamed.txt");
        gallery_pointer_label("Delete");
        gallery_check("deletion waits for confirmation", files_exists(renamed) && os_modal_is_open());
        files_shot(wide ? "files-delete-wide" : "files-delete");
        gallery_pointer_label("Cancel");
        gallery_check(
            "cancelling deletion preserves bytes", files_known_bytes(renamed, "Independent beta bytes\n"));
        files_more("renamed.txt");
        gallery_pointer_label("Delete");
        gallery_pointer_label("Delete");
        gallery_wait(400);
        gallery_check("confirmed deletion removes the requested file", !files_exists(renamed));
        files_filter("sample-");
        files_global_more();
        gallery_pointer_label("Select items");
        files_open_row("sample-a.txt");
        files_open_row("sample-b.txt");
        gallery_check("multiple selection follows real filename taps",
            gallery_find_label(lv_screen_active(), "2 selected") != NULL);
        files_shot(wide ? "files-selection-wide" : "files-selection");
        gallery_pointer_label("Copy");
        os_view_pop(); /* Clear search. */
        files_filter("long.txt");
        files_open_row("long.txt");
        gallery_check(
            "large text has a bounded explicit truncation marker", files_wait_ready("preview truncated"));
        if (os_view_depth() > 1) {
            os_view_pop();
        }
        os_view_pop(); /* Clear search. */
        os_view_pop(); /* Return to card root. */
        files_wait_ready("00 Ops portrait");
        files_filter("Music");
        files_open_row("Music");
        files_wait_ready("02-chosen.wav");
        gallery_check("tapping audio transfers directly to Music", files_open_row("02-chosen.wav"));
        gallery_check("Music opens its existing now-playing view for the chosen song",
            gallery_until("02-chosen.wav", 5000) && !strcmp(os_app_current(), "music") &&
                os_view_depth() == 2 && gallery_find_label(lv_screen_active(), LV_SYMBOL_PAUSE));
        files_shot(wide ? "files-music-wide" : "files-music");
        gallery_pointer_label(LV_SYMBOL_LIST);
        gallery_check("the external player keeps Music's actual queue",
            os_view_depth() == 3 && gallery_find_label(lv_screen_active(), "01-first.wav"));
        os_view_pop();
        gallery_check("Back from Queue returns to the external player",
            !strcmp(os_app_current(), "music") && os_view_depth() == 2);
        os_view_pop();
        gallery_check("Back from Music restores Files in the same folder",
            !strcmp(os_app_current(), "files") && files_wait_ready("02-chosen.wav"));
        files_open_row("02-chosen.wav");
        gallery_until(LV_SYMBOL_PAUSE, 5000);
        gallery_pointer_label(LV_SYMBOL_STOP);
        gallery_check("Stop also restores the original Files folder",
            !strcmp(os_app_current(), "files") && files_wait_ready("02-chosen.wav"));
        files_reopen();
        files_filter("DCIM");
        files_open_row("DCIM");
        files_wait_ready("photo.png");
        files_open_row("photo.png");
        if (wide) {
            lv_obj_t *preview = images_until(LV_COLOR_FORMAT_RGB565, 100, 4000);
            const lv_image_dsc_t *pixels = preview ? lv_image_get_src(preview) : NULL;
            gallery_check("landscape fits the independently known green image natively",
                pixels && lv_image_get_scale_x(preview) == 256 &&
                    ((const uint16_t *)(pixels->data + (pixels->header.h / 2) *
                                                           pixels->header.stride))[pixels->header.w / 2] ==
                        0x1c69);
            files_shot("files-image-wide");
            gallery_pointer_label("Open in Gallery");
        }
        gallery_check("images open their actual Gallery viewer",
            !strcmp(os_app_current(), "gallery") && gallery_until("photo.png", 4000) && os_view_depth() == 2);
        os_view_pop();
        gallery_check("Gallery returns to the original Files folder",
            !strcmp(os_app_current(), "files") && files_wait_ready("photo.png"));
        files_reopen();
        rename("/sdcard/Large", "/sdcard/Large.away");
        files_filter("Large");
        files_open_row("Large");
        gallery_check("a folder that cannot be read says so", files_wait_ready("Could not read this folder"));
        files_shot(wide ? "files-error-wide" : "files-error");
        rename("/sdcard/Large.away", "/sdcard/Large");
        gallery_check("and is read on the next try",
            gallery_pointer_label("Try again") && files_wait_ready("entry-0000.txt"));
        files_reopen();
        files_filter("Large");
        files_open_row("Large");
        files_wait_ready("entry-0000.txt");
        lv_obj_t *list = files_test_list();
        if (list) {
            lv_obj_scroll_to_y(list, 10000000, LV_ANIM_OFF);
            gallery_wait(180);
        }
        gallery_check("5,000 files remain virtual and support distant jumps",
            list && lv_obj_get_child_count(list) < 45 &&
                files_find_row(lv_screen_active(), "entry-4999.txt"));
        int32_t saved = list ? lv_obj_get_scroll_y(list) : 0;
        files_open_row("entry-4999.txt");
        if (os_view_depth() > 1) {
            os_view_pop();
        }
        list = files_test_list();
        gallery_check(
            "returning from text preserves list position", list && lv_obj_get_scroll_y(list) == saved);
        os_ui_set_rotation_mode(wide ? 0 : 90);
        gallery_wait(250);
        gallery_check("live rotation keeps Files available", !strcmp(os_app_current(), "files"));
        files_reopen();
        files_filter("Long paths");
        files_open_row("Long paths");
        const char *folder = getenv("AETHER_FILES_LONG_NAME");
        gallery_check("a long folder name remains tappable", folder && files_open_row(folder));
        files_wait_ready("chosen-document-with-a-long-name.txt");
        files_open_row("chosen-document-with-a-long-name.txt");
        gallery_check("a path longer than 256 bytes reads the selected file",
            files_wait_ready("EXPECTED LONG DOCUMENT") &&
                !gallery_find_label(lv_screen_active(), "WRONG TRUNCATED FILE"));
        files_shot(wide ? "files-long-wide" : "files-long");
        os_app_home();
    }
    /* This card starts without notes, and nothing to search in has no field. */
    os_ui_set_rotation_mode(0);
    os_app_open("notes");
    gallery_wait(200);
    gallery_check("Notes without a note has no search field",
        gallery_find_label(lv_screen_active(), "No notes yet") && !files_field(lv_screen_active()));
    files_shot("notes-empty");
    os_app_home();
    mkdir("/sdcard/notes", 0777);
    FILE *note = fopen("/sdcard/notes/1.txt", "w");
    if (note) {
        fputs("Milk", note);
        fclose(note);
    }
    os_app_open("notes");
    gallery_wait(200);
    gallery_check("and has one with the first note",
        gallery_find_label(lv_screen_active(), "Milk") && files_field(lv_screen_active()));
    files_shot("notes-one");
    lv_obj_t *field = files_field(lv_screen_active());
    if (field) {
        lv_textarea_set_text(field, "zzz");
    }
    gallery_wait(100);
    gallery_check(
        "a search that finds nothing says so", gallery_find_label(lv_screen_active(), "Nothing found") &&
                                                   !gallery_find_label(lv_screen_active(), "Milk"));
    files_shot("notes-none");
    if (field) {
        lv_textarea_set_text(field, "mil");
    }
    gallery_wait(100);
    gallery_check("and gives the note back when it matches",
        gallery_find_label(lv_screen_active(), "Milk") &&
            !gallery_find_label(lv_screen_active(), "Nothing found"));
    os_app_home();
    int audit_before = s_audit_bad + s_theme_bad;
    for (int language = 0; language < OS_LANG_COUNT; language++) {
        os_i18n_set_lang((os_lang_t)language);
        os_app_home();
        os_ui_set_rotation_mode(0);
        os_app_open("files");
        gallery_wait(250);
        audit_all_layers("files", OS_LANG_LABELS[language]);
        files_global_more();
        audit_all_layers("files", OS_LANG_LABELS[language]);
        os_modal_close();
        files_more("00 Ops portrait");
        audit_all_layers("files", OS_LANG_LABELS[language]);
        os_modal_close();
        if (language == OS_LANG_ES) {
            files_shot("files-home-es");
        }
    }
    os_i18n_set_lang(OS_LANG_EN);
    os_app_home();
    gallery_check("all six languages use complete fonts", s_audit_bad + s_theme_bad == audit_before);
    printf("Files: %d failure(s)\n", gallery_failures);
    return gallery_failures ? 1 : 0;
}
