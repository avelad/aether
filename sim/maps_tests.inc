/* Production widgets and database. Run with an isolated AETHER_SIM_SD: the
 * persistence/navigation cases deliberately replace this fixture's nodes. */
#include "board_sim.h"
#include "mesh_waypoints.h"
#include <math.h>

static unsigned maps_test_label_count(lv_obj_t *root, const char *text)
{
    if (lv_obj_is_hidden(root)) {
        return 0;
    }
    unsigned n = lv_obj_check_type(root, &lv_label_class) && !strcmp(lv_label_get_text(root), text);
    for (uint32_t i = 0; i < lv_obj_get_child_count(root); i++) {
        n += maps_test_label_count(lv_obj_get_child(root, i), text);
    }
    return n;
}

static lv_obj_t *maps_test_button(const char *text)
{
    return calculator_button(lv_screen_active(), text);
}

static bool maps_test_target(const char *text)
{
    lv_obj_t *button = maps_test_button(text);
    if (!button) {
        return false;
    }
    lv_area_t a;
    lv_obj_get_coords(button, &a);
    return lv_obj_get_height(button) >= OS_TOUCH_FLOOR && a.x1 >= 0 && a.y1 >= 48 &&
           a.x2 < lv_display_get_horizontal_resolution(NULL) &&
           a.y2 < lv_display_get_vertical_resolution(NULL);
}

static bool maps_test_layer_fits(const char *text)
{
    lv_obj_t *label = find_by_text(lv_screen_active(), text);
    lv_obj_t *row = label ? lv_obj_get_parent(lv_obj_get_parent(label)) : NULL;
    if (!row || !lv_obj_is_visible(row)) {
        return false;
    }
    lv_area_t a, panel;
    lv_obj_get_coords(row, &a);
    lv_obj_get_coords(lv_obj_get_parent(row), &panel);
    return lv_obj_get_height(row) >= OS_ROW_MIN && a.x1 >= panel.x1 && a.x2 <= panel.x2 && a.y1 >= panel.y1 &&
           a.y2 <= panel.y2 && a.y2 < lv_display_get_vertical_resolution(NULL);
}

static lv_obj_t *maps_test_marker(lv_obj_t *root)
{
    if (lv_obj_get_width(root) == 16 && lv_obj_get_height(root) == 16 &&
        (lv_color_to_u32(lv_obj_get_style_bg_color(root, 0)) & 0xffffff) == 0x1f6feb) {
        return root;
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(root); i++) {
        lv_obj_t *found = maps_test_marker(lv_obj_get_child(root, i));
        if (found) {
            return found;
        }
    }
    return NULL;
}

static lv_obj_t *maps_test_search(lv_obj_t *root)
{
    if (lv_obj_check_type(root, &lv_textarea_class)) {
        return root;
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(root); i++) {
        lv_obj_t *found = maps_test_search(lv_obj_get_child(root, i));
        if (found) {
            return found;
        }
    }
    return NULL;
}

static bool maps_test_visible(const char *text)
{
    lv_obj_t *label = find_by_text(lv_screen_active(), text);
    if (!label) {
        return false;
    }
    for (lv_obj_t *o = label; o; o = lv_obj_get_parent(o)) {
        if (lv_obj_is_hidden(o)) {
            return false;
        }
    }
    return true;
}

/* The cross of the layers panel, not the one of a node's card. */
static lv_obj_t *maps_test_layers_cross(const char *title)
{
    lv_obj_t *label = maps_test_visible(title) ? find_by_text(lv_screen_active(), title) : NULL;
    lv_obj_t *cross = label ? find_by_text(lv_obj_get_parent(label), AETHER_SYM_CLOSE) : NULL;
    return cross ? lv_obj_get_parent(cross) : NULL;
}
static bool maps_test_layers_close(const char *title)
{
    lv_obj_t *button = maps_test_layers_cross(title);
    if (!button) {
        return false;
    }
    lv_obj_send_event(button, LV_EVENT_CLICKED, NULL);
    return !maps_test_visible(title);
}

static lv_obj_t *maps_test_node_card(lv_obj_t *root, const char *name)
{
    if (lv_obj_check_type(root, &lv_label_class) && !strcmp(lv_label_get_text(root), name)) {
        for (lv_obj_t *o = lv_obj_get_parent(root); o; o = lv_obj_get_parent(o)) {
            if (lv_obj_check_type(o, &lv_textarea_class)) {
                break;
            }
            if (lv_obj_is_clickable(o)) {
                return o;
            }
        }
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(root); i++) {
        lv_obj_t *found = maps_test_node_card(lv_obj_get_child(root, i), name);
        if (found) {
            return found;
        }
    }
    return NULL;
}

static int maps_test_zoom(void)
{
    return app_maps_sim_zoom();
}

static lv_obj_t *maps_test_scale(lv_obj_t *root)
{
    if (lv_obj_is_visible(root) && lv_obj_get_width(root) == 124 &&
        lv_obj_get_height(root) == 2 * aether_font_20.line_height + 15) {
        return root;
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(root); i++) {
        lv_obj_t *found = maps_test_scale(lv_obj_get_child(root, i));
        if (found) {
            return found;
        }
    }
    return NULL;
}

