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

    for (int i = 0; i < os_app_count() && s_order_n < ORDER_MAX; i++) {
        const os_app_t *a = os_app_at(i);
        if (strcmp(a->id, "launcher") == 0) continue;
        bool seen = false;
        for (int k = 0; k < s_order_n; k++) if (s_order[k] == a) { seen = true; break; }
        if (!seen) s_order[s_order_n++] = a;
    }
}

/* --- dragging ---
 *
 * The cell stays in the flex layout and becomes the moving GAP; a ghost on the
 * top layer follows the finger. Reordering is lv_obj_move_to_index() on the
 * cell, which makes flex reflow the others around it — the gap travels without
 * anything having to compute a grid. */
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
    /* Read the arrangement back out of the tree: the children ARE the order. */
    int n = 0;
    for (uint32_t i = 0; i < lv_obj_get_child_count(s_drag_grid) && n < ORDER_MAX; i++) {
        const char *id = lv_obj_get_user_data(lv_obj_get_child(s_drag_grid, i));
        const os_app_t *a = id ? os_app_find(id) : NULL;
        if (a) s_order[n++] = a;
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

static void tile_cb(lv_event_t *e)
{
    /* LVGL raises CLICKED on the release that ends a drag — press and release
     * landed on the same object, so the click machinery cannot tell. Without
     * this, arranging the Home would open whatever you just put down. */
    if (s_drag_moved) { s_drag_moved = false; return; }
    os_app_open((const char *)lv_event_get_user_data(e));
}

/* Shown when there is no card: the SD-backed apps are dimmed and unusable. */
static const char *const NOSD[OS_LANG_COUNT] = {
    [OS_LANG_EN] = "No microSD — Files, Music, Recorder, Camera and Gallery are unavailable",
    [OS_LANG_ES] = "Sin microSD — Archivos, Música, Grabadora, Cámara y Galería no están disponibles",
    [OS_LANG_FR] = "Pas de microSD — Fichiers, Musique, Dictaphone, Appareil photo et Galerie indisponibles",
    [OS_LANG_DE] = "Keine microSD — Dateien, Musik, Rekorder, Kamera und Galerie nicht verfügbar",
    [OS_LANG_IT] = "Nessuna microSD — File, Musica, Registratore, Fotocamera e Galleria non disponibili",
    [OS_LANG_PT] = "Sem microSD — Ficheiros, Música, Gravador, Câmara e Galeria indisponíveis",
};

static const char *const NOGPS[OS_LANG_COUNT] = {
    [OS_LANG_EN] = "GPS is off — GPS Info and Maps are unavailable. Turn it on in the control centre.",
    [OS_LANG_ES] = "GPS desactivado — Info GPS y Mapas no están disponibles. Actívalo en el centro de control.",
    [OS_LANG_FR] = "GPS désactivé — Info GPS et Cartes indisponibles. Activez-le dans le centre de contrôle.",
    [OS_LANG_DE] = "GPS aus — GPS-Info und Karten nicht verfügbar. Im Kontrollzentrum einschalten.",
    [OS_LANG_IT] = "GPS disattivato — Info GPS e Mappe non disponibili. Attivalo nel centro di controllo.",
    [OS_LANG_PT] = "GPS desligado — Info GPS e Mapas indisponíveis. Ative-o no centro de controlo.",
};

static void banner(lv_obj_t *root, const char *const table[])
{
    const char *msg = table[os_i18n_lang()] ? table[os_i18n_lang()] : table[OS_LANG_EN];
    lv_obj_t *b = lv_obj_create(root);
    lv_obj_set_width(b, LV_PCT(92));
    lv_obj_set_height(b, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x3b2300), LV_PART_MAIN);
    lv_obj_set_style_border_color(b, lv_color_hex(0x8a5a00), LV_PART_MAIN);
    lv_obj_set_style_border_width(b, 1, LV_PART_MAIN);
    lv_obj_set_style_radius(b, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_all(b, 9, LV_PART_MAIN);
    lv_obj_set_style_pad_column(b, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(b, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(b, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *ic = lv_label_create(b);
    lv_label_set_text(ic, LV_SYMBOL_WARNING);
    lv_obj_set_style_text_color(ic, lv_color_hex(0xe3902b), LV_PART_MAIN);

    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, msg);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_flex_grow(l, 1);
    lv_obj_set_style_text_color(l, lv_color_hex(0xf0d9a8), LV_PART_MAIN);
}

static void on_create(lv_obj_t *root)
{
    s_root = root;
    lv_obj_set_style_bg_color(root, lv_color_hex(app_launcher_bg()), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(root, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_top(root, 44, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 6, LV_PART_MAIN);

    s_clock = lv_label_create(root);
    lv_obj_set_style_text_color(s_clock, lv_color_hex(0xffffff), LV_PART_MAIN);
    lv_obj_set_style_text_font(s_clock, &aether_display_48, LV_PART_MAIN);
    lv_label_set_text(s_clock, "--:--");

    s_date = lv_label_create(root);
    lv_obj_set_style_text_color(s_date, lv_color_hex(0x9aa4b2), LV_PART_MAIN);
    /* Localized: the date carries weekday and month names. */
    lv_obj_set_style_text_font(s_date, &aether_font_16, LV_PART_MAIN);
    lv_label_set_text(s_date, "");

    lv_obj_t *grid = lv_obj_create(root);
    lv_obj_set_width(grid, LV_PCT(100));
    lv_obj_set_flex_grow(grid, 1);
    lv_obj_set_style_bg_opa(grid, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(grid, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(grid, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_top(grid, 24, LV_PART_MAIN);
    lv_obj_set_style_pad_row(grid, 20, LV_PART_MAIN);
    lv_obj_set_style_pad_column(grid, 22, LV_PART_MAIN);

    order_load();
    s_drag_grid = NULL;
    for (int i = 0; i < s_order_n; i++) {
        const os_app_t *a = s_order[i];

        lv_obj_t *cell = lv_obj_create(grid);
        /* The id lives on the object, so the arrangement can be read straight
         * back out of the child order after a drag. */
        lv_obj_set_user_data(cell, (void *)a->id);
        lv_obj_set_size(cell, 96, 110);
        lv_obj_set_style_bg_opa(cell, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_border_width(cell, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_all(cell, 0, LV_PART_MAIN);
        lv_obj_set_flex_flow(cell, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(cell, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                              LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(cell, 7, LV_PART_MAIN);
        lv_obj_remove_flag(cell, LV_OBJ_FLAG_SCROLLABLE);
        bool gated = (a->needs_sd && !board_sd_mounted()) ||
                     (a->needs_gps && !svc_gnss_enabled()) ||
                     (a->needs_rid && !os_svc_enabled(OS_SVC_RID, OS_SVC_RID_DFLT));
        if (gated) lv_obj_set_style_opa(cell, LV_OPA_40, LV_PART_MAIN);
        else lv_obj_add_event_cb(cell, tile_cb, LV_EVENT_CLICKED, (void *)a->id);

        /* Rearranging works on gated tiles too: not being able to move an icon
         * because the card is out would be baffling. */
        lv_obj_add_flag(cell, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(cell, tile_long_press_cb, LV_EVENT_LONG_PRESSED, NULL);
        lv_obj_add_event_cb(cell, tile_pressing_cb, LV_EVENT_PRESSING, NULL);
        lv_obj_add_event_cb(cell, tile_released_cb, LV_EVENT_RELEASED, NULL);
        lv_obj_add_event_cb(cell, tile_released_cb, LV_EVENT_PRESS_LOST, NULL);

        lv_obj_t *icon = lv_obj_create(cell);
        lv_obj_set_size(icon, 66, 66);
        lv_obj_set_style_radius(icon, 18, LV_PART_MAIN);
        lv_obj_set_style_bg_color(icon, lv_color_hex(a->color ? a->color : 0x30363d),
                                  LV_PART_MAIN);
        lv_obj_set_style_border_width(icon, 0, LV_PART_MAIN);
        lv_obj_remove_flag(icon, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_remove_flag(icon, LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t *sym = lv_label_create(icon);
        lv_label_set_text(sym, a->icon ? a->icon : LV_SYMBOL_DUMMY);
        lv_obj_set_style_text_font(sym, &aether_icons_28, LV_PART_MAIN);
        lv_obj_set_style_text_color(sym, lv_color_hex(0xffffff), LV_PART_MAIN);
        lv_obj_center(sym);

        lv_obj_t *label = lv_label_create(cell);
        lv_label_set_text(label, a->name());
        lv_obj_set_style_text_color(label, lv_color_hex(0xe6edf3), LV_PART_MAIN);
    }

    if (!board_sd_mounted()) banner(root, NOSD);
    if (!svc_gnss_enabled()) banner(root, NOGPS);

    s_timer = lv_timer_create(tick_cb, 1000, NULL);
    tick_cb(NULL);
}

static void on_destroy(void)
{
    drag_end();   /* the ghost lives on lv_layer_top and outlives the root */
    if (s_timer != NULL) {
        lv_timer_delete(s_timer);
        s_timer = NULL;
    }
    s_root = NULL;
    s_clock = s_date = NULL;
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
