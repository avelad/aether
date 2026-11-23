#include "os_modal.h"
void sim_key_push(int key, char ch);
void sim_wifi_join_now(const char *ssid);
/* Input expectations are the interaction contract: registering is inert,
 * explicit editing is visible, and covered views never receive characters. */
static lv_obj_t *input_test_root, *input_test_first, *input_test_last;
static lv_obj_t *input_test_keyboard(lv_obj_t *o)
{
    if (lv_obj_check_type(o, &lv_keyboard_class)) {
        return o;
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
        lv_obj_t *kb = input_test_keyboard(lv_obj_get_child(o, i));
        if (kb) {
            return kb;
        }
    }
    return NULL;
}
static bool input_test_up(void)
{
    lv_obj_t *kb = input_test_keyboard(lv_layer_top());
    return kb && !lv_obj_is_hidden(kb);
}
static void input_test_shot(const char *name, int wide)
{
    const char *dir = getenv("AETHER_INPUT_SHOTS");
    if (!dir) {
        return;
    }
    char path[512];
    snprintf(path, sizeof path, "%s/%s-%s.bmp", dir, name, wide ? "landscape" : "portrait");
    settle(60);
    lv_refr_now(NULL);
    step("capture saved", os_ui_sim_screenshot(path));
}
static void input_test_create(lv_obj_t *root)
{
    input_test_root = root;
    lv_obj_set_scrollable(root, true);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 16, 0);
    lv_obj_set_style_pad_row(root, 16, 0);
    lv_obj_t *title = lv_label_create(root);
    lv_label_set_text(title, "Input regression: editable fields");
    input_test_first = lv_textarea_create(root);
    lv_textarea_set_one_line(input_test_first, true);
    lv_textarea_set_text(input_test_first, "First field");
    lv_obj_set_width(input_test_first, LV_PCT(100));
    os_input_bind(input_test_first);
    lv_obj_t *spacer = lv_obj_create(root);
    lv_obj_set_size(spacer, 1, lv_display_get_vertical_resolution(NULL));
    lv_obj_set_clickable(spacer, false);
    input_test_last = lv_textarea_create(root);
    lv_textarea_set_one_line(input_test_last, true);
    lv_textarea_set_text(input_test_last, "123");
    lv_obj_set_width(input_test_last, LV_PCT(100));
    os_input_bind(input_test_last);
    os_input_bind_number(input_test_last); /* Rebinding must replace the type. */
}
static bool input_test_visible(lv_obj_t *ta)
{
    lv_area_t a, r, k;
    lv_obj_get_coords(ta, &a);
    lv_obj_get_coords(lv_obj_get_parent(ta), &r);
    lv_obj_t *kb = input_test_keyboard(lv_layer_top());
    lv_obj_get_coords(kb, &k);
    return a.y1 >= r.y1 && a.y1 >= 0 && a.y2 < k.y1 && a.y2 <= r.y2;
}
static void input_test_tap(lv_obj_t *ta)
{
    lv_obj_scroll_to_view_recursive(ta, LV_ANIM_OFF);
    settle(80);
    lv_area_t a;
    lv_obj_get_coords(ta, &a);
    tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2, 80);
    settle(60);
}
static lv_obj_t *input_test_field(lv_obj_t *o, bool last)
{
    if (lv_obj_is_hidden(o)) {
        return NULL;
    }
    if (lv_obj_check_type(o, &lv_textarea_class)) {
        return o;
    }
    uint32_t n = lv_obj_get_child_count(o);
    for (uint32_t i = 0; i < n; i++) {
        lv_obj_t *ta = input_test_field(lv_obj_get_child(o, last ? n - i - 1 : i), last);
        if (ta) {
            return ta;
        }
    }
    return NULL;
}
static int input_test_collect(lv_obj_t *o, lv_obj_t **fields, int n)
{
    if (lv_obj_is_hidden(o) || lv_obj_has_state(o, LV_STATE_DISABLED)) {
        return n;
    }
    if (lv_obj_check_type(o, &lv_textarea_class) && n < 32) {
        fields[n++] = o;
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
        n = input_test_collect(lv_obj_get_child(o, i), fields, n);
    }
    return n;
}
/* The shell keeps older views mounted. Tests must tap the foreground view,
 * never a same-labelled Settings row underneath it. */
