/* Production widgets and database. Run with an isolated AETHER_SIM_SD: the
 * persistence/navigation cases deliberately replace this fixture's nodes. */
#include "board_sim.h"

static unsigned maps_test_label_count(lv_obj_t *root, const char *text)
{
    if (lv_obj_is_hidden(root)) return 0;
    unsigned n = lv_obj_check_type(root, &lv_label_class) &&
                 !strcmp(lv_label_get_text(root), text);
    for (uint32_t i = 0; i < lv_obj_get_child_count(root); i++)
        n += maps_test_label_count(lv_obj_get_child(root, i), text);
    return n;
}

static lv_obj_t *maps_test_button(const char *text)
{
    return calculator_button(lv_screen_active(), text);
}

static bool maps_test_target(const char *text)
{
    lv_obj_t *button = maps_test_button(text);
    if (!button) return false;
    lv_area_t a; lv_obj_get_coords(button, &a);
    return lv_obj_get_height(button) >= OS_TOUCH_FLOOR && a.x1 >= 0 && a.y1 >= 48 &&
           a.x2 < lv_display_get_horizontal_resolution(NULL) &&
           a.y2 < lv_display_get_vertical_resolution(NULL);
}

static lv_obj_t *maps_test_marker(lv_obj_t *root)
{
    if (lv_obj_get_width(root) == 16 && lv_obj_get_height(root) == 16 &&
        (lv_color_to_u32(lv_obj_get_style_bg_color(root, 0)) & 0xffffff) == 0x1f6feb) return root;
    for (uint32_t i = 0; i < lv_obj_get_child_count(root); i++) {
        lv_obj_t *found = maps_test_marker(lv_obj_get_child(root, i));
        if (found) return found;
    }
    return NULL;
}

static lv_obj_t *maps_test_search(lv_obj_t *root)
{
    if (lv_obj_check_type(root, &lv_textarea_class)) return root;
    for (uint32_t i = 0; i < lv_obj_get_child_count(root); i++) {
        lv_obj_t *found = maps_test_search(lv_obj_get_child(root, i));
        if (found) return found;
    }
    return NULL;
}

static bool maps_test_visible(const char *text)
{
    lv_obj_t *label = find_by_text(lv_screen_active(), text);
    if (!label) return false;
    for (lv_obj_t *o = label; o; o = lv_obj_get_parent(o))
        if (lv_obj_is_hidden(o)) return false;
    return true;
}

static lv_obj_t *maps_test_node_card(lv_obj_t *root, const char *name)
{
    if (lv_obj_check_type(root, &lv_label_class) &&
        !strcmp(lv_label_get_text(root), name)) {
        for (lv_obj_t *o = lv_obj_get_parent(root); o; o = lv_obj_get_parent(o)) {
            if (lv_obj_check_type(o, &lv_textarea_class)) break;
            if (lv_obj_is_clickable(o)) return o;
        }
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(root); i++) {
        lv_obj_t *found = maps_test_node_card(lv_obj_get_child(root, i), name);
        if (found) return found;
    }
    return NULL;
}

static bool maps_test_favorite_touch(lv_obj_t *root)
{
    if (lv_obj_check_type(root, &lv_image_class) &&
        lv_obj_get_width(root) == 28 && lv_obj_get_height(root) == 28) {
        lv_obj_t *button = lv_obj_get_parent(root);
        if (button && lv_obj_check_type(button, &lv_button_class)) {
            lv_area_t a;
            lv_obj_get_coords(button, &a);
            return lv_obj_get_height(button) >= OS_TOUCH_FLOOR && a.y1 >= 48 &&
                   a.y2 < lv_display_get_vertical_resolution(NULL);
        }
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(root); i++)
        if (maps_test_favorite_touch(lv_obj_get_child(root, i))) return true;
    return false;
}

