/*
 * 2048 — slide numbered tiles, merge equal ones, reach 2048 (docs/apps/2048.md).
 * An external app: built from apps/2048/ and loaded from the microSD
 * (docs/apps/EXTERNAL-APPS.md), and the example game of the app SDK.
 *
 * The rules are g2048.c; this file is the screen. A swipe on the board is
 * LVGL's gesture, with bubbling stopped at the board (APP-PATTERN §4): left
 * to bubble, a downward swipe reaches the screen and opens the shade.
 *
 * The game is kept on the card in /sdcard/appdata/2048/game (os_appdata.h):
 * written when the app closes, when a game ends or starts, and every few
 * moves, not on every swipe.
 */
#include <stdio.h>
#include <string.h>

#include "aether/app.h"
#include "aether_font.h"
#include "esp_random.h"
#include "g2048.h"
#include "lvgl.h"
#include "os_appdata.h"
#include "os_haptic.h"
#include "os_i18n.h"
#include "os_metrics.h"

#include "2048_i18n_T.inc"

static const char *T(int id)
{
    const char *s = T_STR[os_i18n_lang()][id];
    return s ? s : T_STR[OS_LANG_EN][id];
}

#define SAVE_FILE   "game"
#define SAVE_EVERY  8 /* moves between saves while playing */
#define DIGITS_MAX  6 /* 131072 */

#define C_BOARD 0x1c232c
#define C_EMPTY 0x141a21
#define C_CARD  0x161b22
#define C_BTN   0x26303b
#define C_TEXT  0xe6edf3
#define C_DIM   0x9da7b3
#define C_DARK  0x1b1300
#define C_SCRIM 0x0e1116

/* Tile colours by exponent, 2 to 2048; larger tiles take the last. */
static const uint32_t TILE_BG[] = {
    C_EMPTY, 0x2b3440, 0x34404e, 0x1f6f5c, 0x1d9e75, 0x378add, 0x534ab7,
    0xd4537e, 0xd85a30, 0xba7517, 0xe2a227, 0xf5c542, 0xe6edf3,
};
#define TILE_COLOURS ((int)(sizeof TILE_BG / sizeof *TILE_BG))

/* ------------------------------------------------------------------ state */

static g2048_t s_game;
static g2048_t s_prev;      /* the position before the last move, for Undo */
static bool s_has_prev;
static int s_unsaved;       /* moves since the last save */

static lv_obj_t *s_root;
static lv_obj_t *s_board;
static lv_obj_t *s_tile[G2048_CELLS];
static lv_obj_t *s_num[G2048_CELLS];
static lv_obj_t *s_score;
static lv_obj_t *s_best;
static lv_obj_t *s_undo;
static lv_obj_t *s_overlay;
static const lv_font_t *s_font[DIGITS_MAX + 1]; /* by digit count, fitted to the tile */
static bool s_rebuild_pending;

static void build(void);

/* ------------------------------------------------------------ persistence */

static void save(void)
{
    uint8_t buf[G2048_SAVE_LEN];
    const size_t n = g2048_save(&s_game, buf, sizeof buf);
    if (n && os_appdata_write(SAVE_FILE, buf, n)) {
        s_unsaved = 0;
    }
}

static bool board_empty(const g2048_t *g)
{
    for (int i = 0; i < G2048_CELLS; i++) {
        if (g->cell[i]) {
            return false;
        }
    }
    return true;
}

static void new_game(void)
{
    g2048_clear(&s_game);
    g2048_spawn(&s_game, esp_random());
    g2048_spawn(&s_game, esp_random());
    s_has_prev = false;
}

static void load(void)
{
    memset(&s_game, 0, sizeof s_game);
    uint8_t buf[G2048_SAVE_LEN];
    const int n = os_appdata_read(SAVE_FILE, buf, sizeof buf);
    if (n <= 0 || !g2048_load(&s_game, buf, (size_t)n) || board_empty(&s_game)) {
        new_game();
    }
    s_has_prev = false;
}

/* ------------------------------------------------------------------ helpers */