static lv_obj_t *input_test_foreground(void)
{
    lv_obj_t *band = lv_obj_get_child(lv_screen_active(), 1);
    lv_obj_t *content = band ? lv_obj_get_child(band, 0) : NULL;
    return content && lv_obj_get_child_count(content) ? lv_obj_get_child(content, -1) : NULL;
}
static lv_obj_t *input_test_action(lv_obj_t *root, lv_obj_t *o, const char *text)
{
    if (lv_obj_is_hidden(o)) {
        return NULL;
    }
    if (lv_obj_check_type(o, &lv_label_class) && !strcmp(lv_label_get_text(o), text)) {
        lv_obj_t *action = o;
        while (action && action != root) {
            if (lv_obj_get_event_count(action) && lv_obj_is_clickable(action)) {
                return action;
            }
            action = lv_obj_get_parent(action);
        }
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
        lv_obj_t *action = input_test_action(root, lv_obj_get_child(o, i), text);
        if (action) {
            return action;
        }
    }
    return NULL;
}
static bool input_test_click(const char *text)
{
    /* These are app-view actions. A shade left by an earlier fixture covers
     * their pointer targets; shade input blocking is exercised separately. */
    os_notify_close_shade();
    settle(20);
    lv_obj_t *root = input_test_foreground();
    lv_obj_t *o = root ? input_test_action(root, root, text) : NULL;
    if (!o) {
        return false;
    }
    input_test_tap(o);
    return true;
}
static void input_test_real(const char *name, int wide)
{
    os_notify_close_shade();
    settle(20);
    lv_obj_t *ta = input_test_field(input_test_foreground(), true);
    step(name, ta != NULL);
    if (!ta) {
        return;
    }
    step("real screen enters without a cursor", !lv_obj_has_state(ta, LV_STATE_FOCUSED) && !input_test_up());
    char label[120];
    snprintf(label, sizeof label, "%s-entry", name);
    input_test_shot(label, wide);
    lv_obj_t *root = input_test_foreground();
    lv_obj_t *fields[32];
    int n = input_test_collect(root, fields, 0);
    for (int i = 0; i < n; i++) {
        ta = fields[i];
        input_test_tap(ta);
        step("real field opens virtual keyboard", input_test_up());
        lv_area_t a, k;
        lv_obj_get_coords(ta, &a);
        lv_obj_get_coords(input_test_keyboard(lv_layer_top()), &k);
        step("real field remains above keyboard",
            a.y1 >= 0 && a.y1 < k.y1 && (!lv_textarea_get_one_line(ta) || a.y2 < k.y1));
        snprintf(label, sizeof label, "%s-field%02d-editing", name, i);
        input_test_shot(label, wide);
        os_input_hide();
        settle(40);
    }
}
static void input_contract_pass(int wide)
{
    const os_view_t fixture = {.on_create = input_test_create};
    os_ui_set_rotation_mode(wide ? 90 : 0);
    settle(80);
    for (int accessory = 0; accessory < 2; accessory++) {
        setenv("AETHER_KEYBOARD", accessory ? "1" : "0", 1);
        for (int mode = 0; mode < 3; mode++) {
            os_input_set_kb_mode((os_kb_mode_t)mode);
            os_notify_close_shade();
            os_app_open("settings");
            os_view_push(&fixture);
            settle(80);
            bool auto_focus = accessory && mode == OS_KB_PHYSICAL;
            step("only attached physical-only auto-focuses",
                lv_obj_has_state(input_test_first, LV_STATE_FOCUSED) == auto_focus);
            step("entry never raises virtual keyboard", !input_test_up());
            char name[100];
            snprintf(name, sizeof name, "entry-accessory%d-mode%d", accessory, mode);
            input_test_shot(name, wide);
            input_test_tap(input_test_last);
            bool virtual = !(accessory && mode == OS_KB_PHYSICAL);
            step("tap follows effective keyboard preference", input_test_up() == virtual);
            if (virtual) {
                step("lower numeric field is fully visible", input_test_visible(input_test_last));
                step("numeric rebind selects only number keypad",
                    lv_keyboard_get_mode(input_test_keyboard(lv_layer_top())) == LV_KEYBOARD_MODE_NUMBER);
                snprintf(name, sizeof name, "lower-accessory%d-mode%d", accessory, mode);
                input_test_shot(name, wide);
                lv_textarea_set_cursor_pos(input_test_last, LV_TEXTAREA_CURSOR_LAST);
                step("virtual keypad inserts a digit",
                    mesh_ui_key("7") && !strcmp(lv_textarea_get_text(input_test_last), "1237"));
                step("virtual OK ends editing", mesh_ui_key(LV_SYMBOL_OK) && !input_test_up() &&
                                                    !lv_obj_has_state(input_test_last, LV_STATE_FOCUSED));
            }
            os_input_hide();
            settle(30);
            step("dismiss removes cursor and keyboard binding",
                !lv_obj_has_state(input_test_last, LV_STATE_FOCUSED) &&
                    lv_keyboard_get_textarea(input_test_keyboard(lv_layer_top())) == NULL);
            input_test_tap(input_test_last);
            step("same-field tap reopens editing",
                lv_obj_has_state(input_test_last, LV_STATE_FOCUSED) && input_test_up() == virtual);
            os_input_hide();
            os_view_pop();
        }
    }
    setenv("AETHER_KEYBOARD", "1", 1);
    os_input_set_kb_mode(OS_KB_BOTH);
    os_app_open("settings");
    os_view_push(&fixture);
    settle(50);
    sim_key_push(BOARD_KEY_TAB, 0);
    settle(600);
    step("Tab starts at first field without prior touch",
        lv_obj_has_state(input_test_first, LV_STATE_FOCUSED));
    sim_key_push(BOARD_KEY_CHAR, 'X');
    settle(80);
    step("physical text shares explicit editing target",
        !strcmp(lv_textarea_get_text(input_test_first), "First fieldX"));
    sim_key_push(BOARD_KEY_ESC, 0);
    settle(60);
    sim_key_push(BOARD_KEY_CHAR, 'Y');
    settle(60);
    step("Escape prevents further physical input",
        !strcmp(lv_textarea_get_text(input_test_first), "First fieldX") && !input_test_up());
    input_test_shot("escape-cleared", wide);
    input_test_tap(input_test_last);
    os_ui_set_rotation_mode(wide ? 0 : 90);
    settle(80);
    step("rotation keeps lower field visible", input_test_up() && input_test_visible(input_test_last));
    input_test_shot("rotate-while-editing", !wide);
    os_ui_set_rotation_mode(wide ? 90 : 0);
    settle(80);
    os_input_hide();
    lv_obj_t *card = os_modal_open(OS_MODAL_CENTRE);
    lv_obj_t *title = lv_label_create(card);
    lv_label_set_text(title, "Modal input");
    lv_obj_t *modal_field = lv_textarea_create(card);
    lv_textarea_set_one_line(modal_field, true);
    os_input_bind(modal_field);
    settle(50);
    input_test_tap(modal_field);
    step("modal field receives editing", input_test_up() && lv_obj_has_state(modal_field, LV_STATE_FOCUSED));
    input_test_shot("modal-editing", wide);
    os_modal_close();
    settle(50);
    step("closing modal clears editing",
        !input_test_up() && !lv_obj_has_state(input_test_first, LV_STATE_FOCUSED));
    os_notify_open_shade();
    settle(50);
    sim_key_push(BOARD_KEY_TAB, 0);
    settle(60);
    step("notification shade blocks background fields",
        !input_test_up() && !lv_obj_has_state(input_test_first, LV_STATE_FOCUSED));
    input_test_shot("shade-blocks-input", wide);
    os_notify_close_shade();
    lv_obj_t *old = input_test_first;
    os_view_push(&fixture);
    settle(50);
    sim_key_push(BOARD_KEY_TAB, 0);
    settle(60);
    sim_key_push(BOARD_KEY_CHAR, 'Z');
    settle(60);
    step(
        "covered view receives no keys", !strcmp(lv_textarea_get_text(old), "First fieldX") &&
                                             !strcmp(lv_textarea_get_text(input_test_first), "First fieldZ"));
    input_test_shot("covered-view", wide);
    os_view_pop();
    os_view_pop();
    os_input_set_kb_mode(OS_KB_PHYSICAL);
    os_view_push(&fixture);
    settle(50);
    setenv("AETHER_KEYBOARD", "0", 1);
    input_test_tap(input_test_last);
    step("unplugged physical-only permits virtual editing", input_test_up());
    input_test_shot("unplug-fallback", wide);
    os_view_pop();
    os_input_set_kb_mode(OS_KB_BOTH);
}

