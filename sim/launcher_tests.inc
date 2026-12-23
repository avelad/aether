/* Home geometry and real pointer interactions, using the production launcher. */
#include "os_modal.h"
static lv_obj_t *launcher_test_label(lv_obj_t *obj, const char *name)
{
    if (lv_obj_check_type(obj, &lv_label_class)) {
        const char *shown = lv_label_get_text(obj), *expected = name;
        while (*shown) {
            if (*shown == '\n') {
                ++shown;
                continue;
            }
            if (*shown != *expected) {
                break;
            }
            ++shown;
            ++expected;
        }
        if (!*shown && !*expected) {
            return obj;
        }
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(obj); ++i) {
        lv_obj_t *found = launcher_test_label(lv_obj_get_child(obj, i), name);
        if (found) {
            return found;
        }
    }
    return NULL;
}

static lv_obj_t *launcher_test_tile(const char *id)
{
    const os_app_t *app = os_app_find(id);
    lv_obj_t *label = app ? launcher_test_label(lv_screen_active(), os_app_name(app)) : NULL;
    return label ? lv_obj_get_parent(label) : NULL;
}

static lv_obj_t *launcher_test_pager(void)
{
    lv_obj_t *tile = launcher_test_tile("maps");
    return tile ? lv_obj_get_parent(lv_obj_get_parent(tile)) : NULL;
}

static bool launcher_test_geometry(int rotation)
{
    lv_obj_t *pager = launcher_test_pager();
    if (!pager) {
        return false;
    }
    bool ok = true;
    int seen = 0, expected = 0;
    for (int i = 0; i < os_app_count(); ++i) {
        const os_app_t *a = os_app_at(i);
        /* Custom hardware gates also decide which apps belong on Home. */
        if (strcmp(a->id, "launcher") && os_app_hardware_present(a)) {
            ++expected;
        }
    }
    for (uint32_t p = 0; p < lv_obj_get_child_count(pager); ++p) {
        lv_obj_t *page = lv_obj_get_child(pager, p);
        lv_area_t pa;
        lv_obj_get_content_coords(page, &pa);
        ok &= !lv_obj_is_scrollable(page);
        int first_y = -1, columns = 0, row_y = -1, rows = 0;
        for (uint32_t i = 0; i < lv_obj_get_child_count(page); ++i) {
            lv_obj_t *cell = lv_obj_get_child(page, i);
            const char *id = lv_obj_get_user_data(cell);
            const os_app_t *a = id ? os_app_find(id) : NULL;
            if (!a || lv_obj_get_child_count(cell) != 2) {
                ok = false;
                continue;
            }
            ++seen;
            lv_obj_t *icon = lv_obj_get_child(cell, 0), *label = lv_obj_get_child(cell, 1);
            lv_area_t ca, ia, la;
            lv_obj_get_coords(cell, &ca);
            lv_obj_get_coords(icon, &ia);
            lv_obj_get_coords(label, &la);
            if (row_y != ca.y1) {
                row_y = ca.y1;
                ++rows;
            }
            if (first_y < 0) {
                first_y = ca.y1;
            }
            if (ca.y1 == first_y) {
                ++columns;
            }
            lv_point_t text;
            const lv_font_t *font = lv_obj_get_style_text_font(label, LV_PART_MAIN);
            const char *shown = lv_label_get_text(label);
            char unwrapped[128];
            size_t u = 0;
            for (const char *c = shown; *c && u + 1 < sizeof unwrapped; ++c) {
                if (*c != '\n') {
                    unwrapped[u++] = *c;
                }
            }
            unwrapped[u] = '\0';
            /* One line in both orientations: a name wider than its cell
             * scrolls round, so the whole name is the label's text and its
             * box is exactly one line tall. */
            lv_text_get_size(&text, shown, font, lv_obj_get_style_text_letter_space(label, LV_PART_MAIN),
                lv_obj_get_style_text_line_space(label, LV_PART_MAIN), LV_COORD_MAX, LV_TEXT_FLAG_NONE);
            bool fits =
                !strcmp(unwrapped, os_app_name(a)) &&
                lv_label_get_long_mode(label) == LV_LABEL_LONG_MODE_SCROLL_CIRCULAR && !strchr(shown, '\n') &&
                lv_obj_get_content_height(label) == lv_font_get_line_height(font) && ca.x1 >= pa.x1 &&
                ca.x2 <= pa.x2 && ca.y1 >= pa.y1 && ca.y2 <= pa.y2 && ia.x1 >= ca.x1 && ia.x2 <= ca.x2 &&
                ia.y1 >= ca.y1 && ia.y2 <= ca.y2 && la.x1 >= ca.x1 && la.x2 <= ca.x2 && la.y1 > ia.y2 &&
                la.y2 <= ca.y2 && lv_obj_get_width(icon) == (rotation == 90 || rotation == 270 ? 104 : 108) &&
                lv_obj_get_height(icon) == (rotation == 90 || rotation == 270 ? 104 : 108);
            if (!fits) {
                printf("E launcher: %s page=%u cell=%d,%d..%d,%d page=%d,%d..%d,%d label=%dx%d text=%dx%d\n",
                    os_app_name(a), (unsigned)p, (int)ca.x1, (int)ca.y1, (int)ca.x2, (int)ca.y2, (int)pa.x1,
                    (int)pa.y1, (int)pa.x2, (int)pa.y2, (int)lv_obj_get_content_width(label),
                    (int)lv_obj_get_content_height(label), (int)text.x, (int)text.y);
            }
            ok &= fits;
        }
        if (p == 0) {
            const int target = rotation == 90 || rotation == 270 ? 8 : 4;
            if (columns != target) {
                printf("E launcher: columns=%d expected=%d\n", columns, target);
            }
            ok &= columns == target;
            if (target == 8 && expected <= 24) {
                ok &= rows == 3;
            }
        }
        /* Upright every page but the last is a full 4 x 7, and none has more. */
        if (rotation == 0 || rotation == 180) {
            const int left = expected - (int)p * 28;
            ok &= (int)lv_obj_get_child_count(page) == LV_MIN(left, 28) && rows <= 7;
        }
    }
    printf("launcher: lang=%d rotation=%d apps=%d pages=%u\n", os_i18n_lang(), rotation, seen,
        (unsigned)lv_obj_get_child_count(pager));
    return ok && seen == expected;
}

