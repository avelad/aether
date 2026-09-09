/*
 * Home / launcher — a springboard concept (iOS/Android style): a clock + date at
 * the top and a grid of app icon tiles below, over a user-customizable background
 * colour (stored in NVS, set from Settings). Tapping a tile opens the app.
 */
#include "aether_font.h"
#include "app_launcher.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "nvs.h"
#include "aether_icons.h"
#include "board.h"
#include "os_core.h"
#include "os_haptic.h"
#include "os_modal.h"
#include "os_i18n.h"
#include "os_time.h"
#include "svc_gnss.h"

#define HOME_BG_DEFAULT 0x0e1116

static lv_obj_t   *s_root;   /* live while the launcher is on screen */
static lv_obj_t   *s_clock;
static lv_obj_t   *s_date;
static lv_timer_t *s_timer;

uint32_t app_launcher_bg(void)
{
    uint32_t color = HOME_BG_DEFAULT;
    nvs_handle_t h;
    if (nvs_open("launcher", NVS_READONLY, &h) == ESP_OK) {
        int32_t v;
        if (nvs_get_i32(h, "bg", &v) == ESP_OK) color = (uint32_t)v;
        nvs_close(h);
    }
    return color;
}

void app_launcher_set_bg(uint32_t color)
{
    nvs_handle_t h;
    if (nvs_open("launcher", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_i32(h, "bg", (int32_t)color);
        nvs_commit(h);
        nvs_close(h);
    }
    /* Persisting alone left the swatch looking broken: the launcher only read
     * this in on_create, so nothing changed until it happened to be rebuilt.
     * Apply it now if it is alive. */
    if (s_root) lv_obj_set_style_bg_color(s_root, lv_color_hex(color), LV_PART_MAIN);
}

static void tick_cb(lv_timer_t *t)
{
    (void)t;
    char buf[24];
    os_time_clock(buf, sizeof(buf));
    lv_label_set_text(s_clock, buf);
    os_time_date(buf, sizeof(buf));
    lv_label_set_text(s_date, buf);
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
#define ORDER_MAX     32
#define ORDER_BUF     512

static const os_app_t *s_order[ORDER_MAX];
static int             s_order_n;

void app_launcher_reset_order(void)
{
    /* Drop the stored permutation; order_load() falls back to registration
     * order, which is the shipped grouping. The live list is rebuilt from that
     * the next time the home screen is created. */
    nvs_handle_t h;
    if (nvs_open("launcher", NVS_READWRITE, &h) == ESP_OK) {
        nvs_erase_key(h, "order");
        nvs_commit(h);
        nvs_close(h);
    }
    s_order_n = 0;
}

static void order_save(void)
{
    char buf[ORDER_BUF];
    buf[0] = '\0';
    for (int i = 0; i < s_order_n; i++) {
        if (buf[0]) strlcat(buf, ",", sizeof buf);
        strlcat(buf, s_order[i]->id, sizeof buf);
    }
    nvs_handle_t h;
    if (nvs_open("launcher", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_str(h, "order", buf);
    nvs_commit(h);
    nvs_close(h);
}

/* Where an app sits in registration order (the shipped grouping in app_main.c).
 * -1 for the launcher/unknown, which never happens for a registered app. */
static int reg_index(const os_app_t *a)
{
    for (int i = 0; i < os_app_count(); i++)
        if (os_app_at(i) == a) return i;
    return -1;
}

/* Build s_order: stored arrangement first, then anything new, then never the
 * launcher itself — it is Home, not a tile on it. */
static void order_load(void)
{
    s_order_n = 0;

    char buf[ORDER_BUF];
    size_t len = sizeof buf;
    nvs_handle_t h;
    bool have = false;
    if (nvs_open("launcher", NVS_READONLY, &h) == ESP_OK) {
        have = (nvs_get_str(h, "order", buf, &len) == ESP_OK);
        nvs_close(h);
    }

    if (have) {
        char *save = NULL;
        for (char *tok = strtok_r(buf, ",", &save); tok;
             tok = strtok_r(NULL, ",", &save)) {
            if (strcmp(tok, "launcher") == 0) continue;
            const os_app_t *a = os_app_find(tok);
            if (a && s_order_n < ORDER_MAX) s_order[s_order_n++] = a;
        }
    }

    /* NEW APPS SLOT INTO THEIR SHIPPED NEIGHBOURHOOD, not the end. A device
     * whose stored order predates an app (NFC ships between Wi-Fi and Settings,
     * but a saved arrangement from before it existed has neither) would append
     * the newcomer after everything, so NFC trailed Settings however the grid
     * was grouped. Insert each unseen app just after the last already-placed one
     * that precedes it in registration order -- Wi-Fi here -- so it lands where
     * the shipped grouping meant it to, while a user's own moves are untouched. */
    for (int i = 0; i < os_app_count() && s_order_n < ORDER_MAX; i++) {
        const os_app_t *a = os_app_at(i);
        if (strcmp(a->id, "launcher") == 0) continue;
        bool seen = false;
        for (int k = 0; k < s_order_n; k++) if (s_order[k] == a) { seen = true; break; }
        if (seen) continue;

        int pos = s_order_n;                 /* nothing precedes it: the end */
        for (int k = 0; k < s_order_n; k++) {
            const int ri = reg_index(s_order[k]);
            if (ri >= 0 && ri < i) pos = k + 1;
        }
        for (int k = s_order_n; k > pos; k--) s_order[k] = s_order[k - 1];
        s_order[pos] = a;
        s_order_n++;
    }

    /* HIDDEN, NOT DIMMED. A keyboard-gated app whose accessory is absent is
     * dropped from the order entirely -- its hardware is a board that is not
     * plugged in, and a dimmed icon for it is clutter. It comes back when the
     * accessory does, because gates_tick() rebuilds Home on the change. The
     * stored order still holds its place, so plugging the keyboard back in
     * returns the icon to where the user left it. */
    int w = 0;
    for (int i = 0; i < s_order_n; i++) {
        if (s_order[i]->needs_keyboard && !board_keyboard_present()) continue;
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
/* HOME, FROM UI-DESIGN §5. Four columns because APP-PATTERN §1 makes
 * registration order the home layout — "four calls make a row" — and three
 * would reshuffle every row in that file. Paging extends the contract rather
 * than replacing it: four per row, six rows, then a new page.
 *
 * The icon goes 66 -> 96 px, which is 5.3 mm -> 7.7 mm. It was the only thing
 * on Home a finger aims at and it was under §2's floor.
 *
 * The width works out: 4 x 104 = 416, plus three 20 px gaps is 476, in a 540 px
 * panel with §6's 32 px margins on both sides. Exactly. */
#define HOME_COLS    4
#define HOME_ROWS    6
#define HOME_SLOTS   (HOME_COLS * HOME_ROWS)
#define HOME_ICON    96
#define HOME_CELL_W  104
#define HOME_CELL_H  130
#define HOME_GAP     20
#define HOME_MARGIN  32

static lv_obj_t *s_pager;         /* the horizontal snap-scroller of pages */
static lv_obj_t *s_dots;          /* the page dots, or NULL with one page  */

/* One page: a 4-wide wrap grid that fills the pager and never scrolls itself in
 * portrait. Six rows of 130 plus five 20 px gaps is 880 px, which fits under
 * the clock on both panels; sideways it does not, so the page keeps its own
 * vertical scroll and the pager keeps the horizontal one. LVGL is happy to have
 * the two axes owned by different objects — it is the same axis on two objects
 * that fights, which is what APP-PATTERN §4 warns about. */
/* THE CLOCK IS FOUR CELLS, NOT A BAND ACROSS THE TOP.
 *
 * As a band it cost a full row of height in BOTH orientations, and sideways
 * that is most of the screen: four cells wide is what it actually needs, and
 * the five columns beside it sat empty. Four rather than any other number
 * because that is a whole row in portrait, so upright nothing moves -- the
 * clock keeps the top line to itself and the apps start under it, exactly as
 * before.
 *
 * It goes in the grid rather than above it, which means it takes four SLOTS on
 * the first page and none on the others. It carries no user_data, and that is
 * what keeps it out of the app order: order_from_dom() only counts children
 * whose id resolves to an app. */
static void add_clock_cell(lv_obj_t *page)
{
    lv_obj_t *cell = lv_obj_create(page);
    lv_obj_set_size(cell, HOME_CELL_W * 4 + HOME_GAP * 3, HOME_CELL_H);
    lv_obj_set_style_bg_opa(cell, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(cell, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(cell, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(cell, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(cell, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(cell, 6, LV_PART_MAIN);
    lv_obj_remove_flag(cell, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    s_clock = lv_label_create(cell);
    lv_obj_set_style_text_color(s_clock, lv_color_hex(0xffffff), LV_PART_MAIN);
    lv_obj_set_style_text_font(s_clock, &aether_display_48, LV_PART_MAIN);
    lv_label_set_text(s_clock, "--:--");

    s_date = lv_label_create(cell);
    lv_obj_set_style_text_color(s_date, lv_color_hex(0x9aa4b2), LV_PART_MAIN);
    /* Localized: the date carries weekday and month names. */
    lv_obj_set_style_text_font(s_date, &aether_font_16, LV_PART_MAIN);
    lv_label_set_text(s_date, "");
}

static lv_obj_t *new_page(lv_obj_t *pager)
{
    lv_obj_t *page = lv_obj_create(pager);
    lv_obj_set_size(page, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_opa(page, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(page, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(page, HOME_MARGIN, LV_PART_MAIN);   /* §6 */
    lv_obj_set_style_pad_top(page, HOME_GAP, LV_PART_MAIN);
    /* A row of names has to clear the navigation bar. It was 0, and sideways
     * the bottom row's labels sat under it. */
    lv_obj_set_style_pad_bottom(page, HOME_GAP, LV_PART_MAIN);
    lv_obj_set_style_pad_row(page, HOME_GAP, LV_PART_MAIN);
    lv_obj_set_style_pad_column(page, HOME_GAP, LV_PART_MAIN);
    lv_obj_set_flex_flow(page, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(page, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scroll_dir(page, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(page, LV_SCROLLBAR_MODE_OFF);
    lv_obj_remove_flag(page, LV_OBJ_FLAG_CLICKABLE);
    /* Do not let a vertical drag on a page turn into a horizontal page flick,
     * or the other way round. */
    lv_obj_remove_flag(page, LV_OBJ_FLAG_SCROLL_CHAIN_VER);
    return page;
}

/* Which page is centred, from the scroll position. Read rather than counted,
 * because a flick can cross two pages and a counter would drift. */
static int page_current(void)
{
    if (!s_pager) return 0;
    int32_t w = lv_obj_get_width(s_pager);
    if (w <= 0) return 0;
    return (int)((lv_obj_get_scroll_x(s_pager) + w / 2) / w);
}

static void page_dots_refresh(void)
{
    if (!s_dots) return;
    int cur = page_current();
    for (uint32_t i = 0; i < lv_obj_get_child_count(s_dots); i++) {
        lv_obj_t *d = lv_obj_get_child(s_dots, i);
        lv_obj_set_style_bg_color(d,
            lv_color_hex((int)i == cur ? 0xe6edf3 : 0x484f58), LV_PART_MAIN);
    }
}

static void page_scrolled_cb(lv_event_t *e) { (void)e; page_dots_refresh(); }

/* The dots, and ONLY when there is a second page. §5: "dots appear once there
 * is a second page" — a single dot under a single page is a control that says
 * nothing, and today's 21 apps fit on one page with three slots spare. */
static void build_dots(lv_obj_t *root, int pages)
{
    s_dots = NULL;
    if (pages < 2) return;

    lv_obj_t *row = lv_obj_create(root);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(row, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(row, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(row, 16, LV_PART_MAIN);   /* §6: `s` */
    lv_obj_set_style_pad_column(row, 12, LV_PART_MAIN);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_CLICKABLE);

    for (int i = 0; i < pages; i++) {
        lv_obj_t *d = lv_obj_create(row);
        lv_obj_set_size(d, 10, 10);
        lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, LV_PART_MAIN);
        lv_obj_set_style_border_width(d, 0, LV_PART_MAIN);
        lv_obj_remove_flag(d, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_remove_flag(d, LV_OBJ_FLAG_SCROLLABLE);
    }
    s_dots = row;
    page_dots_refresh();
}

static lv_obj_t *s_drag_cell;     /* the placeholder left in the grid  */
static lv_obj_t *s_drag_ghost;    /* what the finger carries           */
static lv_obj_t *s_drag_grid;
static bool      s_drag_moved;    /* suppress the click that ends a drag */
static bool      s_drag_grid_scrolled;

static void drag_end(void)
{
    if (s_drag_grid && s_drag_grid_scrolled)
        lv_obj_add_flag(s_drag_grid, LV_OBJ_FLAG_SCROLLABLE);
    if (s_drag_cell) {
        lv_obj_add_flag(s_drag_cell,
                        LV_OBJ_FLAG_SCROLL_CHAIN_HOR | LV_OBJ_FLAG_SCROLL_CHAIN_VER);
        lv_obj_add_flag(s_drag_cell, LV_OBJ_FLAG_GESTURE_BUBBLE);
    }
    if (s_drag_ghost) { lv_obj_delete(s_drag_ghost); s_drag_ghost = NULL; }
    if (s_drag_cell) {
        lv_obj_set_style_opa(s_drag_cell, LV_OPA_COVER, LV_PART_MAIN);
        s_drag_cell = NULL;
    }
    s_drag_grid = NULL;
}

static void drag_commit(void)
{
    if (!s_drag_grid) { drag_end(); return; }
    /* Read the arrangement back out of the tree: the children ARE the order.
     *
     * EVERY PAGE, not just the one the finger was on. This used to walk the
     * single grid, and with paging that would have saved 24 apps and silently
     * dropped the rest — the drop happens in NVS, so it survives a reboot and
     * looks like the apps were uninstalled. */
    int n = 0;
    for (uint32_t p = 0; s_pager && p < lv_obj_get_child_count(s_pager); p++) {
        lv_obj_t *page = lv_obj_get_child(s_pager, p);
        for (uint32_t i = 0; i < lv_obj_get_child_count(page) && n < ORDER_MAX; i++) {
            const char *id = lv_obj_get_user_data(lv_obj_get_child(page, i));
            const os_app_t *a = id ? os_app_find(id) : NULL;
            if (a) s_order[n++] = a;
        }
    }
    if (n) { s_order_n = n; order_save(); }
    drag_end();
}

static void tile_long_press_cb(lv_event_t *e)
{
    lv_obj_t *cell = lv_event_get_target(e);
    if (s_drag_cell) return;

    s_drag_cell = cell;
    s_drag_grid = lv_obj_get_parent(cell);
    s_drag_moved = false;

    /* Freeze the grid's own scrolling for the duration. The grid is scrollable,
     * and the moment the finger moved LVGL reinterpreted the press as a scroll
     * of the parent and took the press away from the tile — so the drag handler
     * saw the finger frozen at wherever it had first landed. */
    s_drag_grid_scrolled = lv_obj_has_flag(s_drag_grid, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(s_drag_grid, LV_OBJ_FLAG_SCROLLABLE);
    /* And cut the scroll CHAIN at the tile. LVGL walks up from the pressed
     * object looking for a scrollable ancestor, and the moment it finds one it
     * starts scrolling and takes the press away — which it did after three
     * pixels of movement, leaving the drag handler watching a frozen finger.
     * Only for the duration: the rest of the time dragging a tile should scroll
     * the grid, which is what these flags are for. */
    lv_obj_remove_flag(cell, LV_OBJ_FLAG_SCROLL_CHAIN_HOR | LV_OBJ_FLAG_SCROLL_CHAIN_VER);
    /* And stop the gesture reaching the shell. Past 50 px of travel LVGL calls
     * the movement a gesture and bubbles it to the screen, where os_core reads
     * rightward as "go back" — which on Home means os_app_home(), rebuilding the
     * launcher and destroying the tile mid-drag. Third time this flag has bitten:
     * Maps, the alarm rollers, and now this. */
    lv_obj_remove_flag(cell, LV_OBJ_FLAG_GESTURE_BUBBLE);

    lv_area_t ar;
    lv_obj_get_coords(cell, &ar);

    /* A copy on the top layer, so it draws over the grid and the bars. */
    s_drag_ghost = lv_obj_create(lv_layer_top());
    lv_obj_set_size(s_drag_ghost, lv_area_get_width(&ar), lv_area_get_height(&ar));
    lv_obj_set_pos(s_drag_ghost, ar.x1, ar.y1);
    lv_obj_set_style_bg_opa(s_drag_ghost, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_drag_ghost, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_drag_ghost, 0, LV_PART_MAIN);
    lv_obj_remove_flag(s_drag_ghost, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(s_drag_ghost, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_transform_scale(s_drag_ghost, 280, LV_PART_MAIN);  /* ~1.1x */
    lv_obj_set_style_opa(s_drag_ghost, LV_OPA_90, LV_PART_MAIN);

    /* Just the icon: carrying the label as well makes the ghost unwieldy. */
    lv_obj_t *src_icon = lv_obj_get_child(cell, 0);
    lv_obj_t *icon = lv_obj_create(s_drag_ghost);
    lv_obj_set_size(icon, 66, 66);
    lv_obj_align(icon, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_set_style_radius(icon, 18, LV_PART_MAIN);
    lv_obj_set_style_bg_color(icon,
        lv_obj_get_style_bg_color(src_icon, LV_PART_MAIN), LV_PART_MAIN);
    lv_obj_set_style_border_width(icon, 0, LV_PART_MAIN);
    lv_obj_remove_flag(icon, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *src_sym = lv_obj_get_child(src_icon, 0);
    lv_obj_t *sym = lv_label_create(icon);
    lv_label_set_text(sym, lv_label_get_text(src_sym));
    lv_obj_set_style_text_font(sym, &aether_icons_28, LV_PART_MAIN);
    lv_obj_set_style_text_color(sym, lv_color_hex(0xffffff), LV_PART_MAIN);
    lv_obj_center(sym);

    /* The cell it came from becomes the gap. */
    lv_obj_set_style_opa(cell, LV_OPA_20, LV_PART_MAIN);
    os_haptic_click();
}

static void tile_pressing_cb(lv_event_t *e)
{
    (void)e;
    if (!s_drag_cell || !s_drag_ghost) return;
    lv_indev_t *indev = lv_indev_active();
    if (!indev) return;

    lv_point_t p;
    lv_indev_get_point(indev, &p);
    int32_t w = lv_obj_get_width(s_drag_ghost), h = lv_obj_get_height(s_drag_ghost);
    lv_obj_set_pos(s_drag_ghost, p.x - w / 2, p.y - h / 2);
    s_drag_moved = true;

    /* Whichever cell's centre the finger is nearest becomes the new slot. */
    uint32_t n = lv_obj_get_child_count(s_drag_grid);
    int32_t best = INT32_MAX;
    uint32_t best_i = 0;
    for (uint32_t i = 0; i < n; i++) {
        lv_obj_t *c = lv_obj_get_child(s_drag_grid, i);
        /* The clock is a cell and is not a slot: dropping "onto" it would put
         * an app in front of it and leave the page laid out wrong until the
         * next rebuild. It is the only child with no id. */
        if (lv_obj_get_user_data(c) == NULL) continue;
        lv_area_t ar;
        lv_obj_get_coords(c, &ar);
        int32_t dx = (ar.x1 + ar.x2) / 2 - p.x;
        int32_t dy = (ar.y1 + ar.y2) / 2 - p.y;
        int32_t d = dx * dx + dy * dy;
        if (d < best) { best = d; best_i = i; }
    }
    if (lv_obj_get_index(s_drag_cell) != best_i)
        lv_obj_move_to_index(s_drag_cell, (int32_t)best_i);
}

static void tile_released_cb(lv_event_t *e)
{
    (void)e;
    if (s_drag_cell) drag_commit();
}

/* --- why a dimmed app will not open -------------------------------------
 *
 * A dimmed tile that does nothing when tapped leaves the user to guess. Two
 * standing banners across the top of Home used to carry this instead, which
 * was the wrong shape: they were there whether or not you had tried anything,
 * they listed apps you might not care about, they cost a strip of the grid
 * permanently, and there was never one for Remote ID at all.
 *
 * So: say it when it is asked, about the app that was asked about. Five
 * seconds, or a tap anywhere — including on the message, because the first
 * instinct on a phone-shaped thing is to tap what just appeared. */

static const char *const WHY_SD[OS_LANG_COUNT] = {
    [OS_LANG_EN] = "Needs a microSD card. Insert one and try again — this app keeps its files there.",
    [OS_LANG_ES] = "Necesita una tarjeta microSD. Inserta una y vuelve a intentarlo: esta app guarda ahí sus archivos.",
    [OS_LANG_FR] = "Nécessite une carte microSD. Insérez-en une et réessayez : cette app y garde ses fichiers.",
    [OS_LANG_DE] = "Benötigt eine microSD-Karte. Legen Sie eine ein und versuchen Sie es erneut — diese App speichert dort ihre Dateien.",
    [OS_LANG_IT] = "Richiede una scheda microSD. Inseriscine una e riprova: questa app vi conserva i suoi file.",
    [OS_LANG_PT] = "Precisa de um cartão microSD. Insira um e tente de novo — esta app guarda lá os seus ficheiros.",
};
static const char *const WHY_GPS[OS_LANG_COUNT] = {
    [OS_LANG_EN] = "The GNSS receiver is switched off. Turn it on in the control centre, or in Settings > GNSS.",
    [OS_LANG_ES] = "El receptor GNSS está desactivado. Actívalo en el centro de control o en Ajustes > GNSS.",
    [OS_LANG_FR] = "Le récepteur GNSS est désactivé. Activez-le dans le centre de contrôle ou dans Réglages > GNSS.",
    [OS_LANG_DE] = "Der GNSS-Empfänger ist ausgeschaltet. Schalten Sie ihn im Kontrollzentrum ein oder unter Einstellungen > GNSS.",
    [OS_LANG_IT] = "Il ricevitore GNSS è disattivato. Attivalo nel centro di controllo o in Impostazioni > GNSS.",
    [OS_LANG_PT] = "O recetor GNSS está desligado. Ligue-o no centro de controlo ou em Definições > GNSS.",
};
static const char *const WHY_AIR[OS_LANG_COUNT] = {
    [OS_LANG_EN] = "Airplane mode is on, so every transmitter is off. Turn it off in the control centre, or switch just the radio you need back on — the mode stays set.",
    [OS_LANG_ES] = "El modo avión está activado, así que todos los transmisores están apagados. Desactívalo en el centro de control, o vuelve a encender solo la radio que necesites: el modo sigue puesto.",
    [OS_LANG_FR] = "Le mode avion est activé : tous les émetteurs sont coupés. Désactivez-le dans le centre de contrôle, ou réactivez seulement la radio dont vous avez besoin — le mode reste actif.",
    [OS_LANG_DE] = "Der Flugmodus ist an, alle Sender sind aus. Schalten Sie ihn im Kontrollzentrum aus, oder nur das benötigte Funkmodul wieder ein — der Modus bleibt gesetzt.",
    [OS_LANG_IT] = "La modalità aereo è attiva, quindi tutti i trasmettitori sono spenti. Disattivala nel centro di controllo, o riaccendi solo la radio che ti serve: la modalità resta impostata.",
    [OS_LANG_PT] = "O modo avião está ligado, por isso todos os transmissores estão desligados. Desligue-o no centro de controlo, ou volte a ligar apenas a rádio de que precisa — o modo mantém-se.",
};
static const char *const WHY_WIFI_OR_RID[OS_LANG_COUNT] = {
    [OS_LANG_EN] = "Needs either the Remote ID receiver or Wi-Fi — both list networks, and either will do. Switch one on in the control centre.",
    [OS_LANG_ES] = "Necesita el receptor Remote ID o el Wi-Fi: ambos listan redes y cualquiera vale. Enciende uno en el centro de control.",
    [OS_LANG_FR] = "Nécessite le récepteur Remote ID ou le Wi-Fi : les deux listent les réseaux, l'un ou l'autre suffit. Activez-en un dans le centre de contrôle.",
    [OS_LANG_DE] = "Benötigt den Remote-ID-Empfänger oder WLAN — beide listen Netze auf, eines genügt. Schalten Sie eines im Kontrollzentrum ein.",
    [OS_LANG_IT] = "Richiede il ricevitore Remote ID o il Wi-Fi: entrambi elencano le reti, ne basta uno. Attivane uno nel centro di controllo.",
    [OS_LANG_PT] = "Precisa do recetor Remote ID ou do Wi-Fi — ambos listam redes, qualquer um serve. Ligue um no centro de controlo.",
};
static const char *const WHY_BT_OR_RID[OS_LANG_COUNT] = {
    [OS_LANG_EN] = "Needs the Bluetooth radio powered — either Bluetooth itself or the Remote ID receiver does that, and either will do. Switch one on in the control centre.",
    [OS_LANG_ES] = "Necesita la radio Bluetooth encendida: la enciende el propio Bluetooth o el receptor Remote ID, y cualquiera vale. Enciende uno en el centro de control.",
    [OS_LANG_FR] = "Nécessite la radio Bluetooth allumée — le Bluetooth lui-même ou le récepteur Remote ID l'allume, l'un ou l'autre suffit. Activez-en un dans le centre de contrôle.",
    [OS_LANG_DE] = "Benötigt eingeschaltetes Bluetooth-Funkmodul — das tun Bluetooth selbst oder der Remote-ID-Empfänger, eines genügt. Schalten Sie eines im Kontrollzentrum ein.",
    [OS_LANG_IT] = "Richiede la radio Bluetooth accesa: la accende il Bluetooth stesso o il ricevitore Remote ID, ne basta uno. Attivane uno nel centro di controllo.",
    [OS_LANG_PT] = "Precisa da rádio Bluetooth ligada — liga-a o próprio Bluetooth ou o recetor Remote ID, qualquer um serve. Ligue um no centro de controlo.",
};
static const char *const WHY_RID[OS_LANG_COUNT] = {
    [OS_LANG_EN] = "The Remote ID receiver is switched off, so nothing is listening for aircraft. Turn it on in the control centre, or in Settings > Background services.",
    [OS_LANG_ES] = "El receptor Remote ID está desactivado, así que nada está escuchando aeronaves. Actívalo en el centro de control o en Ajustes > Servicios en segundo plano.",
    [OS_LANG_FR] = "Le récepteur Remote ID est désactivé : rien n'écoute les aéronefs. Activez-le dans le centre de contrôle ou dans Réglages > Services en arrière-plan.",
    [OS_LANG_DE] = "Der Remote-ID-Empfänger ist ausgeschaltet, es hört also nichts auf Luftfahrzeuge. Schalten Sie ihn im Kontrollzentrum ein oder unter Einstellungen > Hintergrunddienste.",
    [OS_LANG_IT] = "Il ricevitore Remote ID è disattivato, quindi nulla è in ascolto degli aeromobili. Attivalo nel centro di controllo o in Impostazioni > Servizi in background.",
    [OS_LANG_PT] = "O recetor Remote ID está desligado, por isso nada está à escuta de aeronaves. Ligue-o no centro de controlo ou em Definições > Serviços em segundo plano.",
};

static lv_obj_t   *s_why;
static lv_timer_t *s_why_timer;

static void why_close(void)
{
    if (s_why_timer) { lv_timer_delete(s_why_timer); s_why_timer = NULL; }
    if (s_why) { os_modal_close(); s_why = NULL; }
}
static void why_timeout(lv_timer_t *t) { (void)t; why_close(); }
/* why_tap is gone: os_modal's scrim is the dismiss target now. */

static void why_show(const os_app_t *a)
{
    why_close();
    /* Airplane mode first: it is why every radio is off, and pointing at one
     * radio's switch would send the user to a tile that is itself blocked. */
    const char *const *tbl =
          a->needs_sd  && !board_sd_mounted()          ? WHY_SD
        : a->needs_gps && !svc_gnss_enabled()          ? WHY_GPS
        : os_airplane()                                ? WHY_AIR
        : a->needs_radio == (OS_RADIO_RID | OS_RADIO_WIFI) ? WHY_WIFI_OR_RID
        : a->needs_radio == (OS_RADIO_RID | OS_RADIO_BT)   ? WHY_BT_OR_RID
        : WHY_RID;
    const char *msg = tbl[os_i18n_lang()] ? tbl[os_i18n_lang()] : tbl[OS_LANG_EN];

    /* os_modal owns the scrim, the card, the font and the teardown. It is on
     * the top layer for the same two reasons it always was: it covers the shade,
     * and a Home rebuild — which the SD and GPS pollers do — cannot delete it
     * mid-read. */
    lv_obj_t *card = os_modal_open(OS_MODAL_CENTRE);
    s_why = lv_obj_get_parent(card);        /* the scrim, for why_timeout() */

    lv_obj_t *title = lv_label_create(card);
    lv_label_set_text(title, a->name());
    lv_obj_set_style_text_color(title, lv_color_hex(0xffffff), LV_PART_MAIN);

    lv_obj_t *l = lv_label_create(card);
    lv_label_set_text(l, msg);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(l, LV_PCT(100));
    lv_obj_set_style_text_color(l, lv_color_hex(0xadbac7), LV_PART_MAIN);

    /* Three lv_obj_set_style_text_font() calls went with the old version. Not a
     * saving — the point is that forgetting one is no longer possible. */

    s_why_timer = lv_timer_create(why_timeout, 5000, NULL);
    lv_timer_set_repeat_count(s_why_timer, 1);
}

static void gated_cb(lv_event_t *e)
{
    if (s_drag_moved) { s_drag_moved = false; return; }
    os_haptic_tick();
    why_show((const os_app_t *)lv_event_get_user_data(e));
}

static void tile_cb(lv_event_t *e)
{
    /* LVGL raises CLICKED on the release that ends a drag — press and release
     * landed on the same object, so the click machinery cannot tell. Without
     * this, arranging the Home would open whatever you just put down. */
    if (s_drag_moved) { s_drag_moved = false; return; }
    os_app_open((const char *)lv_event_get_user_data(e));
}

/* Shown when there is no card: the SD-backed apps are dimmed and unusable. */



static void on_create(lv_obj_t *root)
{
    s_root = root;
    lv_obj_set_style_bg_color(root, lv_color_hex(app_launcher_bg()), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(root, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    /* 12, not 44: the 44 held the clock clear of the status bar, and the clock
     * is inside the grid now with the page's own top gap under it. */
    lv_obj_set_style_pad_top(root, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 6, LV_PART_MAIN);

    /* THE PAGER: one horizontal snap-scroller holding a grid per page.
     *
     * §5 says the gesture is free, and that is what makes this viable at all.
     * A rightward flick on Home reaches os_view_pop() at depth 1, which just
     * rebuilds Home — it does nothing visible — and leftward does nothing at
     * all. Paging costs no gesture that anything else wanted. */
    s_pager = lv_obj_create(root);
    lv_obj_set_width(s_pager, LV_PCT(100));
    lv_obj_set_flex_grow(s_pager, 1);
    lv_obj_set_style_bg_opa(s_pager, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_pager, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_pager, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(s_pager, LV_FLEX_FLOW_ROW);
    lv_obj_remove_flag(s_pager, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_scroll_dir(s_pager, LV_DIR_HOR);
    lv_obj_set_scroll_snap_x(s_pager, LV_SCROLL_SNAP_CENTER);
    lv_obj_set_scrollbar_mode(s_pager, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_event_cb(s_pager, page_scrolled_cb, LV_EVENT_SCROLL_END, NULL);

    order_load();
    s_drag_grid = NULL;

    /* HOW MANY FIT, MEASURED -- not 4x6, which is only what fits in portrait.
     *
     * Sideways the page held its six rows and the last one's LABELS FELL OFF
     * THE BOTTOM: three rows of icons with two rows of names, and the third
     * name row under the navigation bar. The page has a vertical scroll for
     * exactly that case and it did not save it -- a scroll you have to
     * discover is not an answer to content that looks broken at rest.
     *
     * So a page holds what the page can show. The cell size is fixed (§2's
     * touch floor), the margins are §6's, and the rest is division. In
     * portrait this comes out at 4x6 and nothing moves; sideways it is 9x2 and
     * the overflow becomes a second page, which the pager already carries. */
    lv_obj_update_layout(root);
    const int avail_w = lv_obj_get_width(s_pager) - 2 * HOME_MARGIN;
    const int avail_h = lv_obj_get_height(s_pager) - 2 * HOME_GAP;
    int cols = (avail_w + HOME_GAP) / (HOME_CELL_W + HOME_GAP);
    int rows = (avail_h + HOME_GAP) / (HOME_CELL_H + HOME_GAP);
    if (cols < 1) cols = 1;
    if (rows < 1) rows = 1;
    const int slots = cols * rows;

    int pages = (s_order_n + 4 + slots - 1) / slots;
    if (pages < 1) pages = 1;

    /* Page one is four cells shorter, because the clock is in it. */
    const int CLOCK_CELLS = 4;
    lv_obj_t *page = NULL;
    int placed = 0, cap = 0;
    for (int i = 0; i < s_order_n; i++) {
        const os_app_t *a = s_order[i];

        if (page == NULL || placed == cap) {
            const bool first = (page == NULL);
            page = new_page(s_pager);
            cap = slots;
            placed = 0;
            if (first) {
                add_clock_cell(page);
                placed = CLOCK_CELLS < cap ? CLOCK_CELLS : cap - 1;
            }
        }
        placed++;

        lv_obj_t *cell = lv_obj_create(page);
        /* The id lives on the object, so the arrangement can be read straight
         * back out of the child order after a drag. */
        lv_obj_set_user_data(cell, (void *)a->id);
        lv_obj_set_size(cell, HOME_CELL_W, HOME_CELL_H);
        lv_obj_set_style_bg_opa(cell, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_border_width(cell, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_all(cell, 0, LV_PART_MAIN);
        lv_obj_set_flex_flow(cell, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(cell, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                              LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(cell, 8, LV_PART_MAIN);   /* §6: `xs` */
        lv_obj_remove_flag(cell, LV_OBJ_FLAG_SCROLLABLE);
        bool gated = (a->needs_sd && !board_sd_mounted()) ||
                     (a->needs_gps && !svc_gnss_enabled()) ||
                     (a->needs_radio && !os_radio_any(a->needs_radio));
        if (gated) {
            lv_obj_set_style_opa(cell, LV_OPA_40, LV_PART_MAIN);
            /* Still tappable — it explains itself instead of opening. */
            lv_obj_add_event_cb(cell, gated_cb, LV_EVENT_CLICKED, (void *)a);
        } else {
            lv_obj_add_event_cb(cell, tile_cb, LV_EVENT_CLICKED, (void *)a->id);
        }

        /* Rearranging works on gated tiles too: not being able to move an icon
         * because the card is out would be baffling. */
        lv_obj_add_flag(cell, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(cell, tile_long_press_cb, LV_EVENT_LONG_PRESSED, NULL);
        lv_obj_add_event_cb(cell, tile_pressing_cb, LV_EVENT_PRESSING, NULL);
        lv_obj_add_event_cb(cell, tile_released_cb, LV_EVENT_RELEASED, NULL);
        lv_obj_add_event_cb(cell, tile_released_cb, LV_EVENT_PRESS_LOST, NULL);

        lv_obj_t *icon = lv_obj_create(cell);
        lv_obj_set_size(icon, HOME_ICON, HOME_ICON);
        lv_obj_set_style_radius(icon, 22, LV_PART_MAIN);
        lv_obj_set_style_bg_color(icon, lv_color_hex(a->color ? a->color : 0x30363d),
                                  LV_PART_MAIN);
        lv_obj_set_style_border_width(icon, 0, LV_PART_MAIN);
        lv_obj_remove_flag(icon, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_remove_flag(icon, LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t *sym = lv_label_create(icon);
        lv_label_set_text(sym, a->icon ? a->icon : LV_SYMBOL_DUMMY);
        lv_obj_set_style_text_font(sym, &aether_icons_40, LV_PART_MAIN);
        lv_obj_set_style_text_color(sym, lv_color_hex(0xffffff), LV_PART_MAIN);
        lv_obj_center(sym);

        lv_obj_t *label = lv_label_create(cell);
        lv_label_set_text(label, a->name());
        /* Truncate rather than overflow. "Temporizador" is 100 px in a 96 px
         * tile and was spilling into its neighbour — invisible in English,
         * which is why nobody saw it. Six languages means the longest name
         * decides, and the longest name is not the one you are reading. */
        lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
        lv_obj_set_width(label, LV_PCT(100));
        /* One line, explicitly: LONG_DOT only ellipsizes when the height is
         * constrained, and with SIZE_CONTENT it wrapped instead — turning
         * "Temporizador" into "Temporizado / r" and shoving its row out of
         * alignment. Worse than the overflow it replaced. */
        lv_obj_set_style_text_font(label, &aether_font_20, LV_PART_MAIN);  /* §5 */
        lv_obj_set_height(label, lv_font_get_line_height(&aether_font_20));
        lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
        lv_obj_set_style_text_color(label, lv_color_hex(0xe6edf3), LV_PART_MAIN);
    }


    build_dots(root, pages);

    s_timer = lv_timer_create(tick_cb, 1000, NULL);
    tick_cb(NULL);
}

static void on_destroy(void)
{
    why_close();
    drag_end();   /* the ghost lives on lv_layer_top and outlives the root */
    if (s_timer != NULL) {
        lv_timer_delete(s_timer);
        s_timer = NULL;
    }
    s_root = NULL;
    s_clock = s_date = NULL;
    s_pager = s_dots = NULL;
}

static const char *launcher_name(void) { return "Aether"; }

static const os_app_t LAUNCHER_APP = {
    .id = "launcher",
    .name = launcher_name,
    .icon = AETHER_SYM_HOME,
    .on_create = on_create,
    .on_destroy = on_destroy,
};

void app_launcher_register(void) { os_app_register(&LAUNCHER_APP); }
