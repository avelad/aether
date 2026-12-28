/*
 * Home / launcher — app grid over a customizable background
 * colour (stored in NVS, set from Settings). Tapping a tile opens the app.
 */
#include "aether_font.h"
#include "app_launcher.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "nvs.h"
#include "aether_icons.h"
#include "board.h"
#include "os_core.h"
#include "os_haptic.h"
#include "os_modal.h"
#include "os_i18n.h"
#include "os_palette.h"
#include "os_time.h"
#include "os_glyph.h"
#include "os_label.h"
#include "os_ui.h"
#include "svc_gnss.h"
#include "svc_net.h"

#include "app_launcher_i18n_T.inc"

static const char *T(int id)
{
    const char *s = T_STR[os_i18n_lang()][id];
    return s ? s : T_STR[OS_LANG_EN][id];
}

#define HOME_BG_DEFAULT 0x0e1116

static bool net_connected(void)
{
    net_status_t st;
    svc_net_get(&st);
    return st.connected;
}

static lv_obj_t *s_root;   /* live while the launcher is on screen */
static bool s_reset_anchor;

uint32_t app_launcher_bg(void)
{
    uint32_t color = HOME_BG_DEFAULT;
    nvs_handle_t h;
    if (nvs_open("launcher", NVS_READONLY, &h) == ESP_OK) {
        int32_t v;
        if (nvs_get_i32(h, "bg", &v) == ESP_OK) {
            color = (uint32_t)v;
        }
        nvs_close(h);
    }
    return color;
}

bool app_launcher_set_bg(uint32_t color)
{
    nvs_handle_t h;
    if (nvs_open("launcher", NVS_READWRITE, &h) != ESP_OK) {
        return false;
    }
    esp_err_t err = nvs_set_i32(h, "bg", (int32_t)color);
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    if (err != ESP_OK) {
        return false;
    }
    if (s_root) {
        lv_obj_set_style_bg_color(s_root, lv_color_hex(color), LV_PART_MAIN);
    }
    return true;
}

/* ==========================================================================
 * Home order — a permutation the user arranges, stored by app id.
 *
 * The shipped order is grouped by purpose and fixed in app_main.c, which is a
 * guess about how one person uses one device. This lets them place the icons
 * instead, which also makes the initial guess matter far less.
 *
 * Stored as a comma-separated list of ids, NEVER as indices: apps get added by
 * firmware updates, and an index list would silently reshuffle everything the
 * user arranged. Unknown ids in the stored list are skipped (an app was
 * removed); registered apps missing from it are appended in registration order
 * (an app was added). Both cases leave the arrangement intact.
 * ========================================================================== */
#define ORDER_NVS_MAX 4000 /* bytes, an NVS string's limit with its NUL */

/* Sized to the registry, which has no cap: Home pages through every app. */
static const os_app_t **s_order;
static int s_order_n;
static const os_app_t **s_all_order;
static int s_all_order_n;
static int s_order_cap;

/* Room for every registered app in both orders. False only without memory. */
static bool order_reserve(void)
{
    const int need = os_app_count();
    if (need <= s_order_cap) {
        return true;
    }
    const os_app_t **order = realloc(s_order, (size_t)need * sizeof *order);
    if (order) {
        s_order = order;
    }
    const os_app_t **all = realloc(s_all_order, (size_t)need * sizeof *all);
    if (all) {
        s_all_order = all;
    }
    if (!order || !all) {
        return false;
    }
    s_order_cap = need;
    return true;
}

bool app_launcher_reset_order(void)
{
    nvs_handle_t h;
    if (nvs_open("launcher", NVS_READWRITE, &h) != ESP_OK) {
        return false;
    }
    esp_err_t err = nvs_erase_key(h, "order");
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        err = ESP_OK;
    }
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    if (err != ESP_OK) {
        return false;
    }
    s_order_n = 0;
    s_reset_anchor = true;
    return true;
}