/* Arrow navigation outside a field: the ring moves, Enter edits, the arrows
 * never leave a field being edited, Esc leaves the ring on it and keys after
 * Esc type nothing, a touch clears the ring, and Esc with nothing being
 * edited is the back key. */
static void input_nav_pass(int wide)
{
    const os_view_t fixture = {.on_create = input_test_create};
    os_ui_set_rotation_mode(wide ? 90 : 0);
    settle(80);
    setenv("AETHER_KEYBOARD", "1", 1);
    os_input_set_kb_mode(OS_KB_BOTH);
    /* The preceding contract pass disconnects the accessory. Allow its
     * 500 ms presence poll to notice reattachment before testing the keys;
     * navigation itself retains the 40 ms assertion window below. */
    os_app_open("settings");
    os_view_push(&fixture);
    settle(600);
    lv_obj_t *root = input_test_root;
    sim_key_push(BOARD_KEY_DOWN, 0);
    settle(40);
    step("first arrow rings the first control without editing it",
        lv_obj_has_state(input_test_first, LV_STATE_FOCUS_KEY) &&
            !lv_obj_has_state(input_test_first, LV_STATE_FOCUSED));
    sim_key_push(BOARD_KEY_DOWN, 0);
    settle(40);
    step("down moves the ring to the control below",
        lv_obj_has_state(input_test_last, LV_STATE_FOCUS_KEY) &&
            !lv_obj_has_state(input_test_first, LV_STATE_FOCUS_KEY));
    input_test_shot("nav-ring", wide);
    sim_key_push(BOARD_KEY_UP, 0);
    settle(40);
    step("up moves it back", lv_obj_has_state(input_test_first, LV_STATE_FOCUS_KEY));
    sim_key_push(BOARD_KEY_ENTER, 0);
    settle(40);
    step("Enter on a ringed field edits it and drops the ring",
        lv_obj_has_state(input_test_first, LV_STATE_FOCUSED) &&
            !lv_obj_has_state(input_test_first, LV_STATE_FOCUS_KEY));
    sim_key_push(BOARD_KEY_DOWN, 0);
    sim_key_push(BOARD_KEY_UP, 0);
    sim_key_push(BOARD_KEY_RIGHT, 0);
    settle(40);
    step("arrows never leave a field being edited",
        lv_obj_has_state(input_test_first, LV_STATE_FOCUSED) &&
            !lv_obj_has_state(input_test_last, LV_STATE_FOCUS_KEY));
    sim_key_push(BOARD_KEY_ESC, 0);
    settle(40);
    step("Esc ends editing and leaves the ring on the field",
        !lv_obj_has_state(input_test_first, LV_STATE_FOCUSED) &&
            lv_obj_has_state(input_test_first, LV_STATE_FOCUS_KEY));
    sim_key_push(BOARD_KEY_CHAR, 'Q');
    settle(40);
    step("keys after Esc type nothing", !strcmp(lv_textarea_get_text(input_test_first), "First field"));
    sim_key_push(BOARD_KEY_DOWN, 0);
    settle(40);
    sim_key_push(BOARD_KEY_CHAR, '5');
    settle(40);
    step("typing on a field the arrows reached edits it",
        lv_obj_has_state(input_test_last, LV_STATE_FOCUSED) &&
            !strcmp(lv_textarea_get_text(input_test_last), "1235"));
    sim_key_push(BOARD_KEY_ESC, 0);
    settle(40);
    input_test_tap(input_test_first);
    settle(40);
    step("a touch clears the ring", !lv_obj_has_state(input_test_last, LV_STATE_FOCUS_KEY));
    os_input_hide();
    settle(30);
    sim_key_push(BOARD_KEY_ESC, 0);
    settle(80);
    step("Esc with nothing being edited goes back",
        input_test_root != root || input_test_foreground() != root);
    os_app_home();
    settle(40);
}