static bool maps_test_scale_placement(void)
{
    lv_obj_t *scale = maps_test_scale(lv_screen_active());
    if (!scale) {
        return false;
    }
    lv_area_t a, b;
    lv_obj_get_coords(scale, &a);
    lv_obj_get_coords(lv_obj_get_parent(scale), &b);
    return b.x2 - a.x2 == 16 && b.y2 - a.y2 == 6 && !lv_obj_is_clickable(scale) &&
           lv_obj_get_style_bg_opa(scale, 0) == LV_OPA_TRANSP;
}

static bool maps_test_no_zoom_badge(void)
{
    char label[8];
    for (int zoom = 0; zoom <= 19; zoom++) {
        snprintf(label, sizeof label, "z%d", zoom);
        if (find_by_text(lv_screen_active(), label)) {
            return false;
        }
    }
    return true;
}

/* Two fingers about (mx, my), from `d0` to `d1` pixels either side, turning
 * from `a0` to `a1` degrees on the way: a real hand never pinches level. */
static void maps_test_pinch_turn(int mx, int my, int d0, int d1, double a0, double a1)
{
    for (int s = 0; s <= 12; s++) {
        const double d = d0 + (d1 - d0) * s / 12.0;
        const double a = (a0 + (a1 - a0) * s / 12.0) * M_PI / 180.0;
        const int dx = (int)lround(d * cos(a)), dy = (int)lround(d * sin(a));
        os_ui_sim_touch2(mx - dx, my - dy, true, mx + dx, my + dy, true);
        settle(20);
    }
    settle(250);
}

static void maps_test_pinch(int mx, int my, int d0, int d1)
{
    maps_test_pinch_turn(mx, my, d0, d1, 0, 0);
}

/* maps_raster.c's simulator seam; the header is the component's own. */
void maps_raster_sim_stall(bool stall);

/* AETHER_MAPS_SHOTS=<dir>: keep frames of the pinch for a person to compare. */
static void maps_test_shot(const char *name)
{
    const char *dir = getenv("AETHER_MAPS_SHOTS");
    if (!dir) {
        return;
    }
    char path[512];
    snprintf(path, sizeof path, "%s/%s.bmp", dir, name);
    os_ui_sim_screenshot(path);
}

static bool maps_test_marker_at(int x, int y)
{
    lv_obj_t *m = maps_test_marker(lv_screen_active());
    if (!m) {
        return false;
    }
    lv_area_t a;
    lv_obj_get_coords(m, &a);
    const int cx = (a.x1 + a.x2 + 1) / 2, cy = (a.y1 + a.y2 + 1) / 2;
    if (abs(cx - x) > 2 || abs(cy - y) > 2) {
        printf("  marker at %d,%d, expected %d,%d\n", cx, cy, x, y);
        return false;
    }
    return true;
}

static bool s_maps_picked, s_maps_pick_accepted;
static double s_maps_pick_lat, s_maps_pick_lon;

static void maps_test_picked(bool accepted, double lat, double lon)
{
    s_maps_picked = true;
    s_maps_pick_accepted = accepted;
    s_maps_pick_lat = lat;
    s_maps_pick_lon = lon;
}