static lv_obj_t *box(lv_obj_t *parent, uint32_t bg, int radius)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_set_style_bg_color(o, lv_color_hex(bg), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(o, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(o, radius, LV_PART_MAIN);
    lv_obj_set_style_pad_all(o, 0, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(o, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(o, false);
    return o;
}

static lv_obj_t *text(lv_obj_t *parent, const char *s, const lv_font_t *font, uint32_t colour)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, lv_color_hex(colour), LV_PART_MAIN);
    lv_label_set_text(l, s);
    return l;
}

static lv_obj_t *button(lv_obj_t *parent, const char *s, lv_event_cb_t cb)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_style_bg_color(b, lv_color_hex(C_BTN), LV_PART_MAIN);
    lv_obj_set_style_radius(b, 16, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_set_style_min_height(b, OS_ROW_MIN, LV_PART_MAIN);
    lv_obj_center(text(b, s, &aether_font_26, C_TEXT));
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    return b;
}

/* A score card: a caption over a number. Returns the number's label. */
static lv_obj_t *score_card(lv_obj_t *parent, const char *caption)
{
    lv_obj_t *c = box(parent, C_CARD, 16);
    lv_obj_set_clickable(c, false);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(c, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_ver(c, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_row(c, 0, LV_PART_MAIN);
    text(c, caption, &aether_font_20, C_DIM);
    return text(c, "0", &aether_font_32, C_TEXT);
}

/* For each digit count, the largest face whose widest number fits a tile.
 * Measured on a hidden label, once per layout, not per move. */
static void fit_fonts(int tile)
{
    static const lv_font_t *const FACES[] = {
        &aether_display_64, &aether_display_48, &aether_font_32, &aether_font_26, &aether_font_20,
    };
    static const char *const WIDEST[DIGITS_MAX + 1] = {"", "8", "64", "512", "8192", "65536", "131072"};
    const int room = tile - tile / 8;
    lv_obj_t *probe = lv_label_create(s_board);
    for (int d = 1; d <= DIGITS_MAX; d++) {
        s_font[d] = FACES[sizeof FACES / sizeof *FACES - 1];
        lv_label_set_text(probe, WIDEST[d]);
        for (size_t f = 0; f < sizeof FACES / sizeof *FACES; f++) {
            lv_obj_set_style_text_font(probe, FACES[f], LV_PART_MAIN);
            lv_obj_update_layout(probe);
            if (lv_obj_get_width(probe) <= room) {
                s_font[d] = FACES[f];
                break;
            }
        }
    }
    lv_obj_delete(probe);
}

/* ------------------------------------------------------------------ drawing */

static void show(void)
{
    char buf[12];
    for (int i = 0; i < G2048_CELLS; i++) {
        const uint8_t e = s_game.cell[i];
        lv_obj_set_style_bg_color(s_tile[i], lv_color_hex(TILE_BG[e < TILE_COLOURS ? e : TILE_COLOURS - 1]),
            LV_PART_MAIN);
        if (!e) {
            lv_label_set_text(s_num[i], "");
            continue;
        }
        const int n = snprintf(buf, sizeof buf, "%u", (unsigned)g2048_value(e));
        lv_obj_set_style_text_font(s_num[i], s_font[n > 0 && n <= DIGITS_MAX ? n : DIGITS_MAX], LV_PART_MAIN);
        lv_obj_set_style_text_color(s_num[i], lv_color_hex(e >= 10 ? C_DARK : 0xffffff), LV_PART_MAIN);
        lv_label_set_text(s_num[i], buf);
    }
    lv_label_set_text_fmt(s_score, "%u", (unsigned)s_game.score);
    lv_label_set_text_fmt(s_best, "%u", (unsigned)s_game.best);
    /* Undo with nothing to undo is dimmed, not LV_STATE_DISABLED: the theme
     * greys a disabled button lighter than an enabled one. Its callback
     * ignores the tap. The label inherits the opacity. */
    lv_obj_set_style_text_opa(s_undo, s_has_prev ? LV_OPA_COVER : LV_OPA_40, LV_PART_MAIN);
}

static void overlay_close(void)
{
    if (s_overlay) {
        lv_obj_delete(s_overlay);
        s_overlay = NULL;
    }
}

static void new_cb(lv_event_t *e)
{
    (void)e;
    overlay_close();
    new_game();
    save();
    show();
}

static void keep_cb(lv_event_t *e)
{
    (void)e;
    s_game.keep_going = true;
    overlay_close();
    save();
}

/* Over the board: why the game stopped, and what can be done. */
static void overlay_open(bool won)
{
    overlay_close();
    s_overlay = box(s_board, C_SCRIM, 16);
    lv_obj_set_style_bg_opa(s_overlay, LV_OPA_80, LV_PART_MAIN);
    lv_obj_set_size(s_overlay, lv_pct(100), lv_pct(100));
    lv_obj_set_flex_flow(s_overlay, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s_overlay, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_all(s_overlay, 24, LV_PART_MAIN);
    lv_obj_set_style_pad_row(s_overlay, OS_TOUCH_GAP, LV_PART_MAIN);
    lv_obj_t *title = text(s_overlay, T(won ? T_WIN : T_OVER), &aether_font_32, C_TEXT);
    lv_obj_set_style_text_align(title, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_set_width(title, lv_pct(100));
    lv_label_set_long_mode(title, LV_LABEL_LONG_WRAP);
    if (won) {
        lv_obj_set_width(button(s_overlay, T(T_KEEP), keep_cb), lv_pct(80));
    }
    lv_obj_set_width(button(s_overlay, T(T_NEW), new_cb), lv_pct(80));
}

/* ------------------------------------------------------------------- input */

static void swipe_cb(lv_event_t *e)
{
    if (s_overlay) {
        return;
    }
    const g2048_dir_t dir = (g2048_dir_t)(uintptr_t)lv_event_get_user_data(e);
    const g2048_t before = s_game;
    uint16_t merged = 0;
    if (!g2048_move(&s_game, dir, NULL, &merged)) {
        return;
    }
    s_prev = before;
    s_has_prev = true;
    g2048_spawn(&s_game, esp_random());
    if (merged) {
        os_haptic_click();
    }
    show();

    const bool won_now = s_game.won && !before.won;
    const bool over = !g2048_can_move(&s_game);
    if ((won_now && !s_game.keep_going) || over) {
        save();
        overlay_open(won_now && !over);
    } else if (++s_unsaved >= SAVE_EVERY) {
        save();
    }
}

static void undo_cb(lv_event_t *e)
{
    (void)e;
    if (!s_has_prev) {
        return;
    }
    const uint32_t best = s_game.best; /* a record stays a record */
    s_game = s_prev;
    s_game.best = best;
    s_has_prev = false;
    overlay_close();
    show();
}

/* ------------------------------------------------------------------ layout */

static void build_board(lv_obj_t *parent, int size)
{
    s_board = box(parent, C_BOARD, 16);
    lv_obj_set_size(s_board, size, size);
    /* The board takes its own swipes: stop them before the screen's shade
     * handler sees a downward one. */
    lv_obj_set_gesture_bubble(s_board, false);
    static const lv_event_code_t CODES[] = {
        LV_EVENT_GESTURE_LEFT, LV_EVENT_GESTURE_RIGHT, LV_EVENT_GESTURE_UP, LV_EVENT_GESTURE_DOWN};
    static const g2048_dir_t DIRS[] = {G2048_LEFT, G2048_RIGHT, G2048_UP, G2048_DOWN};
    for (int i = 0; i < 4; i++) {
        lv_obj_add_event_cb(s_board, swipe_cb, CODES[i], (void *)(uintptr_t)DIRS[i]);
    }

    const int gap = size / 36 > 8 ? size / 36 : 8;
    const int tile = (size - gap * (G2048_N + 1)) / G2048_N;
    const int inset = (size - tile * G2048_N - gap * (G2048_N - 1)) / 2;
    for (int i = 0; i < G2048_CELLS; i++) {
        s_tile[i] = box(s_board, C_EMPTY, tile / 10);
        lv_obj_set_clickable(s_tile[i], false);
        lv_obj_set_size(s_tile[i], tile, tile);
        lv_obj_set_pos(s_tile[i], inset + (i % G2048_N) * (tile + gap), inset + (i / G2048_N) * (tile + gap));
        s_num[i] = text(s_tile[i], "", &aether_display_64, 0xffffff);
        lv_obj_center(s_num[i]);
    }
    fit_fonts(tile);
}

static void build(void)
{
    s_overlay = NULL;
    lv_obj_clean(s_root);
    lv_obj_set_scrollable(s_root, false);
    lv_obj_update_layout(s_root);
    const int w = lv_obj_get_width(s_root);
    const int h = lv_obj_get_height(s_root);
    const bool wide = w > h;
    const int pad = wide ? 16 : 24;

    lv_obj_t *page = box(s_root, 0, 0);
    lv_obj_set_style_bg_opa(page, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_clickable(page, false);
    lv_obj_set_size(page, lv_pct(100), lv_pct(100));
    lv_obj_set_style_pad_all(page, pad, LV_PART_MAIN);
    lv_obj_set_style_pad_row(page, OS_TOUCH_GAP, LV_PART_MAIN);
    lv_obj_set_style_pad_column(page, OS_TOUCH_GAP, LV_PART_MAIN);
    lv_obj_set_flex_flow(page, wide ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(page, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    if (wide) {
        /* Board on the left, as tall as the screen allows; scores and the
         * two buttons in a column beside it. */
        const int size = h - 2 * pad;
        build_board(page, size);
        lv_obj_t *side = box(page, 0, 0);
        lv_obj_set_style_bg_opa(side, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_clickable(side, false);
        /* A fixed width, so the pair centres; wider buttons on a wide
         * panel would only be longer bars. */
        int side_w = w - size - 2 * pad - OS_TOUCH_GAP;
        if (side_w > 400) {
            side_w = 400;
        }
        lv_obj_set_size(side, side_w, size);
        lv_obj_set_flex_flow(side, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_row(side, OS_TOUCH_GAP, LV_PART_MAIN);
        lv_obj_t *row = box(side, 0, 0);
        lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_clickable(row, false);
        lv_obj_set_size(row, lv_pct(100), OS_TOUCH_COMFY);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_column(row, OS_TOUCH_GAP, LV_PART_MAIN);
        s_score = score_card(row, T(T_SCORE));
        lv_obj_set_flex_grow(lv_obj_get_parent(s_score), 1);
        lv_obj_set_height(lv_obj_get_parent(s_score), lv_pct(100));
        s_best = score_card(row, T(T_BEST));
        lv_obj_set_flex_grow(lv_obj_get_parent(s_best), 1);
        lv_obj_set_height(lv_obj_get_parent(s_best), lv_pct(100));
        lv_obj_t *hint = text(side, T(T_HINT), &aether_font_20, C_DIM);
        lv_obj_set_width(hint, lv_pct(100));
        lv_label_set_long_mode(hint, LV_LABEL_LONG_WRAP);
        lv_obj_set_flex_grow(hint, 1);
        s_undo = button(side, T(T_UNDO), undo_cb);
        lv_obj_set_width(s_undo, lv_pct(100));
        lv_obj_set_width(button(side, T(T_NEW), new_cb), lv_pct(100));
    } else {
        /* Scores over the board, the hint under it, Undo and New at the
         * bottom where the thumb is. */
        lv_obj_t *row = box(page, 0, 0);
        lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_clickable(row, false);
        lv_obj_set_size(row, lv_pct(100), OS_TOUCH_COMFY);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_column(row, OS_TOUCH_GAP, LV_PART_MAIN);
        s_score = score_card(row, T(T_SCORE));
        lv_obj_set_flex_grow(lv_obj_get_parent(s_score), 1);
        lv_obj_set_height(lv_obj_get_parent(s_score), lv_pct(100));
        s_best = score_card(row, T(T_BEST));
        lv_obj_set_flex_grow(lv_obj_get_parent(s_best), 1);
        lv_obj_set_height(lv_obj_get_parent(s_best), lv_pct(100));

        const int buttons = OS_ROW_MIN;
        const int hint = 40;
        int size = w - 2 * pad;
        const int room = h - 2 * pad - OS_TOUCH_COMFY - buttons - hint - 3 * OS_TOUCH_GAP;
        if (room < size) {
            size = room;
        }
        build_board(page, size);
        lv_obj_t *hl = text(page, T(T_HINT), &aether_font_20, C_DIM);
        lv_obj_set_style_text_align(hl, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
        lv_obj_set_width(hl, lv_pct(100));
        lv_label_set_long_mode(hl, LV_LABEL_LONG_WRAP);
        lv_obj_set_flex_grow(hl, 1);

        lv_obj_t *bar = box(page, 0, 0);
        lv_obj_set_style_bg_opa(bar, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_clickable(bar, false);
        lv_obj_set_size(bar, lv_pct(100), buttons);
        lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_column(bar, OS_TOUCH_GAP, LV_PART_MAIN);
        s_undo = button(bar, T(T_UNDO), undo_cb);
        lv_obj_set_flex_grow(s_undo, 1);
        lv_obj_set_flex_grow(button(bar, T(T_NEW), new_cb), 1);
    }
    show();
    if (s_game.won && !s_game.keep_going) {
        overlay_open(true);
    } else if (!g2048_can_move(&s_game)) {
        overlay_open(false);
    }
}

/* Rotating changes the layout, not just its proportions. Rebuilt after the
 * event, never inside it: widgets made from a SIZE_CHANGED handler can keep
 * the layout from settling (AGENTS.md, landmines). */
static void rebuild_async(void *arg)
{
    (void)arg;
    s_rebuild_pending = false;
    if (s_root) {
        build();
    }
}

static void on_resize(lv_event_t *e)
{
    (void)e;
    if (!s_rebuild_pending) {
        s_rebuild_pending = true;
        lv_async_call(rebuild_async, NULL);
    }
}

/* --------------------------------------------------------------- lifecycle */

static void on_create(lv_obj_t *root)
{
    s_root = root;
    s_unsaved = 0;
    s_rebuild_pending = false;
    load();
    build();
    lv_obj_add_event_cb(root, on_resize, LV_EVENT_SIZE_CHANGED, NULL);
}

static void on_destroy(void)
{
    if (s_rebuild_pending) {
        lv_async_call_cancel(rebuild_async, NULL);
        s_rebuild_pending = false;
    }
    save();
    s_root = NULL;
    s_board = NULL;
    s_overlay = NULL;
}

/* Its name, icon and colour are in apps/2048/manifest.json. */
static const aether_app_t APP = {
    .api = AETHER_API,
    .on_create = on_create,
    .on_destroy = on_destroy,
};
AETHER_APP(APP)