static void input_wifi_pass(int wide)
{
    for (int cred = 1; cred <= 2; cred++) {
        os_app_open("settings");
        app_settings_open_wifi_join(cred == 1 ? "Input home Wi-Fi" : "Input enterprise Wi-Fi", cred);
        settle(80);
        input_test_real(cred == 1 ? "wifi-password" : "wifi-enterprise", wide);
    }
    FILE *wifi_feed = fopen("input-wifi-feed.txt", "w");
    step("create isolated Wi-Fi observation", wifi_feed != NULL);
    if (wifi_feed) {
        fputs("W\t02:00:00:00:00:01\t-50\t6\t0\t3\t1\tInput home Wi-Fi\n", wifi_feed);
        fclose(wifi_feed);
        setenv("AETHER_SCAN_FEED", "input-wifi-feed.txt", 1);
        os_radio_set(OS_RADIO_WIFI, true);
        svc_scan_start();
        settle(600);
        svc_scan_poll(lv_tick_get());
        step("fixture network was observed", svc_scan_networks()->n > 0);
        os_app_open("settings");
        const os_view_t wifi_view = {.on_create = settings_wifi_detail};
        os_view_push(&wifi_view);
        settle(100);
        step("open Wi-Fi network information", input_test_click(AETHER_SYM_INFO));
        settle(80);
        input_test_real("wifi-share-password-at-bottom", wide);
        os_app_open("settings");
        setenv("AETHER_SCAN_FEED", "/dev/null", 1);
        remove("input-wifi-feed.txt");
    }
}