static void maps_test_picker(bool wide, const gnss_state_t *fix)
{
    const int pins_before = mesh_wps_count();
    s_maps_picked = false;
    step("draft location opens a map preview", app_maps_pick_location(fix->lat, fix->lon, maps_test_picked));
    settle(200);
    step("preview keeps the map open and sends nothing",
        !strcmp(os_app_current(), "maps") && maps_test_visible("Use location") && !s_maps_picked &&
            mesh_wps_count() == pins_before);
    step("preview actions meet the touch floor",
        maps_test_target("Cancel") && maps_test_target("Use location"));
    /* Start at an independently supplied GNSS coordinate. Its marker must be
     * under the crosshair before and after zoom, rotation and adjustment. */
    lv_obj_t *marker = maps_test_marker(lv_screen_active());
    lv_area_t initial = {0};
    if (marker) {
        lv_obj_get_coords(marker, &initial);
    }
    const int x = (initial.x1 + initial.x2 + 1) / 2, y = (initial.y1 + initial.y2 + 1) / 2;
    click_text(LV_SYMBOL_PLUS);
    settle(150);
    step("zoom preserves the location under the crosshair", maps_test_marker_at(x, y));
    os_ui_set_rotation_mode(wide ? 0 : 90);
    settle(150);
    step("preview actions reflow when rotated",
        maps_test_target("Cancel") && maps_test_target("Use location"));
    os_ui_set_rotation_mode(wide ? 90 : 0);
    settle(150);
    maps_test_shot(wide ? "waypoint-preview-wide" : "waypoint-preview-tall");
    step("confirming returns the original coordinate", click_text("Use location"));
    settle(50);
    step("zoom and rotation preserve the chosen geographic point",
        s_maps_picked && s_maps_pick_accepted && fabs(s_maps_pick_lat - fix->lat) < 1e-7 &&
            fabs(s_maps_pick_lon - fix->lon) < 1e-7);

    app_maps_focus(fix->lat, fix->lon, NULL);
    os_app_open("maps");
    settle(100);
    for (int i = 0; i < 20 && maps_test_zoom() > 14; i++) {
        click_text(LV_SYMBOL_MINUS);
    }
    for (int i = 0; i < 20 && maps_test_zoom() < 14; i++) {
        click_text(LV_SYMBOL_PLUS);
    }
    s_maps_picked = false;
    app_maps_pick_location(fix->lat, fix->lon, maps_test_picked);
    settle(150);
    marker = maps_test_marker(lv_screen_active());
    if (marker) {
        lv_obj_get_coords(marker, &initial);
    }
    const int dx = (initial.x1 + initial.x2 + 1) / 2, dy = (initial.y1 + initial.y2 + 1) / 2;
    os_ui_sim_touch(dx, dy, true);
    settle(30);
    for (int i = 1; i <= 8; i++) {
        os_ui_sim_touch(dx + i * 8, dy, true);
        settle(20);
    }
    os_ui_sim_touch(dx + 64, dy, false);
    settle(100);
    click_text("Use location");
    settle(50);
    /* Web Mercator's longitude is linear: z14 has 256*16384 pixels per
     * 360 degrees. This expectation does not read the production camera. */
    const double expected_lon = fix->lon - 64.0 * 360.0 / (256.0 * 16384.0);
    step("dragging adjusts the selected point by the geographic distance",
        s_maps_picked && fabs(s_maps_pick_lat - fix->lat) < 1e-7 &&
            fabs(s_maps_pick_lon - expected_lon) < 1e-7);
    s_maps_picked = false;
    app_maps_pick_location(fix->lat, fix->lon, maps_test_picked);
    settle(100);
    step("cancel is reachable", click_text("Cancel"));
    settle(30);
    step("cancel returns without publishing",
        s_maps_picked && !s_maps_pick_accepted && mesh_wps_count() == pins_before);
    s_maps_picked = false;
    app_maps_pick_location(fix->lat, fix->lon, maps_test_picked);
    settle(100);
    os_view_pop();
    settle(50);
    step("system Back also cancels the picker", s_maps_picked && !s_maps_pick_accepted);
}