static void launcher_test_drag(lv_obj_t *from, lv_obj_t *to)
{
    lv_area_t a, b;
    lv_obj_get_coords(from, &a);
    lv_obj_get_coords(to, &b);
    int x = (a.x1 + a.x2) / 2, y = a.y1 + 54, tx = (b.x1 + b.x2) / 2, ty = b.y1 + 54;
    os_ui_sim_touch(x, y, true);
    settle(350);
    for (int i = 1; i <= 16; ++i) {
        os_ui_sim_touch(x + (tx - x) * i / 16, y + (ty - y) * i / 16, true);
        settle(8);
    }
    os_ui_sim_touch(tx, ty, false);
    settle(80);
}

static const char *launcher_extra_name(void)
{
    return "Extra";
}
#define LAUNCHER_EXTRA 60 /* past any fixed table: the registry and Home have no cap */
static os_app_t launcher_extra[LAUNCHER_EXTRA];
static char launcher_extra_ids[LAUNCHER_EXTRA][16];

static int run_launcher_test(void)
{
    for (int f = 0; f < 3000 && !os_app_count(); ++f) {
        settle(1);
    }
    if (!os_app_count()) {
        return 1;
    }
    harness_unlock();
    s_story_fail = 0;
    os_ui_set_keyboard_landscape(false);
    unsetenv("AETHER_KEYBOARD");
    const int rotations[] = {0, 90, 180, 270};
    for (int lang = 0; lang < OS_LANG_COUNT; ++lang) {
        os_i18n_set_lang((os_lang_t)lang);
        os_ui_set_rotation_mode(0);
        os_app_home();
        settle(60);
        for (unsigned r = 0; r < 4; ++r) {
            os_ui_set_rotation_mode(rotations[r]);
            settle(60);
            step("full labels, enlarged icons, safe bounds and 4/8 columns after live rotation",
                launcher_test_geometry(rotations[r]));
            char date[32];
            os_time_date(date, sizeof(date));
            lv_obj_t *date_label = launcher_test_label(lv_screen_active(), date);
            lv_area_t date_bounds;
            if (date_label) {
                lv_obj_get_coords(date_label, &date_bounds);
            }
            lv_point_t date_size;
            lv_text_get_size(&date_size, date, &aether_font_20, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
            /* On the TFT's portrait the bar grows around the camera hole and
             * stacks the date under the clock (os_ui_cutout_top()). */
            const int32_t bar_h = os_ui_cutout_top() ? os_ui_cutout_top() : OS_STATUSBAR_H;
            step("date fits entirely in the top status bar",
                date_label && date_bounds.y1 >= 0 && date_bounds.y2 < bar_h &&
                    date_size.x <= lv_obj_get_content_width(date_label));
            if (getenv("AETHER_HOME_SHOTS")) {
                char file[512];
                snprintf(file, sizeof file, "%s/home-%s-lang%d-rot%d.bmp", getenv("AETHER_HOME_SHOTS"),
                    getenv("AETHER_PANEL") ? getenv("AETHER_PANEL") : "panel", lang, rotations[r]);
                lv_obj_invalidate(lv_screen_active());
                lv_refr_now(NULL);
                step("home snapshot written", os_ui_sim_screenshot(file));
            }
        }
    }
    os_i18n_set_lang(OS_LANG_ES);
    os_ui_set_rotation_mode(0);
    os_app_home();
    settle(80);
    step("Spanish catalogue fits one page vertically", lv_obj_get_child_count(launcher_test_pager()) == 1);
    os_ui_set_rotation_mode(90);
    settle(80);
    /* Landscape holds 24 tiles (8 x 3). */
    int tiles = 0;
    for (int i = 0; i < os_app_count(); ++i) {
        const os_app_t *a = os_app_at(i);
        tiles += strcmp(a->id, "launcher") != 0 && os_app_hardware_present(a);
    }
    step("Spanish catalogue follows landscape page capacity",
        (int)lv_obj_get_child_count(launcher_test_pager()) == (tiles + 23) / 24);
    os_ui_set_rotation_mode(0);
    settle(80);
    lv_obj_t *map = launcher_test_tile("maps"), *compass = launcher_test_tile("compass");
    launcher_test_drag(map, compass);
    step("pointer drag reorders without opening app",
        !strcmp(os_app_current(), "launcher") && lv_obj_get_index(launcher_test_tile("compass")) == 0 &&
            lv_obj_get_index(launcher_test_tile("maps")) == 1);
    step("drag recalculates row heights safely", launcher_test_geometry(0));
    nvs_handle_t order_nvs;
    char stored_order[512] = "";
    size_t stored_len = sizeof stored_order;
    if (nvs_open("launcher", NVS_READONLY, &order_nvs) == ESP_OK) {
        nvs_get_str(order_nvs, "order", stored_order, &stored_len);
        nvs_close(order_nvs);
    }
    step("drag preserves hidden NFC ID", strstr(stored_order, "nfc") != NULL);
    os_app_reload();
    settle(80);
    step("reordered IDs survive home reconstruction", lv_obj_get_index(launcher_test_tile("compass")) == 0);
    lv_obj_t *tile = launcher_test_tile("calculator");
    lv_area_t area;
    lv_obj_get_coords(tile, &area);
    tap((area.x1 + area.x2) / 2, area.y1 + 54, 80);
    step("real pointer opens calculator directly", !strcmp(os_app_current(), "calculator"));
    char before[32], after[32];
    const char *zone = getenv("TZ");
    char saved_zone[128], saved_zone_label[128];
    snprintf(saved_zone, sizeof saved_zone, "%s", zone ? zone : "UTC0");
    snprintf(saved_zone_label, sizeof saved_zone_label, "%s", os_time_tz_label());
    /* Advance the local date across midnight without changing the host clock. */
    os_time_set_zone("UTC+23", "Test before midnight");
    settle(600);
    os_time_date(before, sizeof before);
    lv_obj_t *date = launcher_test_label(lv_screen_active(), before);
    step("status date remains visible inside calculator", date && !lv_obj_is_hidden(date));
    os_time_set_zone("UTC-23", "Test after midnight");
    settle(600);
    os_time_date(after, sizeof after);
    step("status date refreshes to the next local day without navigation",
        strcmp(before, after) && date && !strcmp(lv_label_get_text(date), after) &&
            !strcmp(os_app_current(), "calculator"));
    os_time_set_zone(saved_zone, saved_zone_label);
    settle(600);
    os_app_home();
    settle(80);
    svc_gnss_set_enabled(false);
    settle(600);
    tile = launcher_test_tile("gpsinfo");
    lv_obj_get_coords(tile, &area);
    tap((area.x1 + area.x2) / 2, area.y1 + 54, 80);
    step("GPS-gated app explains requirement without opening",
        !strcmp(os_app_current(), "launcher") &&
            screen_says(lv_layer_top(),
                "El receptor GNSS está desactivado. Actívalo en el centro de control o en Ajustes > GNSS."));
    os_modal_close();
    svc_gnss_set_enabled(true);
    settle(600);
    setenv("AETHER_KEYBOARD", "1", 1);
    settle(600);
    step("NFC appears with accessory", launcher_test_tile("nfc") != NULL);
    step("accessory geometry remains valid", launcher_test_geometry(0));
    os_ui_set_keyboard_landscape(true);
    settle(600);
    step("keyboard applies landscape without changing preference",
        os_ui_rotation_applied() == 90 && os_ui_rotation_mode() == 0 && launcher_test_geometry(90));
    /* The camera holds its own angle; leaving it must not release the
     * keyboard's hold with it, or Home comes back portrait. */
    os_app_open("camera");
    settle(200);
    os_app_home();
    settle(200);
    step("leaving an app with its own hold keeps the keyboard's landscape",
        os_ui_rotation_applied() == 90 && os_ui_rotation_mode() == 0);
    unsetenv("AETHER_KEYBOARD");
    /* Disconnect between the last gate poll and a drop: the visible tree still
     * contains NFC, so preserving hidden IDs must not save it twice. */
    lv_obj_t *race_tile = launcher_test_tile("maps");
    lv_obj_send_event(race_tile, LV_EVENT_LONG_PRESSED, NULL);
    lv_obj_send_event(race_tile, LV_EVENT_RELEASED, NULL);
    stored_len = sizeof stored_order;
    if (nvs_open("launcher", NVS_READONLY, &order_nvs) == ESP_OK) {
        nvs_get_str(order_nvs, "order", stored_order, &stored_len);
        nvs_close(order_nvs);
    }
    const char *nfc_id = strstr(stored_order, "nfc");
    step("disconnect during drop preserves exactly one NFC ID", nfc_id && !strstr(nfc_id + 3, "nfc"));
    settle(600);
    step("NFC follows fitted hardware and preferred orientation returns without accessory",
        (launcher_test_tile("nfc") != NULL) == (board_info()->target == BOARD_TARGET_T_DISPLAY_P4_AIR) &&
            os_ui_rotation_applied() == 0 && os_ui_rotation_mode() == 0);
    os_ui_set_keyboard_landscape(false);
    app_launcher_set_bg(0x14243a);
    step("background updates live",
        lv_color_to_u32(lv_obj_get_style_bg_color(lv_obj_get_parent(launcher_test_pager()), LV_PART_MAIN)) ==
            lv_color_to_u32(lv_color_hex(0x14243a)));
    app_launcher_reset_order();
    os_app_reload();
    settle(80);
    step("reset restores shipped order and preserves background",
        lv_obj_get_index(launcher_test_tile("maps")) == 0 && app_launcher_bg() == 0x14243a);
    /* Filling the 4 x 7 page and installing one more adds a page by itself. */
    int extra = 0;
    for (; tiles + extra <= 28 && extra < LAUNCHER_EXTRA; ++extra) {
        const int before = tiles + extra;
        snprintf(launcher_extra_ids[extra], sizeof launcher_extra_ids[extra], "home-extra-%d", extra);
        launcher_extra[extra] =
            (os_app_t){.id = launcher_extra_ids[extra], .name = launcher_extra_name, .icon = LV_SYMBOL_PLUS};
        os_app_register(&launcher_extra[extra]);
        os_app_reload();
        settle(80);
        step("a new app opens a second page only when the first is full",
            (int)lv_obj_get_child_count(launcher_test_pager()) == (before < 28 ? 1 : 2) &&
                launcher_test_geometry(0));
    }
    if (extra > 0) {
        lv_obj_t *grown = launcher_test_pager();
        lv_obj_t *second = lv_obj_get_child(grown, 1);
        step("the app past the 28th is alone at the top of page two",
            second && lv_obj_get_child_count(second) == 1 &&
                lv_obj_get_y(lv_obj_get_child(second, 0)) ==
                    lv_obj_get_y(lv_obj_get_child(lv_obj_get_child(grown, 0), 0)));
        if (getenv("AETHER_HOME_SHOTS")) {
            char file[512];
            for (int p = 0; p < 2; ++p) {
                lv_obj_scroll_to_view(lv_obj_get_child(grown, p), LV_ANIM_OFF);
                settle(60);
                snprintf(file, sizeof file, "%s/home-%s-installed-page%d.bmp", getenv("AETHER_HOME_SHOTS"),
                    getenv("AETHER_PANEL") ? getenv("AETHER_PANEL") : "panel", p + 1);
                lv_obj_invalidate(lv_screen_active());
                lv_refr_now(NULL);
                step("installed snapshot written", os_ui_sim_screenshot(file));
            }
        }
    }
    for (int i = extra; i < LAUNCHER_EXTRA; ++i) {
        snprintf(launcher_extra_ids[i], sizeof launcher_extra_ids[i], "home-extra-%d", i);
        launcher_extra[i] =
            (os_app_t){.id = launcher_extra_ids[i], .name = launcher_extra_name, .icon = LV_SYMBOL_PLUS};
        os_app_register(&launcher_extra[i]);
    }
    /* IN LANDSCAPE, with the keyboard attached: 24 tiles a page, so the
     * extras run to several pages. */
    os_ui_set_rotation_mode(90);
    settle(80);
    os_app_reload();
    settle(80);
    lv_obj_t *pager = launcher_test_pager();
    step("overflow creates multiple pages", lv_obj_get_child_count(pager) > 1);
    {
        /* Every registered app has a tile somewhere: count the ids on all pages. */
        unsigned extras = 0;
        for (uint32_t p = 0; pager && p < lv_obj_get_child_count(pager); p++) {
            lv_obj_t *pg = lv_obj_get_child(pager, p);
            for (uint32_t c = 0; c < lv_obj_get_child_count(pg); c++) {
                const char *id = lv_obj_get_user_data(lv_obj_get_child(pg, c));
                extras += id && !strncmp(id, "home-extra-", 11);
            }
        }
        step("all sixty extra apps have a tile", extras == LAUNCHER_EXTRA);
    }
    step("overflow labels remain within pages", launcher_test_geometry(90));
    if (lv_obj_get_child_count(pager) < 2) {
        /* Everything below walks the second page; without one it would crash. */
        os_ui_set_rotation_mode(0);
        settle(80);
        printf("launcher: %d failed\n", s_story_fail);
        return 1;
    }
    lv_obj_scroll_to_view(lv_obj_get_child(pager, 0), LV_ANIM_OFF);
    settle(60);
    lv_area_t scroll_area;
    lv_obj_get_coords(pager, &scroll_area);
    int sx = scroll_area.x1 + lv_area_get_width(&scroll_area) * 4 / 5;
    int ex = scroll_area.x1 + lv_area_get_width(&scroll_area) / 5;
    int sy = (scroll_area.y1 + scroll_area.y2) / 2;
    os_ui_sim_touch(sx, sy, true);
    /* This press is on a tile: keep it short in LVGL's time too, or a slow
     * host turns it into the long press that starts a reorder. */
    const uint32_t pressed = lv_tick_get();
    for (int i = 0; i < 15 && lv_tick_elaps(pressed) < TAP_HOLD_MAX_MS; ++i) {
        settle(1);
    }
    for (int i = 1; i <= 24; ++i) {
        os_ui_sim_touch(sx + (ex - sx) * i / 24, sy, true);
        settle(3);
    }
    os_ui_sim_touch(ex, sy, false);
    settle(300);
    pager = launcher_test_pager();
    step("real horizontal swipe reaches second page",
        lv_obj_get_scroll_x(pager) >= lv_obj_get_width(pager) / 2 && !strcmp(os_app_current(), "launcher"));
    /* And back again from EMPTY space. Only the last page has a gap below its
     * tiles, and a press there must land in the pager, not on Home's root --
     * or nothing scrolls and the drag becomes the shell's back gesture
     * instead. A press on a tile is no substitute: held long enough, as a slow
     * host does, it starts a reorder. */
    {
        lv_obj_t *lp = lv_obj_get_child(pager, -1);
        lv_obj_scroll_to_view(lp, LV_ANIM_OFF);
        settle(60);
        const int32_t from = lv_obj_get_scroll_x(pager);
        lv_area_t tail;
        lv_obj_get_coords(lv_obj_get_child(lp, -1), &tail);
        int gy = tail.y2 + 40;
        if (gy > scroll_area.y2 - 20) {
            gy = scroll_area.y2 - 20;
        }
        step("the last page has empty space below its tiles", gy > tail.y2);
        os_ui_sim_touch(ex, gy, true);
        settle(15);
        for (int i = 1; i <= 24; ++i) {
            os_ui_sim_touch(ex + (sx - ex) * i / 24, gy, true);
            settle(3);
        }
        os_ui_sim_touch(sx, gy, false);
        settle(300);
        pager = launcher_test_pager();
        /* Which earlier page is the fling's momentum to decide; it must rest
         * squarely on one. */
        lv_obj_get_coords(pager, &scroll_area);
        bool on_page = false;
        for (int32_t p = 0; p < (int32_t)lv_obj_get_child_count(pager) - 1; ++p) {
            lv_area_t page;
            lv_obj_get_coords(lv_obj_get_child(pager, p), &page);
            on_page |= LV_ABS(page.x1 - scroll_area.x1) <= 2;
        }
        step("swipe back starting in a page's empty space returns to an earlier page",
            on_page && lv_obj_get_scroll_x(pager) < from && !strcmp(os_app_current(), "launcher"));
        lv_obj_scroll_to_view(lv_obj_get_child(pager, 1), LV_ANIM_OFF);
        settle(60);
    }
    lv_obj_t *last = lv_obj_get_child(pager, -1);
    const char *last_id = lv_obj_get_user_data(lv_obj_get_child(last, 0));
    char anchor[64];
    snprintf(anchor, sizeof anchor, "%s", last_id);
    lv_obj_scroll_to_view(last, LV_ANIM_OFF);
    settle(80);
    svc_gnss_set_enabled(false);
    settle(600);
    pager = launcher_test_pager();
    int current = (lv_obj_get_scroll_x(pager) + lv_obj_get_width(pager) / 2) / lv_obj_get_width(pager);
    const char *retained = lv_obj_get_user_data(lv_obj_get_child(lv_obj_get_child(pager, current), 0));
    step("gate refresh retains later page anchor", retained && !strcmp(retained, anchor));
    os_app_open("settings");
    settle(80);
    step("settings opens from later home page", !strcmp(os_app_current(), "settings"));
    /* In landscape the Home key is the middle third of the right rail, or
     * the lower third under the TFT's camera hole (os_core reflow_chrome()). */
    const int32_t rail_h = lv_display_get_vertical_resolution(NULL);
    tap(lv_display_get_horizontal_resolution(NULL) - 48, os_ui_camera_cutout() ? rail_h * 5 / 6 : rail_h / 2,
        80);
    pager = launcher_test_pager();
    step("settings Home key returns to first page",
        pager && !strcmp(os_app_current(), "launcher") && lv_obj_get_scroll_x(pager) == 0);
    os_ui_set_rotation_mode(0);
    settle(80);
    step("overflow reflows safely to portrait", launcher_test_geometry(0));
    map = launcher_test_tile("maps");
    lv_obj_scroll_to_view(lv_obj_get_parent(map), LV_ANIM_OFF);
    settle(40);
    lv_obj_get_coords(map, &area);
    os_ui_sim_touch((area.x1 + area.x2) / 2, area.y1 + 54, true);
    settle(350);
    os_ui_set_rotation_mode(90);
    settle(80);
    os_ui_sim_touch(0, 0, false);
    settle(80);
    bool no_ghost = true;
    for (uint32_t i = 0; i < lv_obj_get_child_count(lv_layer_top()); ++i) {
        no_ghost &= lv_obj_is_hidden(lv_obj_get_child(lv_layer_top(), i));
    }
    if (strcmp(os_app_current(), "launcher") || !no_ghost) {
        printf("E launcher: rotation release current=%s overlays=%u\n", os_app_current(),
            (unsigned)lv_obj_get_child_count(lv_layer_top()));
        for (uint32_t i = 0; i < lv_obj_get_child_count(lv_layer_top()); ++i) {
            lv_obj_t *o = lv_obj_get_child(lv_layer_top(), i);
            printf("E overlay: size=%dx%d children=%u hidden=%d scale=%d\n", (int)lv_obj_get_width(o),
                (int)lv_obj_get_height(o), (unsigned)lv_obj_get_child_count(o), lv_obj_is_hidden(o),
                (int)lv_obj_get_style_transform_scale_x(o, LV_PART_MAIN));
        }
        lv_obj_invalidate(lv_screen_active());
        lv_refr_now(NULL);
        os_ui_sim_screenshot("rotation-failed.bmp");
    }
    step("rotation cancels drag ghost and consumes held touch",
        no_ghost && !strcmp(os_app_current(), "launcher"));
    printf("launcher: %d failed\n", s_story_fail);
    return s_story_fail ? 1 : 0;
}