static void input_extra_pass(int wide)
{
    os_ui_set_rotation_mode(wide ? 90 : 0);
    os_ui_set_keyboard_landscape(false);
    setenv("AETHER_KEYBOARD", "0", 1);
    os_input_set_kb_mode(OS_KB_BOTH);
    os_app_open("settings");
    app_settings_open_section("Lock screen");
    settle(80);
    input_test_real("settings-pin", wide);
    os_app_open("meshtastic");
    settle(80);
    step("open channel actions", input_test_click("Add"));
    settle(80);
    step("open channel-name editor", input_test_click("Create a channel"));
    settle(80);
    input_test_real("mesh-channel-name", wide);
    step("open channel key choices", input_test_click("Default"));
    settle(80);
    lv_obj_t *manual = input_test_action(lv_layer_top(), lv_layer_top(), "Enter key");
    step("choose manual channel key", manual != NULL);
    if (manual) {
        input_test_tap(manual);
    }
    input_test_real("mesh-channel-key", wide);
    lv_obj_t *key = input_test_field(input_test_foreground(), true);
    if (key) {
        lv_textarea_set_text(key, "");
        input_test_tap(key);
        lv_obj_t *kb = input_test_keyboard(lv_layer_top());
        bool typed = false;
        for (uint32_t i = 0; kb && i < 100; i++) {
            const char *value = lv_buttonmatrix_get_button_text(kb, i);
            if (!value) {
                break;
            }
            if (strcmp(value, "a")) {
                continue;
            }
            lv_buttonmatrix_set_selected_button(kb, i);
            lv_obj_send_event(kb, LV_EVENT_PRESSED, NULL);
            settle(40);
            typed = true;
            break;
        }
        step("channel keys never capitalize the first letter",
            typed && !strcmp(lv_textarea_get_text(key), "a"));
        os_input_hide();
        settle(40);
    }
    os_view_pop();
    settle(80);
    step("open channel-link entry", input_test_click("Use link"));
    settle(80);
    input_test_real("mesh-channel-link", wide);
    os_radio_set(OS_RADIO_MESH, true);
    svc_mesh_start();
    os_app_open("meshtastic");
    settle(80);
    mesh_nodedb_heard(0x55667788, (uint32_t)time(NULL), -70, 5, 1);
    mesh_nodedb_set_user(0x55667788, "Input test peer", "INP", 0);
    settle(400);
    step("open node search", input_test_click("Nodes"));
    settle(80);
    input_test_real("mesh-node-search", wide);
    app_maps_focus(40.4168, -3.7038, NULL);
    os_app_open("maps");
    settle(100);
    int y = lv_display_get_vertical_resolution(NULL) / 2;
    os_ui_sim_touch(100, y, true);
    const uint32_t hold_t0 = lv_tick_get();
    while (lv_tick_elaps(hold_t0) < 600) {
        settle(1);
    }
    os_ui_sim_touch(100, y, false);
    settle(100);
    step("map hold previews the location",
        !strcmp(os_app_current(), "maps") && find_by_text(input_test_foreground(), "Use location"));
    step("confirm waypoint location", input_test_click("Use location"));
    settle(100);
    step("confirmed map position opens waypoint editor",
        !strcmp(os_app_current(), "meshtastic") && find_by_text(input_test_foreground(), "New waypoint"));
    input_test_real("mesh-waypoint-editor", wide);
    os_app_open("settings");
}

