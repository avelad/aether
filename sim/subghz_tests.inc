/* Exercise production callbacks, independent timing fixtures and persistence.
 * Uses an isolated card; optional screenshots are real rendered LVGL frames. */
#include "flipper_subghz.h"
#include "subghz_library.h"
#include "../components/app_subghz/subghz_workbench.h"
#include "app_subghz_i18n_W.inc"
enum {
    SGT_LIBRARY,
    SGT_CANCEL,
    SGT_SAVED,
    SGT_RAW_LAB,
    SGT_LIVE,
    SGT_CAPTURE,
    SGT_LISTEN,
    SGT_RECORD,
    SGT_REVIEW,
    SGT_STOP,
    SGT_DISCARD,
    SGT_ADD
};
/* os_confirm's red button, by language. */
static const char *const SG_REMOVE[] = {
    [OS_LANG_EN] = "Remove",
    [OS_LANG_ES] = "Quitar",
    [OS_LANG_FR] = "Retirer",
    [OS_LANG_DE] = "Entfernen",
    [OS_LANG_IT] = "Rimuovi",
    [OS_LANG_PT] = "Remover",
};

static const char *SG_T[2][12] = {
    {"Remotes", "Cancel", "Files", "RAW laboratory", "Listening…", "Capture", "Listen", "Record RAW",
        "Review signal", "Stop", "Discard", "+ Add remote"},
    {"Mandos", "Cancelar", "Archivos", "Laboratorio RAW", "Escuchando…", "Capturar", "Escuchar", "Grabar RAW",
        "Revisar señal", "Parar", "Descartar", "+ Añadir mando"}};
extern unsigned board_sim_subghz_tx_count(void);
static const char *sg_w(int id)
{
    return W_STR[os_i18n_lang()][id];
}
static const char *sg_t(int id)
{
    return SG_T[os_i18n_lang() == OS_LANG_ES][id];
}
static lv_obj_t *sg_find(lv_obj_t *o, const char *text)
{
    if (lv_obj_is_hidden(o)) {
        return NULL;
    }
    for (int i = (int)lv_obj_get_child_count(o) - 1; i >= 0; i--) {
        lv_obj_t *found = sg_find(lv_obj_get_child(o, i), text);
        if (found) {
            return found;
        }
    }
    return lv_obj_check_type(o, &lv_label_class) && !strcmp(lv_label_get_text(o), text) ? o : NULL;
}
static lv_obj_t *sg_contains(lv_obj_t *o, const char *text)
{
    if (lv_obj_is_hidden(o)) {
        return NULL;
    }
    for (int i = (int)lv_obj_get_child_count(o) - 1; i >= 0; i--) {
        lv_obj_t *found = sg_contains(lv_obj_get_child(o, i), text);
        if (found) {
            return found;
        }
    }
    return lv_obj_check_type(o, &lv_label_class) && strstr(lv_label_get_text(o), text) ? o : NULL;
}
static void sg_main_layout(bool portrait)
{
    (void)portrait;
    int clipped = s_clip_bad;
    check_clipping(lv_screen_active(), "subghz");
    step("labels remain inside their controls", clipped == s_clip_bad);
}
/* These assertions never scroll: a reachable action below the fold still
 * fails. Library and signal lists can scroll independently of their actions. */
/* WAIT FOR THE SCREEN, NOT FOR A NUMBER OF FRAMES.
 *
 * Listen, Record and Stop hand the radio to and from the worker thread, and
 * the screen that follows is built when the worker has actually let go -- in
 * real time, not in frames. A fixed settle() after the tap fails when the host
 * is busy, so each lookup polls, a frame at a time, for up to
 * SG_WAIT_FRAMES before it gives up. */