static int run_maps_test(void)
{
    for (int f = 0; f < 3000 && !os_app_count(); f++) {
        settle(1);
    }
    if (!os_app_count() || !board_sd_mounted()) {
        return 1;
    }
    harness_unlock();
    os_lang_t old_lang = os_i18n_lang();
    int old_rotation = os_ui_rotation_mode();
    os_i18n_set_lang(OS_LANG_EN);
    os_radio_set(OS_RADIO_RID, true);
    svc_gnss_set_enabled(true);
    if (getenv("AETHER_MAPS_HELP_ONLY")) {
        board_sim_gnss_fix(true);
        settle(100);
        const gnss_state_t fix = {.lat = 40.41872, .lon = -3.69280};
        app_maps_focus(fix.lat, fix.lon, NULL);
        os_app_open("maps");
        settle(200);
        const char *hint = "Press and hold a point on the map";
        step("first-use help is visible over available map tiles", maps_test_visible(hint));
        lv_obj_t *label = find_by_text(lv_screen_active(), hint);
        lv_obj_t *copy = label ? lv_obj_get_parent(label) : NULL;
        lv_obj_t *help = copy ? lv_obj_get_parent(copy) : NULL;
        step("the help and its inner container pass through touches",
            help && copy && !lv_obj_is_clickable(help) && !lv_obj_is_clickable(copy));
        maps_test_shot("waypoint-help");
        step("open a sheet over the help", click_text(LV_SYMBOL_LIST));
        settle(30);
        uint32_t t0 = lv_tick_get();
        while (lv_tick_elaps(t0) < 8500) {
            settle(1);
        }
        step("help is hidden while the sheet is open", !maps_test_visible(hint));
        step("close the covering sheet", click_text(AETHER_SYM_CLOSE));
        settle(30);
        step("covered time does not consume the eight-second help", maps_test_visible(hint));
        t0 = lv_tick_get();
        while (lv_tick_elaps(t0) < 8500) {
            settle(1);
        }
        step("help expires after eight visible seconds", !maps_test_visible(hint));
        os_app_reload();
        settle(150);
        step("help remains available until a creation succeeds", maps_test_visible(hint));
        const int x = lv_display_get_horizontal_resolution(NULL) / 2;
        const int y = lv_display_get_vertical_resolution(NULL) / 2;
        os_ui_sim_touch(x, y, true);
        settle(10);
        for (int i = 1; i <= 6; i++) {
            os_ui_sim_touch(x + i * 8, y, true);
            settle(5);
        }
        os_ui_sim_touch(x + 48, y, false);
        settle(30);
        step("panning dismisses visible introductory help", !maps_test_visible(hint));
        app_maps_focus(fix.lat, fix.lon, NULL);
        settle(150);
        step("returning to cached tiles does not revive dismissed help", !maps_test_visible(hint));
        maps_test_shot("waypoint-help-after-pan");

        const bool tiles_enabled = svc_tiles_enabled();
        svc_tiles_set_enabled(false);
        app_maps_focus(0, 0, NULL);
        os_app_reload();
        settle(150);
        step("missing map tiles keep introductory help pending", !maps_test_visible(hint));
        os_ui_sim_touch(x, y, true);
        settle(10);
        for (int i = 1; i <= 6; i++) {
            os_ui_sim_touch(x + i * 8, y, true);
            settle(5);
        }
        os_ui_sim_touch(x + 48, y, false);
        settle(30);
        app_maps_focus(fix.lat, fix.lon, NULL);
        settle(150);
        step("help pending at startup cannot appear after the first pan", !maps_test_visible(hint));
        svc_tiles_set_enabled(tiles_enabled);

        os_app_reload();
        settle(150);
        step("a new map visit can offer unfinished help", maps_test_visible(hint));
        click_text(LV_SYMBOL_PLUS);
        click_text(LV_SYMBOL_MINUS);
        settle(150);
        step("zoom controls dismiss introductory help for the visit", !maps_test_visible(hint));

        os_app_reload();
        settle(150);
        maps_test_pinch(x, y, 60, 90);
        os_ui_sim_touch2(x - 90, y, false, x + 90, y, false);
        settle(30);
        app_maps_focus(fix.lat, fix.lon, NULL);
        settle(150);
        step("pinch navigation dismisses introductory help for the visit", !maps_test_visible(hint));
        app_maps_waypoint_created();
        nvs_handle_t nvs;
        int32_t done = 0;
        bool persisted = nvs_open("maps", NVS_READONLY, &nvs) == ESP_OK;
        if (persisted) {
            persisted = nvs_get_i32(nvs, "wp_help_done", &done) == ESP_OK;
            nvs_close(nvs);
        }
        step("successful creation persists help completion", persisted && done == 1);
        os_app_reload();
        settle(150);
        step("completed help stays hidden on reopening", !maps_test_visible(hint));
        s_maps_picked = false;
        app_maps_pick_location(fix.lat, fix.lon, maps_test_picked);
        svc_gnss_set_enabled(false);
        t0 = lv_tick_get();
        while (lv_tick_elaps(t0) < 1200) {
            settle(1);
        }
        step("location explanation opens over the picker", click_text("No location"));
        settle(20);
        os_view_pop();
        settle(20);
        step("Back closes the explanation before cancelling the picker",
            maps_test_visible("Use location") && !maps_test_visible("Switch location on") && !s_maps_picked);
        os_view_pop();
        settle(20);
        step("the following Back cancels the picker", s_maps_picked && !s_maps_pick_accepted);
        os_app_home();
        os_ui_set_rotation_mode(old_rotation);
        os_i18n_set_lang(old_lang);
        printf("maps help: %s\n", s_story_fail ? "FAILED" : "all checks passed");
        return s_story_fail ? 1 : 0;
    }
    for (int wide = 0; wide < 2; wide++) {
        os_app_home();
        os_ui_set_rotation_mode(wide ? 90 : 0);
        settle(80);
        mesh_nodedb_clear();
        uint32_t now = (uint32_t)time(NULL);
        for (uint32_t i = 1; i <= MESH_NODES_MAX; i++) {
            mesh_node_t *node = mesh_nodedb_heard(i, now, -75, 0, 2);
            if (!node) {
                step("2048 node slots", false);
                break;
            }
            snprintf(node->long_name, sizeof node->long_name, "NODE%03u", (unsigned)i);
            node->has_pos = true;
            node->lat = 404260000;
            node->lon = -37000000;
            if (i == MESH_NODES_MAX) {
                node->has_pos = true;
                node->lat = 404168000;
                node->lon = -37038000;
                snprintf(node->hw_model, sizeof node->hw_model, "43");
            }
        }
        step("persist 2048 nodes", mesh_nodedb_save());
        os_app_open("meshtastic");
        click_text("Nodes");
        settle(60);
        lv_obj_t *search = maps_test_search(lv_screen_active());
        if (search) {
            lv_textarea_set_text(search, "NODE2048");
        }
        settle(200);
        step("mesh search indexes entries beyond 255", search && maps_test_visible("NODE2048"));
        lv_obj_t *node_card = maps_test_node_card(lv_screen_active(), "NODE2048");
        if (node_card) {
            lv_obj_send_event(node_card, LV_EVENT_CLICKED, NULL);
        }
        step("list opens positioned node", node_card != NULL);
        settle(40);
        step("node list selection opens detail", os_view_depth() == 2);
        step("hardware ID shows device model", find_by_text(lv_screen_active(), "HELTEC_V3") != NULL);
        step("node detail offers map", find_by_text(lv_screen_active(), "View on map") != NULL);
        lv_obj_t *view_map = find_by_text(lv_screen_active(), "View on map");
        if (view_map) {
            lv_obj_scroll_to_view(view_map, LV_ANIM_OFF);
        }
        step("node map action works", click_text("View on map"));
        settle(120);
        step("node detail focuses map", !strcmp(os_app_current(), "maps") && maps_test_visible("NODE2048") &&
                                            maps_test_target("View node"));
        os_app_home();
        app_maps_focus(40.4168, -3.7038, NULL);
        os_app_open("maps");
        settle(650);
        step("map loads full database", mesh_nodedb_count() == MESH_NODES_MAX);
        step("map omits the zoom-number badge", maps_test_no_zoom_badge());
        step("distance scale is unframed at the bottom right", maps_test_scale_placement());
        /* Deliberately use an uncached zoom, so reopening Maps must not run
         * the initial cached-zoom heuristic over the saved camera. */
        for (int z = 0; z < 16 && maps_test_zoom() != 15; z++) {
            click_text(LV_SYMBOL_PLUS);
        }
        settle(60);
        lv_obj_t *locate = maps_test_button(LV_SYMBOL_GPS);
        lv_area_t controls_before, controls_after;
        if (locate) {
            lv_obj_get_coords(locate, &controls_before);
        }
        int w = lv_display_get_horizontal_resolution(NULL), h = lv_display_get_vertical_resolution(NULL);
        int cx = (wide ? w - 106 : w) / 2;
        int cy = 48 + (wide ? h - 48 : h - 154) / 2;
        tap(cx, cy, 80);
        step("node 2048 is selectable", find_by_text(lv_screen_active(), "NODE2048") != NULL);
        step("node detail action touch floor", maps_test_target("View node"));
        if (locate) {
            lv_obj_get_coords(locate, &controls_after);
        }
        step("selection never moves locate target",
            locate && !memcmp(&controls_before, &controls_after, sizeof controls_before));
        lv_obj_t *marker = maps_test_marker(lv_screen_active());
        lv_area_t camera_before = {0}, camera_after = {0};
        if (marker) {
            lv_obj_get_coords(marker, &camera_before);
        }
        int z = maps_test_zoom();
        step("user zoom retained", z == 15);
        step("map opens node detail",
            click_text("View node") && !strcmp(os_app_current(), "meshtastic") && os_view_depth() == 2);
        settle(100);
        step("correct node after database reload", find_by_text(lv_screen_active(), "!00000800") != NULL);
        step("map detail keeps hardware model", find_by_text(lv_screen_active(), "HELTEC_V3") != NULL);
        step("map detail only offers return", find_by_text(lv_screen_active(), "View on map") == NULL);
        step("favourite action touch floor", maps_test_target("Favourite"));
        step("return action touch floor", maps_test_target("Back to map"));
        os_ui_set_rotation_mode(wide ? 0 : 90);
        settle(60);
        step("open node detail reflows on rotation",
            maps_test_target("Favourite") && maps_test_target("Back to map"));
        os_ui_set_rotation_mode(wide ? 90 : 0);
        settle(60);
        os_view_pop();
        settle(150);
        step("shell Back returns to Maps", !strcmp(os_app_current(), "maps") && os_view_depth() == 1);
        step("return keeps zoom and selection",
            maps_test_zoom() == 15 && find_by_text(lv_screen_active(), "NODE2048"));
        marker = maps_test_marker(lv_screen_active());
        if (marker) {
            lv_obj_get_coords(marker, &camera_after);
        }
        step("return keeps projected camera exactly",
            marker && !memcmp(&camera_before, &camera_after, sizeof camera_before));
        step("reopen same node", click_text("View node"));
        step("unkeyed node hides direct message action", find_by_text(lv_screen_active(), "Message") == NULL);
        step("explicit return also works", click_text("Back to map") && !strcmp(os_app_current(), "maps"));
        settle(100);

        /* Two co-located nodes: the second must be reachable, not silently
         * shadowed by insertion order. Use a fresh camera and no aircraft feed. */
        os_app_home();
        mesh_node_t *node = mesh_nodedb_find(MESH_NODES_MAX - 1);
        if (node) {
            node->has_pos = true;
            node->lat = 404168000;
            node->lon = -37038000;
        }
        mesh_nodedb_save();
        app_maps_focus(40.4168, -3.7038, NULL);
        os_app_open("maps");
        settle(650);
        tap(cx, cy, 60);
        step("overlapping markers offer both identities",
            find_by_text(lv_screen_active(), "NODE2047 · !000007ff") &&
                find_by_text(lv_screen_active(), "NODE2048 · !00000800"));
        step("second overlapping node can be chosen", click_text("NODE2048 · !00000800"));
        settle(30);
        step("chosen node owns summary", find_by_text(lv_screen_active(), "NODE2048") != NULL);
        lv_obj_t *layers = maps_test_button(LV_SYMBOL_LIST);
        lv_area_t layer_area;
        if (layers) {
            lv_obj_get_coords(layers, &layer_area);
            int x = (layer_area.x1 + layer_area.x2) / 2, y = (layer_area.y1 + layer_area.y2) / 2;
            tap(x, y, 60);
            step("layers have a title and visible close icon", maps_test_layers_cross("Layers") != NULL);
            step("layers omit the explanatory footer",
                !maps_test_visible("Layers only change what is shown."));
            lv_area_t cross = {0};
            if (maps_test_layers_cross("Layers")) {
                lv_obj_get_click_area(maps_test_layers_cross("Layers"), &cross);
            }
            step("layers close target meets the touch floor",
                lv_area_get_width(&cross) >= OS_TOUCH_FLOOR && lv_area_get_height(&cross) >= OS_TOUCH_FLOOR);
            step("all layer rows fit without scrolling", maps_test_layer_fits("Air traffic") &&
                                                             maps_test_layer_fits("Mesh nodes") &&
                                                             maps_test_layer_fits("Waypoints"));
            maps_test_shot(wide ? "layers-landscape" : "layers-portrait");
            lv_obj_t *label = find_by_text(lv_screen_active(), "Mesh nodes");
            lv_obj_t *row = label ? lv_obj_get_parent(lv_obj_get_parent(label)) : NULL;
            lv_obj_t *sw = row ? lv_obj_get_child(row, -1) : NULL;
            bool checked = sw && lv_obj_has_state(sw, LV_STATE_CHECKED);
            if (label) {
                lv_area_t a;
                lv_obj_get_coords(label, &a);
                tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2, 30);
            }
            step("layer text toggles the whole row", sw && checked != lv_obj_has_state(sw, LV_STATE_CHECKED));
            if (label) {
                lv_area_t a;
                lv_obj_get_coords(label, &a);
                tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2, 30);
            }
            tap(x, y, 60);
            step("same layers target closes without toggling", !maps_test_visible("Layers"));
            tap(x, y, 60);
            step("close icon dismisses layers", maps_test_layers_close("Layers"));
        } else {
            step("layers control exists", false);
        }
        os_app_home();
        mesh_node_t *old = mesh_nodedb_find(MESH_NODES_MAX - 2);
        if (old) {
            old->last_heard_s = now - MESH_NODE_STALE_S - 1;
        }
        old = mesh_nodedb_find(MESH_NODES_MAX);
        if (old) {
            old->last_heard_s = now - MESH_NODE_STALE_S - 1;
            mesh_nodedb_set_favourite(MESH_NODES_MAX, true);
        }
        mesh_nodedb_save();
        os_app_open("maps");
        settle(650);
        step("map uses detail's stale-node policy",
            !mesh_nodedb_find(MESH_NODES_MAX - 2) && mesh_nodedb_find(MESH_NODES_MAX));

        /* Receiver off: a real scrim consumes background input, and a bounded
         * dialog retains 96 px actions even on the 492 px landscape stage. */
        os_app_home();
        svc_gnss_set_enabled(false);
        os_app_open("maps");
        settle(650);
        step("disabled location offers explanation", click_text(LV_SYMBOL_GPS));
        settle(60);
        step("GNSS dialog actions reachable",
            maps_test_target("Switch location on") && maps_test_target("Not now"));
        step("GNSS dialog dismisses", click_text("Not now"));
        svc_gnss_set_enabled(true);
        board_sim_gnss_fix(false);
        settle(650);
        gnss_state_t nofix;
        svc_gnss_state(&nofix);
        step("receiver without coverage has one notice",
            !nofix.valid && maps_test_label_count(lv_screen_active(), "Waiting for a fix") == 1);
        click_text(LV_SYMBOL_GPS);
        settle(60);
        step("locate does not duplicate coverage notice",
            maps_test_label_count(lv_screen_active(), "Waiting for a fix") == 1);
        board_sim_gnss_fix(true);
        settle(650);

        /* PINCH TO ZOOM. Centred on the fix, so the own-position marker marks
         * the map's centre, and pinched off-centre: one level in must double
         * the marker's distance from the fingers' midpoint, which is what
         * keeps the place under the fingers still. */
        gnss_state_t fix;
        svc_gnss_state(&fix);
        os_app_home();
        app_maps_focus(fix.lat, fix.lon, NULL);
        os_app_open("maps");
        settle(650);
        for (int z = 0; z < 20 && maps_test_zoom() > 14; z++) {
            click_text(LV_SYMBOL_MINUS);
        }
        for (int z = 0; z < 20 && maps_test_zoom() < 14; z++) {
            click_text(LV_SYMBOL_PLUS);
        }
        settle(60);
        lv_obj_t *own = maps_test_marker(lv_screen_active());
        lv_area_t oa = {0};
        if (own) {
            lv_obj_get_coords(own, &oa);
        }
        const int ox = (oa.x1 + oa.x2 + 1) / 2, oy = (oa.y1 + oa.y2 + 1) / 2;
        const int px = ox + 60, py = oy + 40;
        step("pinch fixture at z14", own && maps_test_zoom() == 14);
        maps_test_shot("pinch-z14-1x");
        maps_test_pinch(px, py, 60, 120);
        step("pinch doubles the visual scale", fabs(app_maps_sim_world() / ldexp(256.0, 14) - 2) < 0.001);
        step("pinch out keeps the place under the fingers",
            maps_test_marker_at(px + (ox - px) * 2, py + (oy - py) * 2));
        /* The pointer finger lifts first: the other one must not take over
         * the pointer and drag the map. */
        os_ui_sim_touch2(px - 120, py, false, px + 120, py, true);
        settle(12);
        os_ui_sim_touch2(px - 130, py, false, px + 30, py + 90, true);
        settle(24);
        os_ui_sim_touch2(px - 130, py, false, px + 30, py + 90, false);
        settle(30);
        step("remaining finger does not pan", maps_test_marker_at(px + (ox - px) * 2, py + (oy - py) * 2));
        step("pinch does not open a card", !maps_test_visible("View node"));
        maps_test_pinch(px, py, 120, 60);
        step("pinch in zooms one level out", maps_test_zoom() == 14);
        os_ui_sim_touch2(px - 60, py, false, px + 60, py, false);
        settle(30);
        step("pinch in returns the place", maps_test_marker_at(ox, oy));
        step("scale stays in the corner through pinch zoom", maps_test_scale_placement());
        /* A pinch that turns 30 degrees as it opens. LVGL's rotation
         * recogniser would claim this one first (it did, on hardware). */
        maps_test_pinch_turn(px, py, 60, 120, 0, 30);
        os_ui_sim_touch2(px - 120, py, false, px + 120, py, false);
        settle(30);
        step("a turning pinch still zooms", fabs(app_maps_sim_world() / ldexp(256.0, 14) - 2) < 0.001);
        maps_test_pinch_turn(px, py, 120, 60, 30, 0);
        os_ui_sim_touch2(px - 60, py, false, px + 60, py, false);
        settle(30);
        step("...and back", maps_test_zoom() == 14 && maps_test_marker_at(ox, oy));
        /* A contact that leaps -- the controller swapping which finger is
         * which -- restarts the pinch instead of carrying the map away. */
        os_ui_sim_touch2(px - 60, py, true, px + 60, py, true);
        settle(12);
        os_ui_sim_touch2(px - 60, py, true, px + 60, py, true);
        settle(12);
        os_ui_sim_touch2(px - 60, py, true, px + 60, py + 400, true);
        settle(12);
        os_ui_sim_touch2(px - 60, py, false, px + 60, py + 400, false);
        settle(30);
        step("a leaping contact does not pan the pinch",
            maps_test_zoom() == 14 && maps_test_marker_at(ox, oy));
        /* And one finger whose reported point leaps does not pan either. */
        os_ui_sim_touch(px, py, true);
        settle(12);
        os_ui_sim_touch(px + 2, py, true);
        settle(12);
        os_ui_sim_touch(px + 2, py + 450, true);
        settle(12);
        os_ui_sim_touch(px, py + 450, true);
        settle(12);   /* and the pan goes on */
        os_ui_sim_touch(px, py + 450, false);
        settle(30);
        step("a leaping pointer does not pan", maps_test_marker_at(ox, oy));
        /* Reopened, the cache is empty: the next level can only be there
         * because the partial pinch read it ahead. */
        os_app_home();
        app_maps_focus(fix.lat, fix.lon, NULL);
        os_app_open("maps");
        settle(650);
        for (int z = 0; z < 20 && maps_test_zoom() > 14; z++) {
            click_text(LV_SYMBOL_MINUS);
        }
        for (int z = 0; z < 20 && maps_test_zoom() < 14; z++) {
            click_text(LV_SYMBOL_PLUS);
        }
        settle(60);
        step("reopened at z14 with nothing of z15",
            maps_test_zoom() == 14 && app_maps_sim_cached(15) == 0 && maps_test_marker_at(ox, oy));
        maps_test_pinch(px, py, 60, 90);
        step("partial pinch keeps an intermediate scale",
            fabs(app_maps_sim_world() / ldexp(256.0, 14) - 1.5) < 0.001);
        step("partial pinch anchors the image",
            maps_test_marker_at(px + (ox - px) * 3 / 2, py + (oy - py) * 3 / 2));
        maps_test_shot("pinch-z14-1.5x");
        step("a view near the next level reads that level ahead", app_maps_sim_cached(15) > 0);
        os_ui_sim_touch2(px - 90, py, false, px + 90, py, false);
        settle(50);
        maps_test_pinch(px, py, 90, 60);
        os_ui_sim_touch2(px - 60, py, false, px + 60, py, false);
        settle(250);
        step("fractional pinch reverses without drift", maps_test_marker_at(ox, oy));
        /* Small wobble of two resting fingers is not a pinch. */
        maps_test_pinch(px, py, 80, 81);
        os_ui_sim_touch2(px - 81, py, false, px + 81, py, false);
        settle(30);
        step("two resting fingers do not zoom or pan", maps_test_zoom() == 14 && maps_test_marker_at(ox, oy));
        /* 1.75x is past the level threshold (448 px > 424): the pinch moves
         * to z15 tiles at 224 px without leaving the fingers' scale. */
        maps_test_pinch(px, py, 60, 105);
        step("pinch changes tile level mid-gesture",
            maps_test_zoom() == 15 && fabs(app_maps_sim_world() / ldexp(256.0, 14) - 1.75) < 0.001);
        maps_test_shot("pinch-z15-1.75x");
        step("level change keeps the place under the fingers",
            maps_test_marker_at(px + (ox - px) * 7 / 4, py + (oy - py) * 7 / 4));
        os_ui_sim_touch2(px - 105, py, false, px + 105, py, false);
        settle(50);
        maps_test_pinch(px, py, 105, 60);
        os_ui_sim_touch2(px - 60, py, false, px + 60, py, false);
        settle(250);
        step("level change reverses without drift", maps_test_zoom() == 14 && maps_test_marker_at(ox, oy));
        /* From z14.58, + goes to the next whole level (z15 at 1:1), not z16. */
        maps_test_pinch(px, py, 60, 90);
        os_ui_sim_touch2(px - 90, py, false, px + 90, py, false);
        settle(50);
        click_text(LV_SYMBOL_PLUS);
        settle(30);
        step("plus after a partial pinch reaches the next whole level",
            maps_test_zoom() == 15 && fabs(app_maps_sim_world() / ldexp(256.0, 14) - 2) < 0.001);
        click_text(LV_SYMBOL_MINUS);
        settle(30);
        step("minus returns to 1:1 tiles",
            maps_test_zoom() == 14 && fabs(app_maps_sim_world() / ldexp(256.0, 14) - 1) < 0.001);
        /* A worker that never finishes (a PPA job that does not complete)
         * must not freeze the map: after a second the tile widgets draw it. */
        {
            lv_obj_t *m = maps_test_marker(lv_screen_active());
            lv_area_t ma;
            lv_obj_get_coords(m, &ma);
            const int mx0 = (ma.x1 + ma.x2 + 1) / 2, my0 = (ma.y1 + ma.y2 + 1) / 2;
            maps_raster_sim_stall(true);
            maps_test_pinch(px, py, 60, 90);
            for (int i = 0; i < 2000 && !app_maps_sim_raster_off(); i++) {
                settle(1);
            }
            step("a stalled compositor falls back to tile widgets",
                app_maps_sim_raster_off() && fabs(app_maps_sim_world() / ldexp(256.0, 14) - 1.5) < 0.001 &&
                    maps_test_marker_at(px + (mx0 - px) * 3 / 2, py + (my0 - py) * 3 / 2));
            maps_test_shot("pinch-fallback-1.5x");
            maps_raster_sim_stall(false);
            for (int i = 0; i < 2000 && app_maps_sim_raster_off(); i++) {
                settle(1);
            }
            step("the compositor resumes once its worker finishes", !app_maps_sim_raster_off());
            os_ui_sim_touch2(px - 90, py, false, px + 90, py, false);
            settle(50);
        }
        /* Later cases drive the pointer with os_ui_sim_touch() again. */
        os_ui_sim_touch(ox, oy, false);
        settle(12);
        maps_test_picker(wide, &fix);
    }
    /* On-demand text is not covered by opening just each app's main screen. */
    const char *view[] = {"View node", "Ver nodo", "Voir le nœud", "Knoten ansehen", "Vedi nodo", "Ver nó"};
    const char *layers_title[] = {"Layers", "Capas", "Calques", "Ebenen", "Livelli", "Camadas"};
    const char *langs[] = {"EN", "ES", "FR", "DE", "IT", "PT"};
    for (int l = 0; l < OS_LANG_COUNT; l++) {
        os_app_home();
        os_i18n_set_lang((os_lang_t)l);
        app_maps_focus(40.4168, -3.7038, NULL);
        os_app_open("maps");
        settle(80);
        const int hold_x = 100, hold_y = lv_display_get_vertical_resolution(NULL) / 2;
        os_ui_sim_touch(hold_x, hold_y, true);
        const uint32_t hold_t0 = lv_tick_get();
        while (lv_tick_elaps(hold_t0) < 600) {
            settle(1);
        }
        os_ui_sim_touch(hold_x, hold_y, false);
        settle(50);
        const char *use[] = {"Use location", "Usar ubicación", "Utiliser la position", "Position verwenden",
            "Usa posizione", "Usar localização"};
        step("localized waypoint picker is reachable by holding the map", maps_test_visible(use[l]));
        audit_obj(lv_screen_active(), "maps-waypoint-picker", langs[l]);
        char picker_shot[48];
        snprintf(picker_shot, sizeof picker_shot, "waypoint-picker-%s", langs[l]);
        maps_test_shot(picker_shot);
        os_view_pop();
        settle(50);
        if (click_text(LV_SYMBOL_LIST)) {
            settle(30);
            audit_obj(lv_screen_active(), "maps-layers", langs[l]);
            char shot[48];
            snprintf(shot, sizeof shot, "layers-%s", langs[l]);
            maps_test_shot(shot);
            step("localized layers close icon works", maps_test_layers_close(layers_title[l]));
        } else {
            step("localized layers reachable", false);
        }
        int w = lv_display_get_horizontal_resolution(NULL), h = lv_display_get_vertical_resolution(NULL);
        tap((w - 106) / 2, 48 + (h - 48) / 2, 30);
        click_text("NODE2048 · !00000800");
        settle(30);
        audit_obj(lv_screen_active(), "maps-detail", langs[l]);
        if (click_text(view[l])) {
            settle(30);
            audit_obj(lv_screen_active(), "mesh-detail", langs[l]);
            os_view_pop();
        } else {
            step("localized node detail reachable", false);
        }
    }
    step("on-demand labels resolve glyphs in all six languages", s_audit_bad == 0 && s_theme_bad == 0);
    os_app_home();
    os_ui_set_rotation_mode(old_rotation);
    os_i18n_set_lang(old_lang);
    printf("maps: %s\n", s_story_fail ? "FAILED" : "all checks passed");
    return s_story_fail ? 1 : 0;
}