static int run_input_extra_test(void)
{
    for (int f = 0; f < 3000 && !os_app_count(); f++) {
        settle(1);
    }
    if (!os_app_count()) {
        return 1;
    }
    harness_unlock();
    s_story_fail = 0;
    os_i18n_set_lang(OS_LANG_EN);
    for (int wide = 0; wide < 2; wide++) {
        input_extra_pass(wide);
    }
    printf("input-extra: %d failures\n", s_story_fail);
    return s_story_fail ? 1 : 0;
}

#include "input_case_tests.inc"

static int run_input_test(void)
{
    for (int f = 0; f < 3000 && !os_app_count(); f++) {
        settle(1);
    }
    if (!os_app_count()) {
        return 1;
    }
    harness_unlock();
    s_story_fail = 0;
    os_i18n_set_lang(OS_LANG_EN);
    os_ui_set_keyboard_landscape(false);
    if (getenv("AETHER_INPUT_CASE_ONLY")) {
        for (int wide = 0; wide < 2; wide++) {
            input_case_pass(wide);
        }
        printf("input case: %d failures\n", s_story_fail);
        return s_story_fail ? 1 : 0;
    }
    for (int wide = 0; wide < 2; wide++) {
        input_contract_pass(wide);
        input_case_pass(wide);
        input_extra_pass(wide);
        const char *sections[] = {"About", "Maps"};
        const char *names[] = {"settings-device", "settings-maps"};
        for (int i = 0; i < 2; i++) {
            os_app_open("settings");
            app_settings_open_section(sections[i]);
            settle(100);
            input_test_real(names[i], wide);
        }
        os_app_open("meshtastic");
        settle(80);
        step("open own-node section", input_test_click("My node"));
        settle(80);
        step("open identity editor", input_test_click("Edit name and status"));
        settle(80);
        input_test_real("mesh-identity", wide);
        setenv("AETHER_KEYBOARD", "1", 1);
        os_input_set_kb_mode(OS_KB_PHYSICAL);
        os_app_open("meshtastic");
        settle(80);
        input_test_click("My node");
        input_test_click("Edit name and status");
        settle(80);
        lv_obj_t *identity_field = input_test_field(input_test_foreground(), false);
        step("identity editor focuses the name with physical-only input",
            identity_field && lv_obj_has_state(identity_field, LV_STATE_FOCUSED) && !input_test_up());
        setenv("AETHER_KEYBOARD", "0", 1);
        os_input_set_kb_mode(OS_KB_BOTH);
        input_wifi_pass(wide);
        const char *apps[] = {"notes", "contacts", "net"};
        for (int i = 0; i < 3; i++) {
            if (i == 2) {
                sim_wifi_join_now("input-test");
                svc_net_poll();
                settle(100);
            }
            os_app_open(apps[i]);
            settle(100);
            step("requested app is active", !strcmp(os_app_current(), apps[i]));
            if (i == 2) {
                step("open ping input", input_test_click("Ping"));
                settle(80);
            }
            input_test_real(apps[i], wide);
            if (i < 2) {
                step("open editor", input_test_click(LV_SYMBOL_PLUS));
                settle(80);
                input_test_real(i ? "contacts-editor" : "notes-editor", wide);
            }
        }
        os_app_open("alarms");
        settle(50);
        step("open alarm editor", input_test_click(LV_SYMBOL_PLUS));
        settle(50);
        step("alarm editor is visible", find_by_text(input_test_foreground(), "Save") != NULL);
        input_test_shot("alarm-after-new", wide);
        step("open alarm label", input_test_click("Label"));
        settle(50);
        input_test_real("alarm-editor", wide);
        os_app_open("calendar");
        settle(50);
        step("open calendar editor", input_test_click(LV_SYMBOL_PLUS "  add event"));
        settle(50);
        input_test_real("calendar-editor", wide);
        mesh_ui_seed();
        os_radio_set(OS_RADIO_MESH, true);
        svc_mesh_start();
        const mesh_conv_t conv = {.channel = 1};
        mesh_msgs_clear();
        mesh_msgs_add_rx(&conv, 0x55667788, 123, (uint32_t)time(NULL), 1, "Input regression conversation");
        mesh_msgs_save();
        os_app_home();
        os_notify_post_ref("meshtastic", OS_NOTE_INFO, "Montaña", "Message", "c1");
        os_notify_activate(0);
        settle(850);
        input_test_real("mesh-conversation", wide);
        setenv("AETHER_KEYBOARD", "1", 1);
        os_input_set_kb_mode(OS_KB_PHYSICAL);
        os_app_home();
        os_notify_post_ref("meshtastic", OS_NOTE_INFO, "Montaña", "Message", "c1");
        os_notify_activate(0);
        settle(850);
        lv_obj_t *compose = input_test_field(input_test_foreground(), true);
        step("physical-only conversation focuses composer",
            compose && lv_obj_has_state(compose, LV_STATE_FOCUSED) && !input_test_up());
        input_test_shot("mesh-conversation-physical", wide);
        os_app_home();
    }
    printf("input: %d failures\n", s_story_fail);
    return s_story_fail ? 1 : 0;
}