#define SG_WAIT_FRAMES 600
static bool sg_action_ok(const char *text)
{
    lv_obj_t *label = sg_find(lv_screen_active(), text);
    lv_obj_t *control = label;
    while (control && !lv_obj_is_clickable(control)) {
        control = lv_obj_get_parent(control);
    }
    bool visible = control != NULL;
    lv_area_t area = {0};
    if (control) {
        lv_obj_get_coords(control, &area);
    }
    for (lv_obj_t *p = control; p && visible; p = lv_obj_get_parent(p)) {
        lv_area_t clip;
        lv_obj_get_coords(p, &clip);
        visible = area.x1 >= clip.x1 && area.x2 <= clip.x2 && area.y1 >= clip.y1 && area.y2 <= clip.y2;
    }
    return visible && area.y1 >= 48 && area.x1 >= 0 && area.x2 < lv_display_get_horizontal_resolution(NULL) &&
           area.y2 < lv_display_get_vertical_resolution(NULL);
}
static void sg_action_visible(const char *text)
{
    bool visible = sg_action_ok(text);
    for (int f = 0; f < SG_WAIT_FRAMES && !visible; f++) {
        settle(1);
        visible = sg_action_ok(text);
    }
    step(text, visible);
}
static bool sg_click(const char *text)
{
    /* Found AND on screen: a control can exist a few frames before its view
     * has been laid out where a finger can reach it. See SG_WAIT_FRAMES. */
    for (int f = 0; f <= SG_WAIT_FRAMES; f += 10) {
        lv_obj_t *l = sg_find(lv_layer_top(), text);
        if (!l) {
            l = sg_find(lv_screen_active(), text);
        }
        for (lv_obj_t *o = l; o; o = lv_obj_get_parent(o)) {
            if (lv_obj_is_clickable(o)) {
                lv_obj_scroll_to_view_recursive(o, LV_ANIM_OFF);
                settle(10);
                lv_area_t a;
                lv_obj_get_coords(o, &a);
                int x = (a.x1 + a.x2) / 2, y = (a.y1 + a.y2) / 2;
                if (x < 0 || y < 0 || x >= lv_display_get_horizontal_resolution(NULL) ||
                    y >= lv_display_get_vertical_resolution(NULL)) {
                    break;
                }
                tap(x, y, 12);
                return true;
            }
        }
        if (!l) {
            settle(10);
        }
    }
    return false;
}
static lv_obj_t *sg_field(lv_obj_t *o, unsigned *index)
{
    if (lv_obj_check_type(o, &lv_textarea_class) && (*index)-- == 0) {
        return o;
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
        lv_obj_t *found = sg_field(lv_obj_get_child(o, i), index);
        if (found) {
            return found;
        }
    }
    return NULL;
}
static lv_obj_t *sg_switch(lv_obj_t *o)
{
    if (lv_obj_check_type(o, &lv_switch_class)) {
        return o;
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
        lv_obj_t *found = sg_switch(lv_obj_get_child(o, i));
        if (found) {
            return found;
        }
    }
    return NULL;
}
static void sg_set(unsigned index, const char *text)
{
    lv_obj_t *t = sg_field(lv_layer_top(), &index);
    step("name field exists", t != NULL);
    if (t) {
        lv_textarea_set_text(t, text);
    }
}
static bool sg_wait(const char *text, int milliseconds)
{
    for (int i = 0; i < milliseconds / 20; i++) {
        if (sg_find(lv_screen_active(), text)) {
            return true;
        }
        settle(10);
    }
    return false;
}
static void sg_shot(int orientation, const char *name)
{
    settle(15);
    audit_all_layers("subghz", "workbench");
    int clips = s_clip_bad, touch = s_small_target, scroll = s_scroll_stuck;
    /* The shell keeps covered views in the tree. Inspect the top view's
     * root, which is a child of the shell content, rather than their stale
     * layouts underneath it. make_view_root() establishes this ancestry. */
    lv_obj_t *view = sg_find(lv_screen_active(), sg_t(SGT_CAPTURE));
    while (view) {
        lv_obj_t *content = lv_obj_get_parent(view);
        lv_obj_t *band = content ? lv_obj_get_parent(content) : NULL;
        if (band && lv_obj_get_parent(band) == lv_screen_active()) {
            break;
        }
        view = content;
    }
    step("active view root exists", view != NULL);
    if (!view) {
        return;
    }
    check_clipping(view, "subghz");
    check_clipping(lv_layer_top(), "subghz");
    check_touch(view, "subghz", "workbench", 0);
    check_touch(lv_layer_top(), "subghz", "modal", 0);
    check_scroll(view, "subghz", 0);
    step("screen text, targets and scrolling fit",
        clips == s_clip_bad && touch == s_small_target && scroll == s_scroll_stuck);
    const char *dir = getenv("AETHER_SUBGHZ_SHOTS");
    if (!dir) {
        return;
    }
    char path[512];
    snprintf(path, sizeof(path), "%s/%s-%s-%s.bmp", dir,
        getenv("AETHER_PANEL") ? getenv("AETHER_PANEL") : "amoled", orientation ? "landscape" : "portrait",
        name);
    settle(15);
    step("write LVGL screenshot", os_ui_sim_screenshot(path));
}
static lv_obj_t *sg_line(lv_obj_t *o)
{
    if (lv_obj_is_hidden(o)) {
        return NULL;
    }
    for (int i = (int)lv_obj_get_child_count(o) - 1; i >= 0; i--) {
        lv_obj_t *found = sg_line(lv_obj_get_child(o, i));
        if (found) {
            return found;
        }
    }
    return lv_obj_check_type(o, &lv_line_class) ? o : NULL;
}
static unsigned long sg_checksum(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        return 0;
    }
    unsigned long h = 2166136261u;
    int c;
    while ((c = fgetc(f)) != EOF) {
        h = (h ^ (unsigned)c) * 16777619u;
    }
    fclose(f);
    return h;
}
static int run_subghz_test(void)
{
    for (int f = 0; f < 3000 && !os_app_count(); f++) {
        settle(1);
    }
    if (!os_app_count() || !board_sd_mounted()) {
        return 1;
    }
    harness_unlock();
    os_i18n_set_lang(getenv("AETHER_SUBGHZ_SPANISH") ? OS_LANG_ES : OS_LANG_EN);
    os_ui_set_keyboard_landscape(false);
    os_ui_keyboard_landscape_apply(board_keyboard_attached());
    const bool unknown = getenv("AETHER_SUBGHZ_NOISY") != NULL;
    for (int orientation = 0; orientation < 2; orientation++) {
        os_app_home();
        os_ui_set_rotation_mode(orientation ? 90 : 0);
        settle(60);
        mkdir("/sdcard/subghz", 0777);
        remove("/sdcard/subghz/library.tsv");
        remove("/sdcard/subghz/library.tsv.bak");
        int32_t pulses[256];
        size_t n = board_subghz_last_pulses(pulses, 256);
        board_subghz_signal_t raw = {.frequency = 433920000, .preset = 0};
        step("save independent RAW fixture", board_subghz_save("/sdcard/subghz/sample.sub", &raw, pulses, n));
        unsigned long original = sg_checksum("/sdcard/subghz/sample.sub");
        os_app_open("subghz");
        settle(120);
        sg_main_layout(!orientation);
        os_ui_set_rotation_mode(orientation ? 0 : 90);
        settle(160);
        sg_main_layout(orientation);
        os_ui_set_rotation_mode(orientation ? 90 : 0);
        settle(160);
        sg_main_layout(!orientation);
        sg_shot(orientation, "01-app");
        step("capture tab is integrated", sg_click(sg_t(SGT_CAPTURE)));
        settle(30);
        sg_shot(orientation, "01a-capture");
        step("listen starts from capture", sg_click(sg_t(SGT_LISTEN)));
        settle(40);
        sg_action_visible(sg_t(SGT_REVIEW));
        sg_action_visible(sg_t(SGT_STOP));
        sg_shot(orientation, "01b-listen");
        os_ui_set_rotation_mode(orientation ? 0 : 90);
        settle(140);
        sg_action_visible(sg_t(SGT_REVIEW));
        sg_action_visible(sg_t(SGT_STOP));
        os_ui_set_rotation_mode(orientation ? 90 : 0);
        settle(140);
        step("stop listening returns to capture", sg_click(sg_t(SGT_STOP)));
        settle(30);
        step("record starts from capture", sg_click(sg_t(SGT_RECORD)));
        settle(40);
        sg_action_visible(sg_t(SGT_STOP));
        sg_action_visible(sg_t(SGT_DISCARD));
        sg_shot(orientation, "01c-record");
        step("stop recording opens review", sg_click(sg_t(SGT_STOP)));
        settle(40);
        step("record review releases the receiver", !board_subghz_running());
        sg_action_visible(os_i18n_lang() == OS_LANG_ES ? "Enviar" : "Send");
        sg_action_visible(sg_w(W_NEW_REMOTE));
        unsigned review_sent = board_sim_subghz_tx_count();
        step("RAW review sends directly once", sg_click(os_i18n_lang() == OS_LANG_ES ? "Enviar" : "Send") &&
                                                   !os_modal_is_open() &&
                                                   board_sim_subghz_tx_count() == review_sent + 1);
        os_ui_set_rotation_mode(orientation ? 0 : 90);
        settle(140);
        sg_shot(!orientation, "01d-raw-review-rotated");
        os_ui_set_rotation_mode(orientation ? 90 : 0);
        settle(140);
        os_view_pop();
        settle(40);
        step("record can restart after review", sg_click(os_i18n_lang() == OS_LANG_ES ? "Grabar" : "Record"));
        settle(40);
        os_ui_set_rotation_mode(orientation ? 0 : 90);
        settle(140);
        sg_action_visible(sg_t(SGT_STOP));
        sg_action_visible(sg_t(SGT_DISCARD));
        os_ui_set_rotation_mode(orientation ? 90 : 0);
        settle(140);
        step("discard returns to capture", sg_click(sg_t(SGT_DISCARD)));
        settle(30);

        step("frequency search starts from capture",
            sg_click(os_i18n_lang() == OS_LANG_ES ? "Buscar frecuencia" : "Find frequency"));
        settle(100);
        sg_action_visible(os_i18n_lang() == OS_LANG_ES ? "Escuchar aquí" : "Listen here");
        sg_action_visible(sg_t(SGT_STOP));
        sg_shot(orientation, "01e-analyser");
        step("stop frequency search returns to capture", sg_click(sg_t(SGT_STOP)));
        settle(30);
        step("open library by tapping its label", sg_click(sg_t(SGT_LIBRARY)));
        settle(30);
        step("library stops the receiver", !board_subghz_running());
        sg_shot(orientation, "02-library-empty");
        step("start detection", sg_click(orientation ? sg_t(SGT_ADD) : sg_w(W_ADD)));
        sg_action_visible(os_word(OS_W_CANCEL));
        sg_shot(orientation, "03-noise");
        step("baseline advances to channel search", sg_wait(sg_w(W_HOLD_BUTTON), 6000));
        sg_shot(orientation, "04-channel");
        step("channel asks for a release", sg_wait(sg_w(W_RELEASE_BUTTON), 3000));
        sg_shot(orientation, "04a-release");
        step("stronger 927 MHz background is not selected",
            sg_contains(lv_screen_active(), "433.92 MHz") != NULL &&
                sg_contains(lv_screen_active(), "927.00 MHz") == NULL);
        setenv("AETHER_SUBGHZ_REMOTE_RELEASED", "1", 1);
        step("quiet observations ask for another press", sg_wait(sg_w(W_PRESS_AGAIN), 3000));
        sg_shot(orientation, "04b-press-again");
        unsetenv("AETHER_SUBGHZ_REMOTE_RELEASED");
        step("candidate advances to protocol search", sg_wait(sg_w(W_KEEP_PRESSING), 3000));
        sg_shot(orientation, "05-protocol");
        step("receiver tunes the confirmed remote channel", board_subghz_frequency() == 433920000u);
        if (unknown) {
            step("four presets reach unknown result", sg_wait(sg_w(W_NOT_RECOGNIZED), 16000));
            step("unknown capture offers RAW saving", sg_find(lv_screen_active(), sg_w(W_SAVE_RAW)) != NULL);
            sg_shot(orientation, "06-unknown");
            step("save unsupported capture", sg_click(sg_w(W_SAVE_RAW)) && sg_click(sg_w(W_NEW_REMOTE)));
            sg_set(0, "Sin identificar");
            sg_click(os_word(OS_W_SAVE));
            settle(20);
            sg_library_t unknown_model;
            bool saved = sg_library_load(&unknown_model, "/sdcard/subghz/library.tsv") &&
                         unknown_model.button_count == 1;
            char path[128];
            snprintf(path, sizeof(path), "/sdcard/subghz/%s.sub", saved ? unknown_model.buttons[0].file : "");
            board_subghz_signal_t captured;
            size_t count = 0;
            step("fallback stores RAW with captured preset",
                saved && board_subghz_load(path, &captured, pulses, 256, &count) &&
                    !strcmp(captured.protocol, "RAW") && captured.frequency == 433920000 &&
                    captured.preset == 0 && count > 0);
            os_app_home();
            continue;
        }
        step("repeated frames recognise Princeton", sg_wait(sg_w(W_RECOGNIZED), 3000));
        sg_action_visible(sg_w(W_SAVE_BUTTON));
        sg_shot(orientation, "06-result");
        step("successful detection stops radio", !board_subghz_running() && !board_subghz_analysing());
        step("open saving", sg_click(sg_w(W_SAVE_BUTTON)));
        sg_shot(orientation, "07-group");
        step("create remote", sg_click(sg_w(W_NEW_REMOTE)));
        sg_set(0, "Garaje");
        sg_shot(orientation, "08-name");
        /* Save must fit before the tap, without sg_click scrolling it. */
        lv_obj_t *save_label = sg_find(lv_layer_top(), os_word(OS_W_SAVE));
        lv_area_t save_area = {0};
        if (save_label) {
            lv_obj_get_coords(lv_obj_get_parent(save_label), &save_area);
        }
        step("save form action is visible without scrolling",
            save_label && save_area.y1 >= 0 && save_area.y2 < lv_display_get_vertical_resolution(NULL));
        step("save button A", sg_click(os_word(OS_W_SAVE)));
        settle(30);
        sg_library_t model;
        step("saved A has its own key file", sg_library_load(&model, "/sdcard/subghz/library.tsv") &&
                                                 model.remote_count == 1 && model.button_count == 1 &&
                                                 !strcmp(model.buttons[0].name, "A"));
        char first[128];
        snprintf(first, sizeof(first), "/sdcard/subghz/%s.sub", model.buttons[0].file);
        settle(80);
        step("saving returns to the remote controls", os_view_depth() == 1);
        sg_shot(orientation, "09-library");
        unsigned sent = board_sim_subghz_tx_count();
        step("A sends directly without confirmation",
            sg_click("A") && !os_modal_is_open() && board_sim_subghz_tx_count() == sent + 1);
        step("direct send acknowledges the selected button",
            sg_contains(lv_screen_active(), sg_w(W_SENT)) != NULL);
        sg_shot(orientation, "10-direct-send");
        step("inspect independently saved signals", sg_click(sg_w(W_DETAILS)));
        sg_shot(orientation, "11-signals");
        sg_click(os_word(OS_W_CLOSE));
        settle(60);
        step("open saved signals", sg_click(sg_t(SGT_SAVED)));
        settle(60);
        step("select RAW fixture", sg_click("sample"));
        sg_shot(orientation, "12-saved-raw");
        step("open RAW laboratory", sg_click(sg_t(SGT_RAW_LAB)));
        sg_action_visible(sg_w(W_DECODE));
        sg_action_visible(sg_w(W_SAVE_RAW));
        sg_shot(orientation, "13-raw");
        int checked = 0, bad = 0;
        check_slider_ends(lv_screen_active(), &checked, &bad);
        step("RAW pan knob fits at both ends", checked == 4 && bad == 0);
        step("zoom actual timings", sg_click(sg_w(W_ZOOM_IN)));
        sg_shot(orientation, "14-zoom");
        step("decode on worker", sg_click(sg_w(W_DECODE)));
        step("RAW decodes known key", sg_wait(sg_w(W_RECOGNIZED), 6000));
        sg_action_visible(sg_w(W_SAVE_REMOTE));
        sg_shot(orientation, "15-decoded");
        step("original RAW bytes preserved", original == sg_checksum("/sdcard/subghz/sample.sub"));
        step("save decoded button", sg_click(sg_w(W_SAVE_REMOTE)));
        char add[96];
        snprintf(add, sizeof(add), sg_w(W_ADD_TO), "Garaje");
        step("group into existing remote", sg_click(add));
        sg_shot(orientation, "16-button-b");
        step("save button B", sg_click(os_word(OS_W_SAVE)));
        settle(20);
        step("A and B have separate files", sg_library_load(&model, "/sdcard/subghz/library.tsv") &&
                                                model.remote_count == 1 && model.button_count == 2 &&
                                                !strcmp(model.buttons[1].name, "B") &&
                                                strcmp(model.buttons[0].file, model.buttons[1].file));
        settle(80);
        sg_click(sg_t(SGT_LIBRARY));
        settle(40);
        if (!orientation) {
            sg_click("Garaje");
            settle(30);
        }
        sg_shot(orientation, "17-two-buttons");
        step("add a button from the remote controls", sg_click(sg_w(W_ADD_BUTTON)));
        step("button assistant measures then searches", sg_wait(sg_w(W_HOLD_BUTTON), 6000));
        step("button assistant asks for release", sg_wait(sg_w(W_RELEASE_BUTTON), 3000));
        setenv("AETHER_SUBGHZ_REMOTE_RELEASED", "1", 1);
        step("button assistant asks for another press", sg_wait(sg_w(W_PRESS_AGAIN), 3000));
        unsetenv("AETHER_SUBGHZ_REMOTE_RELEASED");
        step("button assistant recognises the signal", sg_wait(sg_w(W_RECOGNIZED), 6000));
        step("save directly into the selected remote", sg_click(sg_w(W_SAVE_BUTTON)));
        unsigned second_field = 1;
        step("adding a button asks only for its name", sg_field(lv_layer_top(), &second_field) == NULL);
        sg_set(0, "Auxiliar");
        step("save the extra button", sg_click(os_word(OS_W_SAVE)));
        settle(30);
        step("extra button preserves the selected remote",
            sg_library_load(&model, "/sdcard/subghz/library.tsv") && model.remote_count == 1 &&
                model.button_count == 3 && !strcmp(model.buttons[2].name, "Auxiliar"));
        settle(80);
        step("edit remote", (sg_click(sg_w(W_DETAILS)) && sg_click(os_word(OS_W_EDIT))));
        sg_set(0, "Mi garaje");
        lv_obj_t *favorite = sg_switch(lv_layer_top());
        if (favorite) {
            lv_area_t a;
            lv_obj_get_coords(favorite, &a);
            tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2, 20);
        }
        sg_shot(orientation, "18-edit");
        step("rename remote", sg_click(os_word(OS_W_SAVE)));
        settle(30);
        step("favourite persists",
            sg_library_load(&model, "/sdcard/subghz/library.tsv") && model.remotes[0].favorite);
        if (!orientation) {
            os_view_pop();
            settle(30);
        }
        step("search library", sg_click(os_word(OS_W_SEARCH)));
        sg_set(0, "garaje");
        sg_click(os_word(OS_W_SEARCH));
        settle(30);
        step("search finds renamed remote", sg_find(lv_screen_active(), "Mi garaje") != NULL);
        if (!orientation) {
            sg_click("Mi garaje");
            settle(30);
        }
        (void)(sg_click(sg_w(W_DETAILS)) && sg_click(os_word(OS_W_EDIT)));
        sg_click("A");
        sg_shot(orientation, "19-edit-button");
        sg_set(0, "Principal");
        sg_click(os_word(OS_W_SAVE));
        settle(20);
        step("button rename persists", sg_library_load(&model, "/sdcard/subghz/library.tsv") &&
                                           !strcmp(model.buttons[0].name, "Principal"));
        (void)(sg_click(sg_w(W_DETAILS)) && sg_click(os_word(OS_W_EDIT)));
        sg_click("Principal");
        step("remove association", sg_click(sg_w(W_UNLINK)));
        settle(30);
        sg_shot(orientation, "19-remove-button");
        step("removing asks first",
            sg_library_load(&model, "/sdcard/subghz/library.tsv") && model.button_count == 3);
        step("the red button removes it", sg_click(SG_REMOVE[os_i18n_lang()]));
        settle(30);
        struct stat st;
        step("removing association preserves signal",
            stat(first, &st) == 0 && sg_library_load(&model, "/sdcard/subghz/library.tsv") &&
                model.button_count == 2);
        FILE *legacy = fopen("/sdcard/subghz/legacy.asub", "w");
        bool legacy_written = legacy && fputs(
                                            "Protocol: Princeton\nFrequency: 433920000\nPreset: 0\nText: "
                                            "Princeton 24bit\nPulses: 6\n350 -1050 1050 -350 350 -1050\n",
                                            legacy) >= 0;
        if (legacy) {
            fclose(legacy);
        }
        step("associate an independent legacy record",
            legacy_written && sg_library_add_button(&model, model.remotes[0].id, "Legacy", "legacy") &&
                sg_library_save(&model, "/sdcard/subghz/library.tsv"));
        os_app_home();
        settle(20);
        os_app_open("subghz");
        settle(40);
        if (!orientation) {
            sg_click("Mi garaje");
            settle(20);
        }
        unsigned legacy_sent = board_sim_subghz_tx_count();
        step("legacy headers load and send without losing compatibility",
            sg_click("Legacy") && !os_modal_is_open() && board_sim_subghz_tx_count() == legacy_sent + 1);
        os_app_home();
        settle(20);
        os_app_open("subghz");
        settle(20);
        int32_t dense[2048];
        for (size_t i = 0; i < 2048; i++) {
            dense[i] = i & 1 ? -40 : 40;
        }
        subghz_workbench_raw_open(&raw, dense, 2048, NULL);
        settle(20);
        lv_obj_t *line = sg_line(lv_screen_active());
        uint32_t points = line ? lv_line_get_point_count(line) : 0;
        const lv_point_precise_t *plotted = line ? lv_line_get_points(line) : NULL;
        step(
            "dense waveform reaches the right edge", points >= 2 * (lv_obj_get_width(line) - 2) &&
                                                         plotted[points - 1].x >= lv_obj_get_width(line) - 2);
        os_app_home();
        settle(20);
    }
    for (int lang = 0; lang < OS_LANG_COUNT; lang++) {
        os_i18n_set_lang(lang);
        for (int orientation = 0; orientation < 2; orientation++) {
            os_ui_set_rotation_mode(orientation ? 90 : 0);
            settle(60);
            os_app_open("subghz");
            settle(120);
            sg_main_layout(false);
            audit_all_layers("subghz", "initial");
            os_app_home();
            settle(20);
        }
    }
    for (int lang = 0; lang < OS_LANG_COUNT; lang++) {
        for (int id = 0; id < W_COUNT; id++) {
            audit_text(W_STR[lang][id], &aether_font_20, "subghz", "all", "translation");
            audit_text(W_STR[lang][id], &aether_font_26, "subghz", "all", "translation");
            audit_text(W_STR[lang][id], &aether_font_32, "subghz", "all", "translation");
        }
    }
    step("new screens and all translations have glyphs", s_audit_bad == 0 && s_theme_bad == 0);
    printf("subghz UI: %s\n", s_story_fail ? "FAILED" : "all checks passed");
    return s_story_fail ? 1 : 0;
}