static int run_maps_test(void)
{
    for (int f = 0; f < 3000 && !os_app_count(); f++) settle(1);
    if (!os_app_count() || !board_sd_mounted()) return 1;
    harness_unlock();
    os_lang_t old_lang = os_i18n_lang();
    int old_rotation = os_ui_rotation_mode();
    os_i18n_set_lang(OS_LANG_EN);
    os_radio_set(OS_RADIO_RID, true);
    svc_gnss_set_enabled(true);
    for (int wide = 0; wide < 2; wide++) {
        os_app_home(); os_ui_set_rotation_mode(wide ? 90 : 0); settle(80);
        mesh_nodedb_clear();
        uint32_t now = (uint32_t)time(NULL);
        for (uint32_t i = 1; i <= MESH_NODES_MAX; i++) {
            mesh_node_t *node = mesh_nodedb_heard(i, now, -75, 0, 2);
            if (!node) { step("1024 node slots", false); break; }
            snprintf(node->long_name, sizeof node->long_name, "NODE%03u", (unsigned)i);
            node->has_pos = true; node->lat = 404260000; node->lon = -37000000;
            if (i == MESH_NODES_MAX) {
                node->has_pos = true; node->lat = 404168000; node->lon = -37038000;
                snprintf(node->hw_model, sizeof node->hw_model, "43");
            }
        }
        step("persist 1024 nodes", mesh_nodedb_save());
        os_app_open("meshtastic"); click_text("Nodes"); settle(60);
        lv_obj_t *search = maps_test_search(lv_screen_active());
        if (search) lv_textarea_set_text(search, "NODE1024");
        settle(200);
        step("mesh search indexes entries beyond 255", search && maps_test_visible("NODE1024"));
        lv_obj_t *node_card = maps_test_node_card(lv_screen_active(), "NODE1024");
        if (node_card) lv_obj_send_event(node_card, LV_EVENT_CLICKED, NULL);
        step("list opens positioned node", node_card != NULL);
        settle(40);
        step("node list selection opens detail", os_view_depth() == 2);
        step("hardware ID shows device model", find_by_text(lv_screen_active(), "HELTEC_V3") != NULL);
        step("node detail offers map", find_by_text(lv_screen_active(), "View on map") != NULL);
        lv_obj_t *view_map = find_by_text(lv_screen_active(), "View on map");
        if (view_map) lv_obj_scroll_to_view(view_map, LV_ANIM_OFF);
        step("node map action works", click_text("View on map"));
        settle(120);
        step("node detail focuses map", !strcmp(os_app_current(), "maps") &&
             maps_test_visible("NODE1024") && maps_test_target("View node"));
        os_app_home();
        app_maps_focus(40.4168, -3.7038, NULL); os_app_open("maps"); settle(650);
        step("map loads full database", mesh_nodedb_count() == MESH_NODES_MAX);
        /* Deliberately use an uncached zoom, so reopening Maps must not run
         * the initial cached-zoom heuristic over the saved camera. */
        for (int z = 0; z < 16 && !find_by_text(lv_screen_active(), "z15"); z++) click_text(LV_SYMBOL_PLUS);
        settle(60);
        lv_obj_t *locate = maps_test_button(LV_SYMBOL_GPS);
        lv_area_t controls_before, controls_after;
        if (locate) lv_obj_get_coords(locate, &controls_before);
        int w = lv_display_get_horizontal_resolution(NULL), h = lv_display_get_vertical_resolution(NULL);
        int cx = (wide ? w-106 : w)/2;
        int cy = 48 + (wide ? h-48 : h-154)/2;
        tap(cx, cy, 80);
        step("node 1024 is selectable", find_by_text(lv_screen_active(), "NODE1024") != NULL);
        step("node detail action touch floor", maps_test_target("View node"));
        if (locate) lv_obj_get_coords(locate, &controls_after);
        step("selection never moves locate target", locate && !memcmp(&controls_before, &controls_after, sizeof controls_before));
        lv_obj_t *marker = maps_test_marker(lv_screen_active());
        lv_area_t camera_before = {0}, camera_after = {0};
        if (marker) lv_obj_get_coords(marker, &camera_before);
        lv_obj_t *z = find_by_text(lv_screen_active(), "z15");
        step("user zoom retained", z != NULL);
        step("map opens node detail", click_text("View node") && !strcmp(os_app_current(), "meshtastic") && os_view_depth() == 2);
        settle(100);
        step("correct node after database reload", find_by_text(lv_screen_active(), "!00000400") != NULL);
        step("map detail keeps hardware model", find_by_text(lv_screen_active(), "HELTEC_V3") != NULL);
        step("map detail only offers return", find_by_text(lv_screen_active(), "View on map") == NULL);
        step("favorite heart touch floor", maps_test_favorite_touch(lv_screen_active()));
        step("return action touch floor", maps_test_target("Back to map"));
        os_ui_set_rotation_mode(wide ? 0 : 90); settle(60);
        step("open node detail reflows on rotation", maps_test_favorite_touch(lv_screen_active()) && maps_test_target("Back to map"));
        os_ui_set_rotation_mode(wide ? 90 : 0); settle(60);
        os_view_pop(); settle(150);
        step("shell Back returns to Maps", !strcmp(os_app_current(), "maps") && os_view_depth() == 1);
        step("return keeps zoom and selection", find_by_text(lv_screen_active(), "z15") && find_by_text(lv_screen_active(), "NODE1024"));
        marker = maps_test_marker(lv_screen_active());
        if (marker) lv_obj_get_coords(marker, &camera_after);
        step("return keeps projected camera exactly", marker && !memcmp(&camera_before, &camera_after, sizeof camera_before));
        step("reopen same node", click_text("View node"));
        step("unkeyed node hides direct message action", find_by_text(lv_screen_active(), "Message") == NULL);
        step("explicit return also works", click_text("Back to map") && !strcmp(os_app_current(), "maps"));
        settle(100);

        /* Two co-located nodes: the second must be reachable, not silently
         * shadowed by insertion order. Use a fresh camera and no aircraft feed. */
        os_app_home(); mesh_node_t *node = mesh_nodedb_find(MESH_NODES_MAX - 1);
        if (node) { node->has_pos = true; node->lat = 404168000; node->lon = -37038000; }
        mesh_nodedb_save(); app_maps_focus(40.4168, -3.7038, NULL);
        os_app_open("maps"); settle(650); tap(cx, cy, 60);
        step("overlapping markers offer both identities", find_by_text(lv_screen_active(), "NODE1023 · !000003ff") && find_by_text(lv_screen_active(), "NODE1024 · !00000400"));
        step("second overlapping node can be chosen", click_text("NODE1024 · !00000400"));
        settle(30);
        step("chosen node owns summary", find_by_text(lv_screen_active(), "NODE1024") != NULL);
        lv_obj_t *layers = maps_test_button(LV_SYMBOL_LIST);
        lv_area_t layer_area;
        if (layers) {
            lv_obj_get_coords(layers, &layer_area);
            int x = (layer_area.x1+layer_area.x2)/2, y = (layer_area.y1+layer_area.y2)/2;
            tap(x,y,60); step("layers have visible close action", maps_test_visible("Close layers"));
            lv_obj_t *label = find_by_text(lv_screen_active(), "Mesh nodes");
            lv_obj_t *row = label ? lv_obj_get_parent(lv_obj_get_parent(label)) : NULL;
            lv_obj_t *sw = row ? lv_obj_get_child(row, -1) : NULL;
            bool checked = sw && lv_obj_has_state(sw, LV_STATE_CHECKED);
            if (label) {
                lv_area_t a; lv_obj_get_coords(label, &a);
                tap((a.x1+a.x2)/2, (a.y1+a.y2)/2, 30);
            }
            step("layer text toggles the whole row", sw && checked != lv_obj_has_state(sw, LV_STATE_CHECKED));
            if (label) {
                lv_area_t a; lv_obj_get_coords(label, &a);
                tap((a.x1+a.x2)/2, (a.y1+a.y2)/2, 30);
            }
            tap(x,y,60); step("same layers target closes without toggling", !maps_test_visible("Close layers"));
        } else step("layers control exists", false);
        os_app_home();
        mesh_node_t *old = mesh_nodedb_find(MESH_NODES_MAX - 2);
        if (old) old->last_heard_s = now - MESH_NODE_STALE_S - 1;
        old = mesh_nodedb_find(MESH_NODES_MAX);
        if (old) { old->last_heard_s = now - MESH_NODE_STALE_S - 1; mesh_nodedb_set_favourite(MESH_NODES_MAX, true); }
        mesh_nodedb_save(); os_app_open("maps"); settle(650);
        step("map uses detail's stale-node policy", !mesh_nodedb_find(MESH_NODES_MAX - 2) && mesh_nodedb_find(MESH_NODES_MAX));

        /* Receiver off: a real scrim consumes background input, and a bounded
         * dialog retains 96 px actions even on the 492 px landscape stage. */
        os_app_home(); svc_gnss_set_enabled(false);
        os_app_open("maps"); settle(650);
        step("disabled location offers explanation", click_text(LV_SYMBOL_GPS));
        settle(60);
        step("GNSS dialog actions reachable", maps_test_target("Switch location on") && maps_test_target("Not now"));
        step("GNSS dialog dismisses", click_text("Not now"));
        svc_gnss_set_enabled(true);
        board_sim_gnss_fix(false); settle(650);
        gnss_state_t nofix; svc_gnss_state(&nofix);
        step("receiver without coverage has one notice", !nofix.valid &&
             maps_test_label_count(lv_screen_active(), "Waiting for a fix") == 1);
        click_text(LV_SYMBOL_GPS); settle(60);
        step("locate does not duplicate coverage notice",
             maps_test_label_count(lv_screen_active(), "Waiting for a fix") == 1);
        board_sim_gnss_fix(true); settle(650);
    }
    /* On-demand text is not covered by opening just each app's main screen. */
    const char *view[] = {"View node", "Ver nodo", "Voir le nœud", "Knoten ansehen", "Vedi nodo", "Ver nó"};
    const char *langs[] = {"EN", "ES", "FR", "DE", "IT", "PT"};
    for (int l = 0; l < OS_LANG_COUNT; l++) {
        os_app_home(); os_i18n_set_lang((os_lang_t)l);
        app_maps_focus(40.4168, -3.7038, NULL); os_app_open("maps"); settle(80);
        int w = lv_display_get_horizontal_resolution(NULL), h = lv_display_get_vertical_resolution(NULL);
        tap((w-106)/2, 48+(h-48)/2, 30);
        click_text("NODE1024 · !00000400"); settle(30);
        audit_obj(lv_screen_active(), "maps-detail", langs[l]);
        if (click_text(view[l])) {
            settle(30); audit_obj(lv_screen_active(), "mesh-detail", langs[l]); os_view_pop();
        } else step("localized node detail reachable", false);
    }
    step("on-demand labels resolve glyphs in all six languages", s_audit_bad == 0 && s_theme_bad == 0);
    os_app_home(); os_ui_set_rotation_mode(old_rotation); os_i18n_set_lang(old_lang);
    printf("maps: %s\n", s_story_fail ? "FAILED" : "all checks passed");
    return s_story_fail ? 1 : 0;
}