static void order_save(void)
{
    /* A drag while the accessory is absent must not erase hidden app IDs.
     * Reinsert them next to their previous predecessor in the full order. */
    const os_app_t **saved = malloc((size_t)(s_order_n + s_all_order_n) * sizeof *saved);
    if (!saved) {
        return;
    }
    int n = s_order_n;
    memcpy(saved, s_order, n * sizeof *saved);
    for (int i = 0; i < s_all_order_n; ++i) {
        const os_app_t *a = s_all_order[i];
        if (os_app_hardware_present(a)) {
            continue;
        }
        bool already_saved = false;
        for (int k = 0; k < n; ++k) {
            if (saved[k] == a) {
                already_saved = true;
                break;
            }
        }
        if (already_saved) {
            continue; /* accessory changed before the gate poll */
        }
        int pos = 0;
        for (int prev = 0; prev < i; ++prev) {
            for (int k = 0; k < n; ++k) {
                if (saved[k] == s_all_order[prev]) {
                    pos = k + 1;
                    break;
                }
            }
        }
        memmove(saved + pos + 1, saved + pos, (n - pos) * sizeof *saved);
        saved[pos] = a;
        ++n;
    }
    /* An NVS string holds up to ORDER_NVS_MAX bytes, a few hundred ids. Past
     * that the tail is not remembered: those apps come back in registration
     * order, after the arrangement, which is where a new app goes anyway. */
    size_t len = 1;
    for (int i = 0; i < n; i++) {
        len += strlen(saved[i]->id) + 1;
    }
    char *buf = malloc(len);
    if (!buf) {
        free(saved);
        return;
    }
    size_t k = 0;
    for (int i = 0; i < n; i++) {
        const size_t id = strlen(saved[i]->id);
        if (k + id + (k ? 1 : 0) >= ORDER_NVS_MAX) {
            break;
        }
        if (k) {
            buf[k++] = ',';
        }
        memcpy(buf + k, saved[i]->id, id);
        k += id;
    }
    buf[k] = '\0';
    free(saved);
    nvs_handle_t h;
    if (nvs_open("launcher", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_str(h, "order", buf);
        nvs_commit(h);
        nvs_close(h);
    }
    free(buf);
}

/* Where an app sits in registration order (the shipped grouping in app_main.c).
 * -1 for the launcher/unknown, which never happens for a registered app. */
static int reg_index(const os_app_t *a)
{
    for (int i = 0; i < os_app_count(); i++) {
        if (os_app_at(i) == a) {
            return i;
        }
    }
    return -1;
}

/* Build s_order: stored arrangement first, then anything new, then never the
 * launcher itself — it is Home, not a tile on it. */
static void order_load(void)
{
    s_order_n = 0;
    s_all_order_n = 0;
    if (!order_reserve()) {
        return;
    }

    char *buf = NULL;
    size_t len = 0;
    nvs_handle_t h;
    bool have = false;
    if (nvs_open("launcher", NVS_READONLY, &h) == ESP_OK) {
        have = nvs_get_str(h, "order", NULL, &len) == ESP_OK && len > 0 && (buf = malloc(len)) != NULL &&
               nvs_get_str(h, "order", buf, &len) == ESP_OK;
        nvs_close(h);
    }

    if (have) {
        char *save = NULL;
        for (char *tok = strtok_r(buf, ",", &save); tok; tok = strtok_r(NULL, ",", &save)) {
            if (strcmp(tok, "launcher") == 0) {
                continue;
            }
            const os_app_t *a = os_app_find(tok);
            bool dup = false;
            for (int k = 0; a && k < s_order_n; k++) {
                dup |= s_order[k] == a;
            }
            if (a && !dup && s_order_n < s_order_cap) {
                s_order[s_order_n++] = a;
            }
        }
    }
    free(buf);

    /* NEW APPS SLOT INTO THEIR SHIPPED NEIGHBOURHOOD, not the end. A device
     * whose stored order predates an app (NFC ships between Wi-Fi and Settings,
     * but a saved arrangement from before it existed has neither) would append
     * the newcomer after everything, so NFC trailed Settings however the grid
     * was grouped. Insert each unseen app just after the last already-placed one
     * that precedes it in registration order -- Wi-Fi here -- so it lands where
     * the shipped grouping meant it to, while a user's own moves are untouched. */
    for (int i = 0; i < os_app_count() && s_order_n < s_order_cap; i++) {
        const os_app_t *a = os_app_at(i);
        if (strcmp(a->id, "launcher") == 0) {
            continue;
        }
        bool seen = false;
        for (int k = 0; k < s_order_n; k++) {
            if (s_order[k] == a) {
                seen = true;
                break;
            }
        }
        if (seen) {
            continue;
        }

        int pos = s_order_n;                 /* nothing precedes it: the end */
        for (int k = 0; k < s_order_n; k++) {
            const int ri = reg_index(s_order[k]);
            if (ri >= 0 && ri < i) {
                pos = k + 1;
            }
        }
        for (int k = s_order_n; k > pos; k--) {
            s_order[k] = s_order[k - 1];
        }
        s_order[pos] = a;
        s_order_n++;
    }

    /* HIDDEN, NOT DIMMED. A keyboard-gated app whose accessory is absent is
     * dropped from the order entirely -- its hardware is a board that is not
     * plugged in, and a dimmed icon for it is clutter. It comes back when the
     * accessory does, because gates_tick() rebuilds Home on the change. The
     * stored order still holds its place, so plugging the keyboard back in
     * returns the icon to where the user left it. */
    s_all_order_n = s_order_n;
    memcpy(s_all_order, s_order, s_order_n * sizeof *s_order);
    int w = 0;
    for (int i = 0; i < s_order_n; i++) {
        if (!os_app_hardware_present(s_order[i])) {
            continue;
        }
        s_order[w++] = s_order[i];
    }
    s_order_n = w;
}

/* --- dragging ---
 *
 * The cell stays in the flex layout and becomes the moving GAP; a ghost on the
 * top layer follows the finger. Reordering is lv_obj_move_to_index() on the
 * cell, which makes flex reflow the others around it — the gap travels without
 * anything having to compute a grid. */
/* Compact springboard: four columns upright, eight sideways. Geometry is
 * measured against the actual content box, including the shell's safe area.
 * Flex wrapping keeps DOM order identical to the persisted app order. */
#define HOME_ICON       108
#define HOME_GAP_X      16
#define HOME_GAP_Y      8
#define HOME_MARGIN     24
#define HOME_ICON_LABEL 6
/* Upright, an eighth row fits only by touching the edges: seven leave air. */
#define HOME_ROWS_TALL  7

static lv_obj_t *s_pager;
static lv_obj_t *s_dots;
static int s_cell_w, s_icon_size, s_icon_label_gap, s_gap_x, s_gap_y, s_margin, s_page_top;
static bool s_force_reflow;
static void reflow_home(void *unused);
static int s_layout_w, s_layout_h;
static bool s_layout_pending, s_building;
static char s_anchor[64];

static lv_obj_t *new_page(lv_obj_t *pager)
{
    lv_obj_t *page = lv_obj_create(pager);
    lv_obj_set_size(page, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_opa(page, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(page, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(page, s_margin, LV_PART_MAIN);
    lv_obj_set_style_pad_top(page, s_page_top, LV_PART_MAIN);
    lv_obj_set_style_pad_bottom(page, 4, LV_PART_MAIN);
    lv_obj_set_style_pad_row(page, s_gap_y, LV_PART_MAIN);
    lv_obj_set_style_pad_column(page, s_gap_x, LV_PART_MAIN);
    lv_obj_set_flex_flow(page, LV_FLEX_FLOW_ROW_WRAP);
    /* Rows start at the top: a page with one app shows it where every other
     * page has its first, and s_page_top centres a full page. */
    lv_obj_set_flex_align(page, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START);
    lv_obj_set_scrollbar_mode(page, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_scrollable(page, false);
    lv_obj_set_clickable(page, false);
    lv_obj_set_gesture_bubble(page, false);
    return page;
}

/* Which page is centred, from the scroll position. Read rather than counted,
 * because a flick can cross two pages and a counter would drift. */
static int page_current(void)
{
    if (!s_pager) {
        return 0;
    }
    int32_t w = lv_obj_get_width(s_pager);
    if (w <= 0) {
        return 0;
    }
    return (int)((lv_obj_get_scroll_x(s_pager) + w / 2) / w);
}

static void page_dots_refresh(void)
{
    if (!s_dots) {
        return;
    }
    int cur = page_current();
    for (uint32_t i = 0; i < lv_obj_get_child_count(s_dots); i++) {
        lv_obj_t *d = lv_obj_get_child(s_dots, i);
        lv_obj_set_style_bg_color(d, lv_color_hex((int)i == cur ? OS_C_TEXT : OS_C_FAINT), LV_PART_MAIN);
    }
}

static void page_scrolled_cb(lv_event_t *e)
{
    (void)e;
    page_dots_refresh();
}

/* The dots, and ONLY when there is a second page. §5: "dots appear once there
 * is a second page" — a single dot under a single page is a control that says
 * nothing, and today's 21 apps fit on one page with three slots spare. */
static void build_dots(lv_obj_t *root, int pages)
{
    s_dots = NULL;
    if (pages < 2) {
        return;
    }

    lv_obj_t *row = lv_obj_create(root);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(row, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(row, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(row, 8, LV_PART_MAIN);   /* §6: `s` */
    lv_obj_set_style_pad_column(row, 12, LV_PART_MAIN);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scrollable(row, false);
    lv_obj_set_clickable(row, false);

    for (int i = 0; i < pages; i++) {
        lv_obj_t *d = lv_obj_create(row);
        lv_obj_set_size(d, 10, 10);
        lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, LV_PART_MAIN);
        lv_obj_set_style_border_width(d, 0, LV_PART_MAIN);
        lv_obj_set_clickable(d, false);
        lv_obj_set_scrollable(d, false);
    }
    s_dots = row;
    page_dots_refresh();
}

static lv_obj_t *s_drag_cell;     /* the placeholder left in the grid  */
static lv_obj_t *s_drag_ghost;    /* what the finger carries           */
static lv_obj_t *s_drag_grid;
static bool s_drag_moved;    /* suppress the click that ends a drag */
static bool s_drag_grid_scrolled;

static void drag_end(void)
{
    if (s_drag_grid && s_drag_grid_scrolled) {
        lv_obj_set_scrollable(s_drag_grid, true);
    }
    if (s_drag_cell) {
        lv_obj_set_scroll_chain_hor(s_drag_cell, true);
        lv_obj_set_scroll_chain_ver(s_drag_cell, true);
        lv_obj_set_gesture_bubble(s_drag_cell, true);
    }
    if (s_drag_ghost) {
        lv_obj_delete(s_drag_ghost);
        s_drag_ghost = NULL;
    }
    if (s_drag_cell) {
        const char *id = lv_obj_get_user_data(s_drag_cell);
        const os_app_t *a = id ? os_app_find(id) : NULL;
        bool gated = a && ((a->needs_sd && !board_sd_mounted()) || (a->needs_gps && !svc_gnss_enabled()) ||
                              (a->needs_internet && !net_connected()) ||
                              (a->needs_radio && !os_radio_usable(a->needs_radio)));
        lv_obj_set_style_opa(s_drag_cell, gated ? LV_OPA_40 : LV_OPA_COVER, LV_PART_MAIN);
        s_drag_cell = NULL;
    }
    s_drag_grid = NULL;
}

static void drag_commit(void)
{
    if (!s_drag_grid) {
        drag_end();
        return;
    }
    /* Read the arrangement back out of the tree: the children ARE the order.
     *
     * EVERY PAGE, not just the one the finger was on. Walking a single grid
     * would save 24 apps and silently drop the rest — the drop happens in NVS, so it survives a reboot and
     * looks like the apps were uninstalled. */
    int n = 0;
    for (uint32_t p = 0; s_pager && p < lv_obj_get_child_count(s_pager); p++) {
        lv_obj_t *page = lv_obj_get_child(s_pager, p);
        for (uint32_t i = 0; i < lv_obj_get_child_count(page) && n < s_order_cap; i++) {
            const char *id = lv_obj_get_user_data(lv_obj_get_child(page, i));
            const os_app_t *a = id ? os_app_find(id) : NULL;
            if (a) {
                s_order[n++] = a;
            }
        }
    }
    if (n) {
        s_order_n = n;
        order_save();
    }
    drag_end();
    s_force_reflow = true;
    if (!s_layout_pending) {
        s_layout_pending = true;
        lv_async_call(reflow_home, NULL);
    }
}

static void tile_long_press_cb(lv_event_t *e)
{
    lv_obj_t *cell = lv_event_get_target(e);
    if (s_drag_cell) {
        return;
    }

    s_drag_cell = cell;
    s_drag_grid = lv_obj_get_parent(cell);
    s_drag_moved = false;

    /* Freeze the grid's own scrolling for the duration. The grid is scrollable,
     * and the moment the finger moved LVGL reinterpreted the press as a scroll
     * of the parent and took the press away from the tile — so the drag handler
     * saw the finger frozen at wherever it had first landed. */
    s_drag_grid_scrolled = lv_obj_is_scrollable(s_drag_grid);
    lv_obj_set_scrollable(s_drag_grid, false);
    /* And cut the scroll CHAIN at the tile. LVGL walks up from the pressed
     * object looking for a scrollable ancestor, and the moment it finds one it
     * starts scrolling and takes the press away — which it did after three
     * pixels of movement, leaving the drag handler watching a frozen finger.
     * Only for the duration: the rest of the time dragging a tile should scroll
     * the grid, which is what these flags are for. */
    lv_obj_set_scroll_chain_hor(cell, false);
    lv_obj_set_scroll_chain_ver(cell, false);
    /* And stop the gesture reaching the shell. Past 50 px of travel LVGL calls
     * the movement a gesture and bubbles it to the screen, where a downward
     * swipe opens the shade. Tile reordering owns the drag in every direction. */
    lv_obj_set_gesture_bubble(cell, false);

    lv_area_t ar;
    lv_obj_get_coords(cell, &ar);

    /* A copy on the top layer, so it draws over the grid and the bars. */
    s_drag_ghost = lv_obj_create(lv_layer_top());
    lv_obj_set_size(s_drag_ghost, lv_area_get_width(&ar), lv_area_get_height(&ar));
    lv_obj_set_pos(s_drag_ghost, ar.x1, ar.y1);
    lv_obj_set_style_bg_opa(s_drag_ghost, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_drag_ghost, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_drag_ghost, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(s_drag_ghost, false);
    lv_obj_set_clickable(s_drag_ghost, false);
    lv_obj_set_style_transform_scale(s_drag_ghost, 280, LV_PART_MAIN);  /* ~1.1x */
    lv_obj_set_style_opa(s_drag_ghost, LV_OPA_90, LV_PART_MAIN);

    /* Just the icon: carrying the label as well makes the ghost unwieldy. */
    lv_obj_t *src_icon = lv_obj_get_child(cell, 0);
    lv_obj_t *icon = lv_obj_create(s_drag_ghost);
    lv_obj_set_size(icon, s_icon_size, s_icon_size);
    lv_obj_align(icon, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_set_style_radius(icon, 24, LV_PART_MAIN);
    lv_obj_set_style_bg_color(icon, lv_obj_get_style_bg_color(src_icon, LV_PART_MAIN), LV_PART_MAIN);
    lv_obj_set_style_border_width(icon, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(icon, false);
    lv_obj_t *src_sym = lv_obj_get_child(src_icon, 0);
    lv_obj_t *sym = lv_label_create(icon);
    lv_label_set_text(sym, lv_label_get_text(src_sym));
    lv_obj_set_style_text_font(sym, &aether_icons_40, LV_PART_MAIN);
    lv_obj_set_style_transform_scale(sym, 288, LV_PART_MAIN);
    lv_obj_set_style_text_color(sym, lv_color_hex(OS_C_WHITE), LV_PART_MAIN);
    lv_obj_center(sym);

    /* The cell it came from becomes the gap. */
    lv_obj_set_style_opa(cell, LV_OPA_20, LV_PART_MAIN);
    os_haptic_click();
}

static void tile_pressing_cb(lv_event_t *e)
{
    (void)e;
    if (!s_drag_cell || !s_drag_ghost) {
        return;
    }
    lv_indev_t *indev = lv_indev_active();
    if (!indev) {
        return;
    }

    lv_point_t p;
    lv_indev_get_point(indev, &p);
    int32_t w = lv_obj_get_width(s_drag_ghost);
    int32_t h = lv_obj_get_height(s_drag_ghost);
    lv_obj_set_pos(s_drag_ghost, p.x - w / 2, p.y - h / 2);
    s_drag_moved = true;

    /* Whichever cell's centre the finger is nearest becomes the new slot. */
    uint32_t n = lv_obj_get_child_count(s_drag_grid);
    int32_t best = INT32_MAX;
    uint32_t best_i = 0;
    for (uint32_t i = 0; i < n; i++) {
        lv_obj_t *c = lv_obj_get_child(s_drag_grid, i);
        /* Only app cells participate in the stored order. */
        if (lv_obj_get_user_data(c) == NULL) {
            continue;
        }
        lv_area_t ar;
        lv_obj_get_coords(c, &ar);
        int32_t dx = (ar.x1 + ar.x2) / 2 - p.x;
        int32_t dy = (ar.y1 + ar.y2) / 2 - p.y;
        int32_t d = dx * dx + dy * dy;
        if (d < best) {
            best = d;
            best_i = i;
        }
    }
    if (lv_obj_get_index(s_drag_cell) != best_i) {
        lv_obj_move_to_index(s_drag_cell, (int32_t)best_i);
    }
}

static void tile_released_cb(lv_event_t *e)
{
    (void)e;
    if (s_drag_cell) {
        drag_commit();
    }
}

/* --- why a dimmed app will not open -------------------------------------
 *
 * A dimmed tile that does nothing when tapped leaves the user to guess.
 * Standing banners across the top of Home are the wrong shape: there whether
 * or not you have tried anything, listing apps you might not care about, and
 * costing a strip of the grid permanently.
 *
 * So: say it when it is asked, about the app that was asked about. Five
 * seconds, or a tap anywhere — including on the message, because the first
 * instinct on a phone-shaped thing is to tap what just appeared. */

static lv_obj_t *s_why;
static lv_timer_t *s_why_timer;

static void why_close(void)
{
    if (s_why_timer) {
        lv_timer_delete(s_why_timer);
        s_why_timer = NULL;
    }
    if (s_why) {
        os_modal_close();
        s_why = NULL;
    }
}
static void why_timeout(lv_timer_t *t)
{
    (void)t;
    why_close();
}
/* why_tap is gone: os_modal's scrim is the dismiss target now. */

static void why_show(const os_app_t *a)
{
    why_close();
    /* Airplane mode first: it is why every radio is off, and pointing at one
     * radio's switch would send the user to a tile that is itself blocked. */
    int reason;
    if (a->needs_sd && !board_sd_mounted()) {
        reason = T_WHY_SD;
    } else if (a->needs_gps && !svc_gnss_enabled()) {
        reason = T_WHY_GPS;
    } else if (a->needs_internet && !net_connected()) {
        reason = T_WHY_INTERNET;
    } else if (a->needs_radio && os_radio_any(a->needs_radio) && !os_radio_usable(a->needs_radio)) {
        reason = T_WHY_COPROC;
    } else if (os_airplane()) {
        reason = T_WHY_AIR;
    } else if (a->needs_radio == (OS_RADIO_RID | OS_RADIO_WIFI)) {
        reason = T_WHY_WIFI_OR_RID;
    } else if (a->needs_radio == (OS_RADIO_RID | OS_RADIO_BT)) {
        reason = T_WHY_BT_OR_RID;
    } else {
        reason = T_WHY_RID;
    }
    const char *msg = T(reason);

    /* os_modal owns the scrim, the card, the font and the teardown. It is on
     * the top layer for the same two reasons it always was: it covers the shade,
     * and a Home rebuild — which the SD and GPS pollers do — cannot delete it
     * mid-read. */
    lv_obj_t *card = os_modal_open(OS_MODAL_CENTRE);
    s_why = lv_obj_get_parent(card);        /* the scrim, for why_timeout() */

    lv_obj_t *title = lv_label_create(card);
    lv_label_set_text(title, os_app_name(a));
    lv_obj_set_style_text_color(title, lv_color_hex(OS_C_WHITE), LV_PART_MAIN);

    lv_obj_t *l = lv_label_create(card);
    lv_label_set_text(l, msg);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(l, LV_PCT(100));
    lv_obj_set_style_text_color(l, lv_color_hex(OS_C_DIM), LV_PART_MAIN);

    /* No lv_obj_set_style_text_font() calls here — the point is that
     * forgetting one is not possible. */

    s_why_timer = lv_timer_create(why_timeout, 5000, NULL);
    lv_timer_set_repeat_count(s_why_timer, 1);
}

static void gated_cb(lv_event_t *e)
{
    if (s_drag_moved) {
        s_drag_moved = false;
        return;
    }
    os_haptic_tick();
    why_show((const os_app_t *)lv_event_get_user_data(e));
}

static void tile_cb(lv_event_t *e)
{
    /* LVGL raises CLICKED on the release that ends a drag — press and release
     * landed on the same object, so the click machinery cannot tell. Without
     * this, arranging the Home would open whatever you just put down. */
    if (s_drag_moved) {
        s_drag_moved = false;
        return;
    }
    os_app_open((const char *)lv_event_get_user_data(e));
}

/* Shown when there is no card: the SD-backed apps are dimmed and unusable. */

/* Measure per row, not the longest label in the entire catalogue: one
 * two-line name must not waste an extra line on every other row. */
static int plan_pages(int cols, int max_rows, int avail_h, const int *labels, int *heights, int *indices)
{
    int page = 0;
    int used = 0;
    int rows = 0;
    for (int i = 0; i < s_order_n; i += cols) {
        int end = i + cols < s_order_n ? i + cols : s_order_n;
        int label_h = lv_font_get_line_height(&aether_font_20);
        for (int k = i; k < end; ++k) {
            if (labels[k] > label_h) {
                label_h = labels[k];
            }
        }
        int row_h = s_icon_size + s_icon_label_gap + label_h;
        if (used && (rows == max_rows || used + HOME_GAP_Y + row_h > avail_h)) {
            ++page;
            used = 0;
            rows = 0;
        }
        ++rows;
        used += (used ? HOME_GAP_Y : 0) + row_h;
        for (int k = i; k < end; ++k) {
            heights[k] = row_h;
            indices[k] = page;
        }
    }
    return page + 1;
}

static void build_home(lv_obj_t *root)
{
    s_building = true;
    lv_obj_update_layout(root);
    lv_obj_clean(root);
    s_pager = s_dots = NULL;
    s_root = root;
    lv_obj_set_style_bg_color(root, lv_color_hex(app_launcher_bg()), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(root, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    const bool wide = lv_obj_get_width(root) > lv_obj_get_height(root);
    lv_obj_set_style_pad_hor(root, wide ? OS_SAFE_CORNER : 0, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(root, 4, LV_PART_MAIN);
    s_icon_size = wide ? 104 : HOME_ICON;
    s_icon_label_gap = wide ? 4 : HOME_ICON_LABEL;
    s_gap_x = wide ? 12 : HOME_GAP_X;
    s_margin = wide ? 16 : HOME_MARGIN;
    lv_obj_set_style_pad_row(root, 4, LV_PART_MAIN);

    /* THE PAGER: one horizontal snap-scroller holding a grid per page.
     *
     * Horizontal swipes belong to paging. The shell has no global back gesture
     * and only handles downward swipes to open the shade. */
    s_pager = lv_obj_create(root);
    lv_obj_set_width(s_pager, LV_PCT(100));
    lv_obj_set_flex_grow(s_pager, 1);
    lv_obj_set_style_bg_opa(s_pager, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_pager, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_pager, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(s_pager, LV_FLEX_FLOW_ROW);
    /* CLICKABLE, so that it can be pressed at all. LVGL looks for the scroll
     * container by walking UP from the pressed object, and a press is only
     * ever given to a clickable one. With the pager unclickable, a finger that
     * landed between tiles -- or anywhere on a last page that holds one app --
     * was pressed on Home's root, which has no pager above it: nothing
     * scrolled, and with the former global back gesture the drag became a
     * rightward navigation gesture, which rebuilt Home on the same page. That was
     * "I can get to page two but not back": the way back starts in the gap. */
    lv_obj_set_clickable(s_pager, true);
    lv_obj_set_scroll_dir(s_pager, LV_DIR_HOR);
    lv_obj_set_scroll_snap_x(s_pager, LV_SCROLL_SNAP_CENTER);
    lv_obj_set_scrollbar_mode(s_pager, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_event_cb(s_pager, page_scrolled_cb, LV_EVENT_SCROLL_END, NULL);

    if (s_reset_anchor) {
        s_anchor[0] = '\0';
        s_reset_anchor = false;
    }
    order_load();
    s_drag_grid = NULL;

    lv_obj_update_layout(root);
    const int avail_w = lv_obj_get_content_width(s_pager) - 2 * s_margin;
    int cols = wide ? 8 : 4;
    while (cols > 1 && (avail_w - (cols - 1) * s_gap_x) / cols < s_icon_size) {
        --cols;
    }
    s_cell_w = (avail_w - (cols - 1) * s_gap_x) / cols;
    /* ONE LINE PER LABEL, IN BOTH ORIENTATIONS. A name wider than its cell
     * scrolls round rather than wrapping: sideways, wrapping a single long
     * word ("Actualizaciones", "Temporizador") across two lines clipped it,
     * where upright the marquee already read it whole. */
    int *label_heights = calloc((size_t)s_order_n + 1, sizeof *label_heights);
    int *cell_heights = calloc((size_t)s_order_n + 1, sizeof *cell_heights);
    int *page_indices = calloc((size_t)s_order_n + 1, sizeof *page_indices);
    if (!label_heights || !cell_heights || !page_indices) {
        free(label_heights);
        free(cell_heights);
        free(page_indices);
        s_building = false;
        return;
    }
    for (int i = 0; i < s_order_n; ++i) {
        label_heights[i] = lv_font_get_line_height(&aether_font_20);
    }
    const int max_rows = wide ? INT32_MAX : HOME_ROWS_TALL;
    int avail_h = lv_obj_get_content_height(s_pager) - 8;
    int pages = plan_pages(cols, max_rows, avail_h, label_heights, cell_heights, page_indices);
    if (pages > 1) {
        /* Indicators consume height too: measure again before placing apps. */
        build_dots(root, pages);
        lv_obj_update_layout(root);
        avail_h = lv_obj_get_content_height(s_pager) - 8;
        pages = plan_pages(cols, max_rows, avail_h, label_heights, cell_heights, page_indices);
        lv_obj_delete(s_dots);
        s_dots = NULL;
    }

    /* What a full page leaves over goes evenly between its rows and at both
     * ends, so the first and last rows keep clear of the bars. Every page gets
     * the same spacing, full or not. */
    const int row_h = s_icon_size + s_icon_label_gap + lv_font_get_line_height(&aether_font_20);
    const int rows = LV_CLAMP(1, (avail_h + HOME_GAP_Y) / (row_h + HOME_GAP_Y), max_rows);
    const int spare = LV_MAX(avail_h - rows * row_h, 0);
    s_gap_y = LV_MAX(spare / (rows + 1), HOME_GAP_Y);
    s_page_top = 4 + LV_MAX(spare - (rows - 1) * s_gap_y, 0) / 2;

    lv_obj_t *page = NULL;
    for (int i = 0; i < s_order_n; i++) {
        const os_app_t *a = s_order[i];
        if (i == 0 || page_indices[i] != page_indices[i - 1]) {
            page = new_page(s_pager);
        }

        lv_obj_t *cell = lv_obj_create(page);
        /* The id lives on the object, so the arrangement can be read straight
         * back out of the child order after a drag. */
        lv_obj_set_user_data(cell, (void *)a->id);
        lv_obj_set_size(cell, s_cell_w, cell_heights[i]);
        lv_obj_set_style_bg_opa(cell, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_border_width(cell, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_all(cell, 0, LV_PART_MAIN);
        lv_obj_set_flex_flow(cell, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(cell, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(cell, s_icon_label_gap, LV_PART_MAIN);
        lv_obj_set_scrollable(cell, false);
        bool gated = (a->needs_sd && !board_sd_mounted()) || (a->needs_gps && !svc_gnss_enabled()) ||
                     (a->needs_internet && !net_connected()) ||
                     (a->needs_radio && !os_radio_usable(a->needs_radio));
        if (gated) {
            lv_obj_set_style_opa(cell, LV_OPA_40, LV_PART_MAIN);
            /* Still tappable — it explains itself instead of opening. */
            lv_obj_add_event_cb(cell, gated_cb, LV_EVENT_CLICKED, (void *)a);
        } else {
            lv_obj_add_event_cb(cell, tile_cb, LV_EVENT_CLICKED, (void *)a->id);
        }

        /* Rearranging works on gated tiles too: not being able to move an icon
         * because the card is out would be baffling. */
        lv_obj_set_clickable(cell, true);
        lv_obj_add_event_cb(cell, tile_long_press_cb, LV_EVENT_LONG_PRESSED, NULL);
        lv_obj_add_event_cb(cell, tile_pressing_cb, LV_EVENT_PRESSING, NULL);
        lv_obj_add_event_cb(cell, tile_released_cb, LV_EVENT_RELEASED, NULL);
        lv_obj_add_event_cb(cell, tile_released_cb, LV_EVENT_PRESS_LOST, NULL);

        lv_obj_t *icon = lv_obj_create(cell);
        lv_obj_set_size(icon, s_icon_size, s_icon_size);
        lv_obj_set_style_radius(icon, 24, LV_PART_MAIN);
        lv_obj_set_style_bg_color(icon, lv_color_hex(a->color ? a->color : OS_C_LINE), LV_PART_MAIN);
        lv_obj_set_style_border_width(icon, 0, LV_PART_MAIN);
        lv_obj_set_clickable(icon, false);
        lv_obj_set_scrollable(icon, false);

        lv_obj_t *sym = os_glyph_create(icon, a->icon ? a->icon : LV_SYMBOL_DUMMY, a->icon_img, &aether_icons_40, OS_C_WHITE);
        lv_obj_set_style_transform_scale(sym, 288, LV_PART_MAIN);
        lv_obj_center(sym);

        lv_obj_t *label = lv_label_create(cell);
        lv_obj_set_width(label, LV_PCT(100));
        lv_obj_set_style_text_font(label, &aether_font_20, LV_PART_MAIN);
        lv_obj_set_style_text_letter_space(label, 0, LV_PART_MAIN);
        lv_obj_set_style_text_line_space(label, 0, LV_PART_MAIN);
        lv_label_set_text(label, os_app_name(a));
        os_label_scroll(label);
        lv_obj_set_height(label, lv_font_get_line_height(&aether_font_20));
        lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
        lv_obj_set_style_text_color(label, lv_color_hex(OS_C_TEXT), LV_PART_MAIN);
    }

    build_dots(root, pages);

    lv_obj_update_layout(root);
    for (int i = 0; i < s_order_n; ++i) {
        if (strcmp(s_order[i]->id, s_anchor) != 0) {
            continue;
        }
        lv_obj_scroll_to_view(lv_obj_get_child(s_pager, page_indices[i]), LV_ANIM_OFF);
        break;
    }
    free(label_heights);
    free(cell_heights);
    free(page_indices);
    page_dots_refresh();
    s_layout_w = lv_obj_get_width(root);
    s_layout_h = lv_obj_get_height(root);
    s_building = false;
}

static void remember_anchor(void)
{
    if (!s_pager) {
        return;
    }
    lv_obj_t *page = lv_obj_get_child(s_pager, page_current());
    lv_obj_t *cell = page ? lv_obj_get_child(page, 0) : NULL;
    const char *id = cell ? lv_obj_get_user_data(cell) : NULL;
    if (id) {
        snprintf(s_anchor, sizeof s_anchor, "%s", id);
    }
}

static void reflow_home(void *unused)
{
    (void)unused;
    s_layout_pending = false;
    if (!s_root) {
        return;
    }
    if (!s_force_reflow && lv_obj_get_width(s_root) == s_layout_w &&
        lv_obj_get_height(s_root) == s_layout_h) {
        return;
    }
    s_force_reflow = false;
    remember_anchor();
    if (s_drag_cell) {
        /* Destroying a held tile must not let the same finger press a new tile
         * in the rotated layout. Consume input until its physical release. */
        for (lv_indev_t *in = lv_indev_get_next(NULL); in; in = lv_indev_get_next(in)) {
            if (lv_indev_get_type(in) == LV_INDEV_TYPE_POINTER) {
                lv_indev_wait_release(in);
            }
        }
        s_drag_moved = false;
    }
    drag_end();
    build_home(s_root);
}

static void home_resized_cb(lv_event_t *e)
{
    (void)e;
    if (s_building || s_layout_pending) {
        return;
    }
    s_layout_pending = true;
    lv_async_call(reflow_home, NULL);
}

static void on_create(lv_obj_t *root)
{
    build_home(root);
    lv_obj_add_event_cb(root, home_resized_cb, LV_EVENT_SIZE_CHANGED, NULL);
}

static void on_destroy(void)
{
    remember_anchor();
    if (s_layout_pending) {
        lv_async_call_cancel(reflow_home, NULL);
    }
    s_layout_pending = false;
    s_force_reflow = false;
    why_close();
    if (s_drag_cell) {
        for (lv_indev_t *in = lv_indev_get_next(NULL); in; in = lv_indev_get_next(in)) {
            if (lv_indev_get_type(in) == LV_INDEV_TYPE_POINTER) {
                lv_indev_wait_release(in);
            }
        }
        s_drag_moved = false;
    }
    drag_end();   /* the ghost lives on lv_layer_top and outlives the root */
    s_root = NULL;
    s_pager = s_dots = NULL;
}

static const char *launcher_name(void)
{
    return "Aether";
}

static void on_home(void)
{
    s_reset_anchor = true;
}

static const os_app_t LAUNCHER_APP = {
    .id = "launcher",
    .name = launcher_name,
    .icon = AETHER_SYM_HOME,
    .on_create = on_create,
    .on_destroy = on_destroy,
    .on_home = on_home,
};

void app_launcher_register(void)
{
    os_app_register(&LAUNCHER_APP);
}