/* --smoke includes the shared contract and real forms. Restore settings
 * and environment; the wider screenshot suite seeds only an isolated card. */
static int run_input_smoke_test(void)
{
    harness_unlock();
    int before = s_story_fail;
    os_kb_mode_t mode = os_input_kb_mode();
    int rotation = os_ui_rotation_mode();
    bool landscape = os_ui_keyboard_landscape();
    os_lang_t lang = os_i18n_lang();
    bool wifi = os_radio_on(OS_RADIO_WIFI);
    bool mesh = os_radio_on(OS_RADIO_MESH);
    const char *env = getenv("AETHER_KEYBOARD");
    char *keyboard = env ? strdup(env) : NULL;
    env = getenv("AETHER_SCAN_FEED");
    char *feed = env ? strdup(env) : NULL;
    os_i18n_set_lang(OS_LANG_EN);
    os_ui_set_keyboard_landscape(false);
    for (int wide = 0; wide < 2; wide++) {
        input_contract_pass(wide);
        input_case_pass(wide);
        input_nav_pass(wide);
        input_wifi_pass(wide);
        input_extra_pass(wide);
    }
    os_app_home();
    os_input_set_kb_mode(mode);
    os_ui_set_keyboard_landscape(landscape);
    os_ui_set_rotation_mode(rotation);
    os_i18n_set_lang(lang);
    os_radio_set(OS_RADIO_WIFI, wifi);
    os_radio_set(OS_RADIO_MESH, mesh);
    if (keyboard) {
        setenv("AETHER_KEYBOARD", keyboard, 1);
        free(keyboard);
    } else {
        unsetenv("AETHER_KEYBOARD");
    }
    if (feed) {
        setenv("AETHER_SCAN_FEED", feed, 1);
        free(feed);
    } else {
        unsetenv("AETHER_SCAN_FEED");
    }
    printf("I smoke: input contract and Wi-Fi: %d failure(s)\n", s_story_fail - before);
    return s_story_fail != before;
}
