/*
 * Calendar — three levels, no events.
 *
 *   years  → a scrolling grid of 1900-2100
 *   year   → the twelve months of one year; swipe sideways to change year
 *   month  → one month, scrolling vertically through its neighbours without end
 *
 * Each level owns exactly one gesture axis, so nothing competes: the years grid
 * scrolls vertically, the year view swipes horizontally, and the month view
 * takes the vertical axis back for its continuous scroll (which is why its
 * arrows are up/down, not left/right).
 *
 * All date arithmetic lives in cal_dates — pure C, host-tested. This file only
 * decides what to draw.
 */
#include "app_calendar.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <dirent.h>

#include "aether_font.h"
#include "aether_icons.h"
#include "cal_dates.h"
#include "ical.h"
#include "os_confirm.h"
#include "os_input.h"
#include "svc_calendar.h"
#include "board.h"
#include "os_core.h"
#include "os_haptic.h"
#include "os_i18n.h"
#include "os_label.h"
#include "os_palette.h"
#include "os_ui.h"
#include "os_time.h"
#include "esp_attr.h"

/* --- i18n ------------------------------------------------------------- */

#include "app_calendar_i18n_T.inc"

static const char *T(int id)
{
    const char *s = T_STR[os_i18n_lang()][id];
    return s ? s : T_STR[OS_LANG_EN][id];
}

/* --- state ------------------------------------------------------------ */

typedef enum {
    LV_YEARS,
    LV_YEAR,
    LV_MONTH
} level_t;

#define WINDOW_MAX 9      /* month blocks kept alive in the scroller */
#define EDGE_PX    400     /* how close to an end before extending */

static level_t s_level = LV_MONTH;
static int s_year, s_month;          /* cursor */
static int s_sel_y, s_sel_m, s_sel_d;
static int s_today_y, s_today_m, s_today_d;

static lv_obj_t *s_root;
static lv_obj_t *s_title;
static lv_obj_t *s_up;               /* "go up a level" hint next to the title */
static lv_obj_t *s_body;
static lv_obj_t *s_panel;            /* the foot, grown: the selected day */
#define DAY_MAX 32
static ical_event_t s_day[DAY_MAX];
static int s_nday;
static lv_obj_t *s_scroller;         /* month level only */
static int s_win_y[WINDOW_MAX], s_win_m[WINDOW_MAX];
static int s_win_n;
static bool s_busy;                  /* re-entrancy guard for the scroll fixups */
static bool s_was_landscape;
/* The calendar as it was when this screen was last drawn. */
static uint32_t s_seen_rev;

static const int32_t COL7[] = {LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_FR(1),
    LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_TEMPLATE_LAST};
/* One row, for the weekday header. It used ROW6 -- six equal rows inside a
 * 24 px strip -- so each was 4 px and the letters were sliced in half. */
static const int32_t ROW1[] = {LV_GRID_FR(1), LV_GRID_TEMPLATE_LAST};

static const int32_t ROW6[] = {LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_FR(1),
    LV_GRID_FR(1), LV_GRID_TEMPLATE_LAST};

/* The MONTH view's rows, in pixels rather than fractions — UI-DESIGN §2.
 *
 * 88 px is the floor, and a day has to meet it: picking a date is what this app
 * is for and there is no other way to do it, so §2's exemption does not apply.
 *
 * WIDTH CANNOT MEET IT, AND THAT IS ARITHMETIC. Seven columns at 88 px is 616
 * px on a 540 px panel. A week has seven days and the panel is the width it is,
 * so the cell is 69 x 88: short on one axis, and as close as the geometry
 * allows. §2 records this rather than pretending it is a bug someone will fix.
 *
 * Fixed rather than FR(1) for a second reason. The height was `rows * 46` while
 * the descriptor always split it six ways, so a four-week month drew 30 px days
 * and left 64 px of empty grid underneath — every month a different day size.
 * A fixed row makes the block `rows * 88` and every day the same. */
#define DAY_ROW 88
static const int32_t ROW6_DAY[] = {
    DAY_ROW, DAY_ROW, DAY_ROW, DAY_ROW, DAY_ROW, DAY_ROW, LV_GRID_TEMPLATE_LAST};

static void build(void);
static void refresh_panel(void);
static lv_obj_t *cap(lv_obj_t *p, const char *t, uint32_t c);
static svc_cal_err_t s_err;   /* what the last write had to say */
static void day_dot(lv_obj_t *cell, int y, int m, int d);

static bool landscape(void)
{
    return lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL);
}

static void read_today(void)
{
    /* localtime_r is already zone-correct: os_time applied the POSIX TZ at
     * boot, and it restored the clock from the RTC before any app ran. */
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    s_today_y = tm.tm_year + 1900;
    s_today_m = tm.tm_mon + 1;
    s_today_d = tm.tm_mday;
}

/* --- small builders --------------------------------------------------- */

static lv_obj_t *plain(lv_obj_t *parent)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(o, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(o, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(o, false);
    return o;
}

/* STRETCHED TO THE COLUMN, WITH THE TEXT CENTRED INSIDE IT -- not a label
 * sized to its own text and centred in the column.
 *
 * The two look identical until the text is wider than the column, and in the
 * year view it is: three months across the panel leave each mini-month 176 px,
 * so a column is 25 px, and a centred label that wants 26 hangs a pixel over
 * each side. The last column hangs over the edge of the month box, which clips
 * it -- every date in the seventh column was sliced down its middle, on the
 * device and in the simulator alike.
 *
 * Stretching makes the label exactly the column, so there is nothing to hang
 * over: text that does not fit is centred and trimmed symmetrically instead of
 * losing one side. */
static lv_obj_t *day_cell(lv_obj_t *grid, int col, int row, const char *txt)
{
    lv_obj_t *l = lv_label_create(grid);
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_set_grid_cell(l, LV_GRID_ALIGN_STRETCH, col, 1, LV_GRID_ALIGN_CENTER, row, 1);
    return l;
}

/* A TAPPABLE day. The grid square carries the tap; the number sits centred
 * inside it and is what gets returned, because mark_cell() and day_dot() style
 * the NUMBER, not the cell — today's circle is drawn around the digits, and
 * stretching it would turn it into a 77 px disc.
 *
 * With the click handler on the label itself, sized to its own text, the 1st
 * of the month would be a 9 x 21 px target — 0.7 mm across, against a
 * fingertip of 8 to 10 — and the ~68 px of cell around every date would do
 * nothing at all.
 *
 * --audit-touch checks this, and no screenshot can: APP-PATTERN §8, on a desk
 * the panel is three times its real size and every target looks comfortable. */
static void day_tap_guard(lv_event_t *e)
{
    if (os_ui_was_drag()) {
        lv_event_stop_processing(e);
    }
}

static lv_obj_t *day_hit(lv_obj_t *grid, int col, int row, const char *txt, lv_event_cb_t cb, void *data)
{
    lv_obj_t *pad = lv_obj_create(grid);
    lv_obj_remove_style_all(pad);
    lv_obj_set_grid_cell(pad, LV_GRID_ALIGN_STRETCH, col, 1, LV_GRID_ALIGN_STRETCH, row, 1);
    lv_obj_set_scrollable(pad, false);
    lv_obj_set_clickable(pad, true);
    /* A DAY IS PICKED BY A TAP, NOT BY A FLICK PAST IT. The month scrolls, and
     * these cells move with it, so LVGL cannot always tell the release that
     * ends a scroll from one that ends a tap -- scrolling the month selected
     * whatever day the finger lifted from, haptic tick and all, and the panel
     * below followed it. */
    lv_obj_add_event_cb(pad, day_tap_guard, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(pad, cb, LV_EVENT_CLICKED, data);

    lv_obj_t *l = lv_label_create(pad);
    lv_label_set_text(l, txt);
    lv_obj_center(l);
    return l;
}

static void mark_cell(lv_obj_t *l, uint32_t bg, uint32_t fg, int pad)
{
    lv_obj_set_style_bg_color(l, lv_color_hex(bg), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(l, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, lv_color_hex(fg), LV_PART_MAIN);
    lv_obj_set_style_radius(l, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_pad_all(l, pad, LV_PART_MAIN);
}

/* --- level 1: years --------------------------------------------------- */

static void pick_year(lv_event_t *ev)
{
    os_haptic_click();
    s_year = (int)(intptr_t)lv_event_get_user_data(ev);
    s_level = LV_YEAR;
    build();
}

static void build_years(void)
{
    int cols = landscape() ? 8 : 4;

    lv_obj_t *grid = lv_obj_create(s_body);
    lv_obj_set_size(grid, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_opa(grid, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(grid, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(grid, 2, LV_PART_MAIN);
    lv_obj_set_style_pad_row(grid, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_column(grid, 6, LV_PART_MAIN);
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_scroll_dir(grid, LV_DIR_VER);

    lv_obj_t *current = NULL;
    for (int y = CAL_YEAR_MIN; y <= CAL_YEAR_MAX; y++) {
        lv_obj_t *b = lv_button_create(grid);
        lv_obj_set_width(b, LV_PCT(cols == 4 ? 23 : 11));
        lv_obj_set_height(b, 46);
        lv_obj_set_style_radius(b, 9, LV_PART_MAIN);
        lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_all(b, 0, LV_PART_MAIN);
        bool now = (y == s_today_y);
        lv_obj_set_style_bg_color(b, lv_color_hex(now ? OS_C_BAD_FILL : OS_C_CARD), LV_PART_MAIN);
        lv_obj_add_event_cb(b, pick_year, LV_EVENT_CLICKED, (void *)(intptr_t)y);

        lv_obj_t *l = lv_label_create(b);
        lv_label_set_text_fmt(l, "%d", y);
        lv_obj_set_style_text_color(l, lv_color_hex(now ? OS_C_WHITE : OS_C_TEXT), LV_PART_MAIN);
        lv_obj_center(l);
        if (y == s_year) {
            current = b;
        }
    }

    /* Open on the year the user came from, not on 1900. */
    if (current) {
        lv_obj_update_layout(grid);
        lv_obj_scroll_to_view(current, LV_ANIM_OFF);
    }
}

/* --- level 2: one year, twelve months --------------------------------- */

static void pick_month(lv_event_t *ev)
{
    os_haptic_click();
    int v = (int)(intptr_t)lv_event_get_user_data(ev);
    s_year = v / 100;
    s_month = v % 100;
    s_level = LV_MONTH;
    build();
}

static void mini_month(lv_obj_t *parent, int y, int m, int week_start)
{
    lv_obj_t *box = lv_button_create(parent);
    lv_obj_set_flex_grow(box, 1);
    lv_obj_set_height(box, LV_PCT(100));
    lv_obj_set_style_bg_opa(box, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(box, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(box, 1, LV_PART_MAIN);
    lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
    lv_obj_add_event_cb(box, pick_month, LV_EVENT_CLICKED, (void *)(intptr_t)(y * 100 + m));

    lv_obj_t *name = lv_label_create(box);
    lv_label_set_text(name, os_time_month_name(m));
    lv_obj_set_style_text_color(name, lv_color_hex(OS_C_LINK), LV_PART_MAIN);
    lv_obj_set_style_text_font(name, &aether_font_20, LV_PART_MAIN);

    /* THE CELL IS 25 PX WIDE AND THE BODY FONT IS NOT.
     *
     * Three months across a 568 px panel leaves each mini-month 176 px, so a
     * seven-column grid gives 25 px a day. At the inherited body size a
     * two-digit number is about 29 px: every date from the tenth onward ran
     * into its neighbour, and the last column of December was sliced off by
     * the edge of the screen. The arithmetic was always going to do that; it
     * only became visible on a panel.
     *
     * Caption size fits with room to spare, and a year at a glance is not
     * prose -- nobody reads these, they look for one. */
    lv_obj_t *g = plain(box);
    lv_obj_set_width(g, LV_PCT(100));
    lv_obj_set_flex_grow(g, 1);
    lv_obj_set_style_text_font(g, &aether_font_16, LV_PART_MAIN);
    /* NO GAPS BETWEEN THE COLUMNS, which is where the width had gone.
     *
     * The grid is 177 px and holds seven days, so a column should be 25. It
     * was 16: the theme's default padding put ten pixels between every pair,
     * six gaps, sixty pixels of a hundred and seventy-seven spent on air. A
     * two-digit date at caption size needs 18, so every one of them was wider
     * than its column -- centred, they hung over both sides, and the seventh
     * was clipped by the edge of the month.
     *
     * Measured rather than guessed: box=179 grid=177 label=16, "30"=18 px. */
    lv_obj_set_style_pad_column(g, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_row(g, 0, LV_PART_MAIN);
    lv_obj_set_grid_dsc_array(g, COL7, ROW6);
    lv_obj_set_layout(g, LV_LAYOUT_GRID);

    int off = cal_month_offset(y, m, week_start);
    int days = cal_days_in_month(y, m);
    for (int d = 1; d <= days; d++) {
        int idx = off + d - 1;
        /* 4 bytes is plenty for 1-31, but the compiler cannot prove d's range
         * from here, and -Werror=format-truncation is on. */
        char t[12];
        snprintf(t, sizeof t, "%d", d);
        lv_obj_t *c = day_cell(g, idx % 7, idx / 7, t);
        lv_obj_set_style_text_color(c, lv_color_hex(OS_C_TEXT), LV_PART_MAIN);
        lv_obj_set_style_text_font(c, &aether_font_16, LV_PART_MAIN);
        if (y == s_today_y && m == s_today_m && d == s_today_d) {
            mark_cell(c, OS_C_BAD_FILL, OS_C_WHITE, 2);
        }
    }
}

static void build_year(void)
{
    int week_start = os_time_week_start();
    int cols = landscape() ? 6 : 3;
    int rows = 12 / cols;

    lv_obj_t *col = plain(s_body);
    lv_obj_set_size(col, LV_PCT(100), LV_PCT(100));
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(col, 8, LV_PART_MAIN);

    for (int r = 0; r < rows; r++) {
        lv_obj_t *row = plain(col);
        lv_obj_set_width(row, LV_PCT(100));
        lv_obj_set_flex_grow(row, 1);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_column(row, 6, LV_PART_MAIN);
        for (int c = 0; c < cols; c++) {
            mini_month(row, s_year, r * cols + c + 1, week_start);
        }
    }
}

/* --- level 3: months, scrolling without end --------------------------- */

/* The footer is the whole reason a day is tappable: with no day view, it is
 * where the selected date explains itself. */
static void pick_day(lv_event_t *ev)
{
    int v = (int)(intptr_t)lv_event_get_user_data(ev);
    os_haptic_tick();
    s_sel_y = v / 10000;
    s_sel_m = (v / 100) % 100;
    s_sel_d = v % 100;
    refresh_panel();
}

/* One month block: its name, then its grid. Returns the block. */
static lv_obj_t *month_block(lv_obj_t *parent, int y, int m, uint32_t index)
{
    int week_start = os_time_week_start();
    int rows = cal_month_rows(y, m, week_start);

    lv_obj_t *blk = plain(parent);
    lv_obj_set_width(blk, LV_PCT(100));
    lv_obj_set_height(blk, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(blk, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_bottom(blk, 10, LV_PART_MAIN);
    lv_obj_move_to_index(blk, (int32_t)index);

    lv_obj_t *hdr = lv_label_create(blk);
    lv_label_set_text_fmt(hdr, "%s %d", os_time_month_name(m), y);
    lv_obj_set_style_text_color(hdr, lv_color_hex(OS_C_LINK), LV_PART_MAIN);
    lv_obj_set_style_pad_bottom(hdr, 4, LV_PART_MAIN);

    lv_obj_t *g = plain(blk);
    lv_obj_set_width(g, LV_PCT(100));
    lv_obj_set_height(g, rows * DAY_ROW);
    /* NO GAPS BETWEEN CELLS, and this line is load-bearing. `pad_all` does not
     * touch `pad_row`/`pad_column` — in a grid those are the gutters — and the
     * theme supplies its own. With FR rows that was invisible, because LVGL
     * subtracts the gutters and then divides what is left. With rows fixed at
     * 88 the arithmetic runs the other way: six rows plus five gutters no
     * longer fit in `rows * DAY_ROW`, and the last row is clipped. August 2026
     * lost its 31st, which is exactly the kind of thing a screenshot catches
     * and a passing build does not.
     *
     * Zero is also the right answer on its own terms: gutters are dead pixels
     * between two targets, and §2 wants the cells to tile. */
    lv_obj_set_style_pad_row(g, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_column(g, 0, LV_PART_MAIN);
    /* The descriptor is 6 rows long; a 4- or 5-row month leaves the tail empty,
     * and the explicit height above keeps the block honest so the scroll fixups
     * can trust it. With DAY_ROW fixed, height and rows finally agree. */
    lv_obj_set_grid_dsc_array(g, COL7, ROW6_DAY);
    lv_obj_set_layout(g, LV_LAYOUT_GRID);

    int off = cal_month_offset(y, m, week_start);
    int days = cal_days_in_month(y, m);
    for (int d = 1; d <= days; d++) {
        int idx = off + d - 1;
        /* 4 bytes is plenty for 1-31, but the compiler cannot prove d's range
         * from here, and -Werror=format-truncation is on. */
        char t[12];
        snprintf(t, sizeof t, "%d", d);
        lv_obj_t *c = day_hit(g, idx % 7, idx / 7, t, pick_day, (void *)(intptr_t)(y * 10000 + m * 100 + d));
        lv_obj_set_style_text_color(c, lv_color_hex(OS_C_TEXT), LV_PART_MAIN);
        if (y == s_today_y && m == s_today_m && d == s_today_d) {
            mark_cell(c, OS_C_BAD_FILL, OS_C_WHITE, 6);
        } else if (y == s_sel_y && m == s_sel_m && d == s_sel_d) {
            mark_cell(c, OS_C_BLUE_DIM, OS_C_WHITE, 6);
        }
        day_dot(c, y, m, d);
    }
    return blk;
}

/* Extend the window at one end and drop the far one, correcting the scroll
 * offset by exactly the height moved. Getting that correction wrong is what
 * makes a continuous scroller judder, so both directions do it explicitly. */
static void extend(bool downwards)
{
    if (s_busy || !s_scroller || s_win_n == 0) {
        return;
    }
    s_busy = true;

    if (downwards) {
        int y = s_win_y[s_win_n - 1];
        int m = s_win_m[s_win_n - 1];
        if (cal_add_months(&y, &m, 1)) {
            /* Trim BEFORE appending. Growing first and trimming after wrote
             * s_win_y[WINDOW_MAX] -- one past the end -- which is what was
             * crashing the scroll. */
            if (s_win_n == WINDOW_MAX) {
                lv_obj_t *first = lv_obj_get_child(s_scroller, 0);
                if (first) {
                    lv_obj_update_layout(s_scroller);
                    int32_t h = lv_obj_get_height(first);
                    lv_obj_delete(first);
                    /* Content above vanished, so everything slid up by h. */
                    lv_obj_scroll_by(s_scroller, 0, h, LV_ANIM_OFF);
                }
                memmove(s_win_y, s_win_y + 1, sizeof(int) * (size_t)(WINDOW_MAX - 1));
                memmove(s_win_m, s_win_m + 1, sizeof(int) * (size_t)(WINDOW_MAX - 1));
                s_win_n--;
            }
            month_block(s_scroller, y, m, (uint32_t)s_win_n);
            s_win_y[s_win_n] = y;
            s_win_m[s_win_n] = m;
            s_win_n++;
        }
    } else {
        int y = s_win_y[0];
        int m = s_win_m[0];
        if (cal_add_months(&y, &m, -1)) {
            /* Same ordering rule: make room, then insert. Dropping from the
             * bottom moves nothing visible, so no scroll fixup is needed. */
            if (s_win_n == WINDOW_MAX) {
                lv_obj_t *last = lv_obj_get_child(s_scroller, s_win_n - 1);
                if (last) {
                    lv_obj_delete(last);
                }
                s_win_n--;
            }
            lv_obj_t *blk = month_block(s_scroller, y, m, 0);
            lv_obj_update_layout(s_scroller);
            int32_t h = lv_obj_get_height(blk);
            /* New content above pushed everything down by h; undo it so the
             * month being read does not jump. */
            lv_obj_scroll_by(s_scroller, 0, -h, LV_ANIM_OFF);

            memmove(s_win_y + 1, s_win_y, sizeof(int) * (size_t)s_win_n);
            memmove(s_win_m + 1, s_win_m, sizeof(int) * (size_t)s_win_n);
            s_win_y[0] = y;
            s_win_m[0] = m;
            s_win_n++;
        }
    }
    s_busy = false;
}

static void on_scroll(lv_event_t *ev)
{
    (void)ev;
    if (s_busy || !s_scroller) {
        return;
    }
    if (lv_obj_get_scroll_bottom(s_scroller) < EDGE_PX) {
        extend(true);
    } else if (lv_obj_get_scroll_top(s_scroller) < EDGE_PX) {
        extend(false);
    }

    /* The title follows whichever month occupies the top of the viewport. */
    int32_t top = lv_obj_get_scroll_y(s_scroller);
    int32_t acc = 0;
    for (int i = 0; i < s_win_n; i++) {
        lv_obj_t *b = lv_obj_get_child(s_scroller, i);
        if (!b) {
            break;
        }
        acc += lv_obj_get_height(b);
        if (acc > top) {
            if (s_year != s_win_y[i] || s_month != s_win_m[i]) {
                s_year = s_win_y[i];
                s_month = s_win_m[i];
                lv_label_set_text_fmt(s_title, "%s %d", os_time_month_name(s_month), s_year);
            }
            break;
        }
    }
}

static void position_month(void *unused)
{
    (void)unused;
    if (!s_scroller) {
        return;
    }
    s_busy = true;
    lv_obj_update_layout(s_scroller);
    int32_t offset = 0;
    for (int i = 0; i < s_win_n; i++) {
        if (s_win_y[i] == s_year && s_win_m[i] == s_month) {
            lv_obj_scroll_to_y(s_scroller, offset, LV_ANIM_OFF);
            break;
        }
        lv_obj_t *b = lv_obj_get_child(s_scroller, i);
        if (b) {
            offset += lv_obj_get_height(b); /* includes its pad_bottom */
        }
    }
    s_busy = false;
}

static void build_month(void)
{
    int week_start = os_time_week_start();
    bool wide = landscape();
    lv_obj_t *calendar = s_body;
    if (wide) {
        lv_obj_set_flex_flow(s_body, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_column(s_body, 20, LV_PART_MAIN);
        calendar = plain(s_body);
        lv_obj_set_width(calendar, 0);
        lv_obj_set_height(calendar, LV_PCT(100));
        lv_obj_set_flex_grow(calendar, 1);
        lv_obj_set_flex_flow(calendar, LV_FLEX_FLOW_COLUMN);
    }

    lv_obj_t *wk = plain(calendar);
    lv_obj_set_width(wk, LV_PCT(100));
    lv_obj_set_height(wk, 28);
    lv_obj_set_style_pad_column(wk, 0, LV_PART_MAIN);
    lv_obj_set_grid_dsc_array(wk, COL7, ROW1);
    lv_obj_set_layout(wk, LV_LAYOUT_GRID);
    for (int i = 0; i < 7; i++) {
        lv_obj_t *l = day_cell(wk, i, 0, os_time_weekday_short((i + week_start) % 7));
        lv_obj_set_style_text_color(l, lv_color_hex(OS_C_DIM), LV_PART_MAIN);
    }

    s_scroller = lv_obj_create(calendar);
    lv_obj_set_width(s_scroller, LV_PCT(100));
    lv_obj_set_flex_grow(s_scroller, 1);
    lv_obj_set_style_bg_opa(s_scroller, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_scroller, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_scroller, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_row(s_scroller, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(s_scroller, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scroll_dir(s_scroller, LV_DIR_VER);
    lv_obj_add_event_cb(s_scroller, on_scroll, LV_EVENT_SCROLL, NULL);

    /* Start with the cursor month in the middle so there is room to scroll
     * both ways before the first fixup is needed. */
    s_win_n = 0;
    int y = s_year;
    int m = s_month;
    cal_add_months(&y, &m, -(WINDOW_MAX / 2));
    for (int i = 0; i < WINDOW_MAX; i++) {
        month_block(s_scroller, y, m, (uint32_t)i);
        s_win_y[i] = y;
        s_win_m[i] = m;
        s_win_n = i + 1;
        if (!cal_add_months(&y, &m, 1)) {
            break;
        }
    }

    /* scroll_to_view() moves the minimum needed, which left the current month
     * sitting at the bottom edge. Put its top at the top of the viewport once
     * layout has finished; rotation can rebuild us inside a layout callback. */
    lv_async_call(position_month, NULL);

    /* In landscape the panel is a column beside the grid rather than a strip
     * under it: 464 px of height will not hold six rows of dates and three
     * events, and the width is going spare. */
    s_panel = plain(s_body);
    lv_obj_set_width(s_panel, wide ? 360 : LV_PCT(100));
    lv_obj_set_height(s_panel, wide ? LV_PCT(100) : LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(s_panel, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_top(s_panel, wide ? 0 : 6, LV_PART_MAIN);
    lv_obj_set_style_pad_left(s_panel, wide ? 16 : 0, LV_PART_MAIN);
    lv_obj_set_style_border_side(s_panel, wide ? LV_BORDER_SIDE_LEFT : LV_BORDER_SIDE_TOP, LV_PART_MAIN);
    lv_obj_set_style_border_color(s_panel, lv_color_hex(OS_C_BTN), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_panel, 1, LV_PART_MAIN);
    if (wide) {
        lv_obj_set_scrollable(s_panel, true);
        lv_obj_set_scroll_dir(s_panel, LV_DIR_VER);
    }
    refresh_panel();
}

/* --- events on the grid --------------------------------------------------- */

/* A dot under a date that has something on it. Blue for an event, green for a
 * birthday, and blue wins when both fall on the same day -- the birthday is
 * still listed in the panel, and a day with an appointment is the one worth
 * flagging first. */
static void day_dot(lv_obj_t *cell, int y, int m, int d)
{
    bool ev = svc_calendar_any_on(y, m, d);
    char names[1][64];
    bool bd = svc_calendar_birthdays_on(y, m, d, names, 1) > 0;
    if (!ev && !bd) {
        return;
    }

    lv_obj_t *dot = lv_obj_create(lv_obj_get_parent(cell));
    lv_obj_set_size(dot, 5, 5);
    lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(dot, lv_color_hex(ev ? OS_C_BLUE : OS_C_GOOD_FILL), LV_PART_MAIN);
    lv_obj_set_style_border_width(dot, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(dot, false);
    lv_obj_set_clickable(dot, false);
    /* Out of the layout, then aligned to the cell. A child of a grid container
     * is a GRID ITEM: the layout assigns it a square and quietly overrides any
     * align, which would put every dot in the top-left corner of the month. It
     * lands inside the day's hit pad alongside the number, where there is no
     * layout to fight — the flag stays because the year view's cells are
     * grid children. */
    lv_obj_set_ignore_layout(dot, true);
    lv_obj_align_to(dot, cell, LV_ALIGN_OUT_BOTTOM_MID, 0, -1);
}

/* --- the day panel -------------------------------------------------------- */

/* How an event's time reads on one line. */
static void when_text(const ical_event_t *e, char *out, size_t max)
{
    if (e->all_day) {
        snprintf(out, max, "%s", T(T_ALLDAY));
        return;
    }
    snprintf(out, max, "%02d:%02d", e->start.hour, e->start.minute);
}

static void open_day(int y, int m, int d);
static void open_editor_new(int y, int m, int d);
static void open_event(const ical_event_t *e, int y, int m, int d);

static void panel_add_cb(lv_event_t *ev)
{
    (void)ev;
    os_haptic_click();
    open_editor_new(s_sel_y, s_sel_m, s_sel_d);
}

static void panel_more_cb(lv_event_t *ev)
{
    (void)ev;
    os_haptic_click();
    open_day(s_sel_y, s_sel_m, s_sel_d);
}

static void panel_row_cb(lv_event_t *ev)
{
    int i = (int)(intptr_t)lv_event_get_user_data(ev);
    if (i < 0 || i >= s_nday) {
        return;
    }
    os_haptic_click();
    open_event(&s_day[i], s_sel_y, s_sel_m, s_sel_d);
}

/* One line: the time, then the title with a colour bar down its left. */
static void event_line(
    lv_obj_t *parent, const char *when, const char *title, uint32_t bar, lv_event_cb_t cb, int index)
{
    lv_obj_t *r = plain(parent);
    lv_obj_set_width(r, LV_PCT(100));
    lv_obj_set_height(r, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(r, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(r, 3, LV_PART_MAIN);
    /* §2, but only when it is a control: an event you can open is a list row,
     * and a birthday line you cannot is text. `cb` is exactly that difference,
     * so the floor follows it rather than being applied to both. */
    if (cb) {
        lv_obj_set_height(r, OS_ROW_MIN);
    }
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    if (cb) {
        lv_obj_set_clickable(r, true);
        lv_obj_add_event_cb(r, cb, LV_EVENT_CLICKED, (void *)(intptr_t)index);
    }

    lv_obj_t *w = lv_label_create(r);
    lv_label_set_text(w, when);
    lv_obj_set_width(w, 62);
    lv_obj_set_style_text_color(w, lv_color_hex(OS_C_DIM), LV_PART_MAIN);

    lv_obj_t *t = lv_label_create(r);
    lv_label_set_text(t, title);
    os_label_scroll(t);
    lv_obj_set_flex_grow(t, 1);
    lv_obj_set_width(t, 0);
    lv_obj_set_style_text_color(t, lv_color_hex(OS_C_TEXT), LV_PART_MAIN);
    lv_obj_set_style_border_side(t, LV_BORDER_SIDE_LEFT, LV_PART_MAIN);
    lv_obj_set_style_border_color(t, lv_color_hex(bar), LV_PART_MAIN);
    lv_obj_set_style_border_width(t, 2, LV_PART_MAIN);
    lv_obj_set_style_pad_left(t, 6, LV_PART_MAIN);
}

/* The foot, grown. It is not a sheet that opens and closes -- it is the status
 * line that has always been there, showing whatever day is selected, with that
 * day's events in it. There is nothing to dismiss because nothing appeared.
 *
 * Three events at most. A month grid and an unbounded list cannot both have
 * the screen, and in landscape there are 464 px for the pair of them. */
#define PANEL_ROWS 3

static void refresh_panel(void)
{
    if (!s_panel || !s_sel_d) {
        return;
    }
    lv_obj_clean(s_panel);

    int wd = cal_weekday(s_sel_y, s_sel_m, s_sel_d);
    int doy = cal_day_of_year(s_sel_y, s_sel_m, s_sel_d);
    lv_obj_t *head = lv_label_create(s_panel);
    lv_label_set_text_fmt(head,
        landscape() ? "%s %d %s\n%s %d\n%s %d\n%s %d" : "%s %d %s  ·  %s %d  ·  %s %d  ·  %s %d",
        os_time_weekday_name(wd), s_sel_d, os_time_month_abbr(s_sel_m), T(T_WEEK),
        cal_iso_week(s_sel_y, s_sel_m, s_sel_d), T(T_DAYOFYEAR), doy, T(T_LEFT),
        cal_days_in_year(s_sel_y) - doy);
    lv_label_set_long_mode(head, LV_LABEL_LONG_MODE_WRAP);
    if (!landscape()) {
        os_label_cut(head);
    }
    lv_obj_set_width(head, LV_PCT(100));
    lv_obj_set_style_text_color(head, lv_color_hex(OS_C_DIM), LV_PART_MAIN);

    s_nday = svc_calendar_on_day(s_sel_y, s_sel_m, s_sel_d, s_day, DAY_MAX);
    char bnames[4][64];
    int nb = svc_calendar_birthdays_on(s_sel_y, s_sel_m, s_sel_d, bnames, 4);

    int shown = 0;
    for (int i = 0; i < nb && shown < PANEL_ROWS; i++, shown++) {
        event_line(s_panel, T(T_ALLDAY), bnames[i], OS_C_GOOD, NULL, 0);
    }
    for (int i = 0; i < s_nday && shown < PANEL_ROWS; i++, shown++) {
        char when[24];
        when_text(&s_day[i], when, sizeof when);
        event_line(s_panel, when, s_day[i].summary, OS_C_LINK, panel_row_cb, i);
    }

    int total = nb + s_nday;
    if (total > shown) {
        lv_obj_t *more = lv_label_create(s_panel);
        lv_label_set_text_fmt(more, T(T_MORE), total - shown);
        lv_obj_set_style_text_color(more, lv_color_hex(OS_C_LINK), LV_PART_MAIN);
        lv_obj_set_clickable(more, true);
        lv_obj_add_event_cb(more, panel_more_cb, LV_EVENT_CLICKED, NULL);
    }

    /* Whatever the last write had to say. Shown here because every path out of
     * the editor lands back on this screen. */
    if (svc_calendar_unreadable()) {
        cap(s_panel, T(T_UNREADABLE), OS_C_BAD);
    } else {
        switch (s_err) {
        case SVC_CAL_NO_SPACE:
            cap(s_panel, T(T_NOSPACE), OS_C_BAD);
            break;
        case SVC_CAL_FULL:
            cap(s_panel, T(T_FULL), 0xe8590c);
            break;
        case SVC_CAL_FAILED:
            cap(s_panel, T(T_SAVEFAIL), OS_C_BAD);
            break;
        default:
            break;
        }
    }

    lv_obj_t *add = lv_label_create(s_panel);
    /* A text link is still a control. Set the height rather than padding it:
     * a label's pad does not reach the size the audit measures. */
    lv_obj_set_height(add, OS_CHIP_H);
    lv_obj_set_style_text_align(add, LV_TEXT_ALIGN_LEFT, LV_PART_MAIN);
    lv_obj_set_ext_click_area(add, OS_CHIP_EXT);
    lv_label_set_text_fmt(add, "%s  %s", LV_SYMBOL_PLUS, T(T_ADD));
    lv_obj_set_style_text_color(add, lv_color_hex(OS_C_GOOD), LV_PART_MAIN);
    lv_obj_set_style_pad_top(add, 2, LV_PART_MAIN);
    lv_obj_set_clickable(add, true);
    lv_obj_add_event_cb(add, panel_add_cb, LV_EVENT_CLICKED, NULL);
}

/* --- the pushed views: a day, an event, the editor ------------------------ */

static int s_vy, s_vm, s_vd;          /* which day the pushed views are about */
static ical_event_t s_ev;              /* the event being shown or edited */
static bool s_ev_new;
/* Set only for an event from a scanned code: whether it is already here, so
 * the editor can say what Save will do before it does it. */
static svc_cal_match_t s_ev_match;

/* Alerts offered, in minutes before. -1 is none. */
static const int16_t ALERTS[] = {-1, 0, 5, 15, 30, 60, 1440};
static const int ALERT_IDS[] = {T_A_NONE, T_A_AT, T_A_5, T_A_15, T_A_30, T_A_60, T_A_1440};
static const ical_freq_t FREQS[] = {
    ICAL_FREQ_NONE, ICAL_FREQ_DAILY, ICAL_FREQ_WEEKLY, ICAL_FREQ_MONTHLY, ICAL_FREQ_YEARLY};
static const int FREQ_IDS[] = {T_R_NEVER, T_R_DAILY, T_R_WEEKLY, T_R_MONTHLY, T_R_YEARLY};

static lv_obj_t *ev_title, *ev_place, *ev_notes;
static lv_obj_t *ev_sd, *ev_sm, *ev_sy, *ev_sh, *ev_smin;
static lv_obj_t *ev_eh, *ev_emin;
static lv_obj_t *ev_allday, *ev_rep, *ev_alert;

static lv_obj_t *cap(lv_obj_t *p, const char *t, uint32_t c)
{
    lv_obj_t *l = lv_label_create(p);
    lv_label_set_text(l, t);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(l, LV_PCT(100));
    lv_obj_set_style_text_color(l, lv_color_hex(c), LV_PART_MAIN);
    return l;
}

static lv_obj_t *ev_field(lv_obj_t *p, const char *label, const char *val, int w)
{
    if (label) {
        cap(p, label, OS_C_DIM);
    }
    lv_obj_t *ta = lv_textarea_create(p);
    lv_textarea_set_one_line(ta, true);
    lv_textarea_set_text(ta, val ? val : "");
    if (w) {
        lv_obj_set_width(ta, w);
    } else {
        lv_obj_set_width(ta, LV_PCT(100));
    }
    lv_obj_set_style_bg_color(ta, lv_color_hex(OS_C_CARD), LV_PART_MAIN);
    lv_obj_set_style_border_color(ta, lv_color_hex(OS_C_LINE), LV_PART_MAIN);
    lv_obj_set_style_border_width(ta, 1, LV_PART_MAIN);
    lv_obj_set_style_text_color(ta, lv_color_hex(OS_C_TEXT), LV_PART_MAIN);
    os_input_bind(ta);
    os_input_set_autocap(ta, true);
    return ta;
}

static lv_obj_t *num_field(lv_obj_t *p, int value, int w)
{
    char b[8];
    snprintf(b, sizeof b, "%d", value);
    lv_obj_t *ta = ev_field(p, NULL, b, w);
    lv_textarea_set_accepted_chars(ta, "0123456789");
    os_input_bind_number(ta);
    return ta;
}

static lv_obj_t *btn(lv_obj_t *p, const char *text, uint32_t colour, lv_event_cb_t cb)
{
    lv_obj_t *b = lv_button_create(p);
    lv_obj_set_style_bg_color(b, lv_color_hex(colour), LV_PART_MAIN);
    lv_obj_set_style_radius(b, 10, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_set_flex_grow(b, 1);
    lv_obj_set_width(b, LV_SIZE_CONTENT);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_center(l);
    return b;
}

static lv_obj_t *row(lv_obj_t *p)
{
    lv_obj_t *r = plain(p);
    lv_obj_set_width(r, LV_PCT(100));
    lv_obj_set_height(r, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(r, 8, LV_PART_MAIN);
    return r;
}

static void view_root(lv_obj_t *r)
{
    lv_obj_set_style_bg_color(r, lv_color_hex(os_ui_color_bg()), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(r, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(r, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_row(r, 6, LV_PART_MAIN);
    lv_obj_set_scrollable(r, true);
    lv_obj_set_scroll_dir(r, LV_DIR_VER);
}

/* --- the editor ----------------------------------------------------------- */

static void editor_cancel(lv_event_t *e)
{
    (void)e;
    os_input_hide();
    os_view_pop();
}

static int pick_of(lv_obj_t *dd)
{
    return (int)lv_dropdown_get_selected(dd);
}

static void editor_save(lv_event_t *e)
{
    (void)e;
    os_haptic_click();
    os_input_hide();

    const char *t = lv_textarea_get_text(ev_title);
    snprintf(s_ev.summary, sizeof s_ev.summary, "%s", t);
    snprintf(s_ev.location, sizeof s_ev.location, "%s", lv_textarea_get_text(ev_place));
    snprintf(s_ev.description, sizeof s_ev.description, "%s", lv_textarea_get_text(ev_notes));

    s_ev.all_day = lv_obj_has_state(ev_allday, LV_STATE_CHECKED);
    int d = atoi(lv_textarea_get_text(ev_sd));
    int m = atoi(lv_textarea_get_text(ev_sm));
    int y = atoi(lv_textarea_get_text(ev_sy));
    if (m < 1 || m > 12 || d < 1 || d > cal_days_in_month(y, m) || y < CAL_YEAR_MIN || y > CAL_YEAR_MAX) {
        os_view_pop();
        return;
    }
    s_ev.start.year = (int16_t)y;
    s_ev.start.month = (int8_t)m;
    s_ev.start.day = (int8_t)d;
    s_ev.start.hour = s_ev.all_day ? 0 : (int8_t)atoi(lv_textarea_get_text(ev_sh));
    s_ev.start.minute = s_ev.all_day ? 0 : (int8_t)atoi(lv_textarea_get_text(ev_smin));
    if (s_ev.start.hour > 23) {
        s_ev.start.hour = 23;
    }
    if (s_ev.start.minute > 59) {
        s_ev.start.minute = 59;
    }

    /* One day long unless the end time says otherwise. An end before the start
     * is not an end, so it becomes the start -- the alternative is an event
     * that lasts minus twenty minutes. */
    s_ev.end = s_ev.start;
    if (!s_ev.all_day) {
        int eh = atoi(lv_textarea_get_text(ev_eh));
        int em = atoi(lv_textarea_get_text(ev_emin));
        if (eh > 23) {
            eh = 23;
        }
        if (em > 59) {
            em = 59;
        }
        if (eh * 60 + em >= s_ev.start.hour * 60 + s_ev.start.minute) {
            s_ev.end.hour = (int8_t)eh;
            s_ev.end.minute = (int8_t)em;
        }
    }

    /* An opaque rule stays exactly as it came: the picker never offered it and
     * saving must not quietly turn "the third Monday" into "every month". */
    if (!s_ev.rrule.opaque) {
        s_ev.rrule.freq = FREQS[pick_of(ev_rep)];
        if (s_ev.rrule.interval < 1) {
            s_ev.rrule.interval = 1;
        }
    }
    s_ev.alarm_min = ALERTS[pick_of(ev_alert)];

    if (!s_ev.summary[0]) {
        os_view_pop();
        return;
    }   /* nothing to call it */
    s_err = svc_calendar_put(&s_ev);
    os_view_pop();
}

static void build_editor(lv_obj_t *r)
{
    view_root(r);

    /* Said before the fields, because it changes what Save means: with the
     * same UID, svc_calendar_put() replaces the event already here. */
    if (s_ev_match == SVC_CAL_MATCH_UID) {
        cap(r, T(T_SCAN_DUP_UID), 0xe8590c);
    } else if (s_ev_match == SVC_CAL_MATCH_TIME) {
        cap(r, T(T_SCAN_DUP_TIME), 0xe8590c);
    }

    ev_title = ev_field(r, T(T_TITLE), s_ev.summary, 0);

    lv_obj_t *ar = row(r);
    /* §2's floor here and not in row(): row() is a generic layout helper used
     * all over the editor, and a 96 px minimum on every one of them would turn
     * a form into a ladder. This one carries a switch, so it is a target. */
    lv_obj_set_height(ar, OS_ROW_MIN);   /* §2's floor -- a HEIGHT, see os_metrics.h */
    lv_obj_set_flex_align(ar, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    cap(ar, T(T_ALLDAY), OS_C_TEXT);
    ev_allday = lv_switch_create(ar);
    lv_obj_set_width(lv_obj_get_child(ar, 0), LV_SIZE_CONTENT);
    if (s_ev.all_day) {
        lv_obj_add_state(ev_allday, LV_STATE_CHECKED);
    }

    /* Five bare boxes make you guess the order, so the order is written down.
     * Separate fields rather than one "05/08/2026" string because the numeric
     * keypad has no slash on it. */
    cap(r, T(T_STARTS), OS_C_DIM);
    cap(r, T(T_DMYHM), OS_C_FAINT);
    lv_obj_t *sr = row(r);
    ev_sd = num_field(sr, s_ev.start.day, 0);
    lv_obj_set_flex_grow(ev_sd, 1);
    ev_sm = num_field(sr, s_ev.start.month, 0);
    lv_obj_set_flex_grow(ev_sm, 1);
    ev_sy = num_field(sr, s_ev.start.year, 0);
    lv_obj_set_flex_grow(ev_sy, 2);
    ev_sh = num_field(sr, s_ev.start.hour, 0);
    lv_obj_set_flex_grow(ev_sh, 1);
    ev_smin = num_field(sr, s_ev.start.minute, 0);
    lv_obj_set_flex_grow(ev_smin, 1);

    cap(r, T(T_ENDS), OS_C_DIM);
    cap(r, T(T_HM), OS_C_FAINT);
    lv_obj_t *er = row(r);
    ev_eh = num_field(er, s_ev.end.year ? s_ev.end.hour : s_ev.start.hour, 0);
    lv_obj_set_flex_grow(ev_eh, 1);
    ev_emin = num_field(er, s_ev.end.year ? s_ev.end.minute : s_ev.start.minute, 0);
    lv_obj_set_flex_grow(ev_emin, 1);
    lv_obj_t *pad = plain(er);
    lv_obj_set_flex_grow(pad, 3);
    lv_obj_set_height(pad, 1);

    cap(r, T(T_REPEAT), OS_C_DIM);
    if (s_ev.rrule.opaque) {
        /* Carried, not offered. Showing a picker here would let a tap turn a
         * rule we never understood into one we invented. */
        cap(r, T(T_R_KEPT), 0xe8590c);
        ev_rep = NULL;
    } else {
        char opts[160] = "";
        for (unsigned i = 0; i < sizeof FREQS / sizeof FREQS[0]; i++) {
            if (i) {
                strncat(opts, "\n", sizeof opts - strlen(opts) - 1);
            }
            strncat(opts, T(FREQ_IDS[i]), sizeof opts - strlen(opts) - 1);
        }
        ev_rep = lv_dropdown_create(r);
        lv_dropdown_set_options(ev_rep, opts);
        lv_obj_set_width(ev_rep, LV_PCT(100));
        for (unsigned i = 0; i < sizeof FREQS / sizeof FREQS[0]; i++) {
            if (FREQS[i] == s_ev.rrule.freq) {
                lv_dropdown_set_selected(ev_rep, i);
            }
        }
    }

    cap(r, T(T_ALERT), OS_C_DIM);
    char aopts[192] = "";
    for (unsigned i = 0; i < sizeof ALERTS / sizeof ALERTS[0]; i++) {
        if (i) {
            strncat(aopts, "\n", sizeof aopts - strlen(aopts) - 1);
        }
        strncat(aopts, T(ALERT_IDS[i]), sizeof aopts - strlen(aopts) - 1);
    }
    ev_alert = lv_dropdown_create(r);
    lv_dropdown_set_options(ev_alert, aopts);
    lv_obj_set_width(ev_alert, LV_PCT(100));
    for (unsigned i = 0; i < sizeof ALERTS / sizeof ALERTS[0]; i++) {
        if (ALERTS[i] == s_ev.alarm_min) {
            lv_dropdown_set_selected(ev_alert, i);
        }
    }

    ev_place = ev_field(r, T(T_PLACE), s_ev.location, 0);
    ev_notes = ev_field(r, T(T_NOTES), s_ev.description, 0);

    lv_obj_t *br = row(r);
    lv_obj_set_style_pad_top(br, 6, LV_PART_MAIN);
    btn(br, T(T_CANCEL), OS_C_BTN, editor_cancel);
    btn(br, T(T_SAVE), OS_C_GOOD_FILL, editor_save);
}

static void open_editor_new(int y, int m, int d)
{
    memset(&s_ev, 0, sizeof s_ev);
    s_ev.start = (ical_dt_t){(int16_t)y, (int8_t)m, (int8_t)d, 9, 0};
    s_ev.end = s_ev.start;
    s_ev.end.hour = 10;
    s_ev.alarm_min = -1;
    s_ev.rrule.interval = 1;
    s_ev_new = true;
    s_ev_match = SVC_CAL_MATCH_NONE;
    static os_view_t v;
    v.on_create = build_editor;
    v.on_destroy = NULL;
    os_view_push(&v);
}

static void edit_cb(lv_event_t *e)
{
    (void)e;
    os_haptic_click();
    s_ev_new = false;
    s_ev_match = SVC_CAL_MATCH_NONE;
    static os_view_t v;
    v.on_create = build_editor;
    v.on_destroy = NULL;
    os_view_push(&v);
}

/* --- one event ------------------------------------------------------------ */

static void delete_yes(void *arg)
{
    (void)arg;
    s_err = svc_calendar_remove(s_ev.uid);
    os_view_pop();
}

static void delete_cb(lv_event_t *e)
{
    (void)e;
    os_haptic_click();
    os_confirm(&(os_confirm_t){.question = T(T_DELETE_ASK), .name = s_ev.summary, .yes = delete_yes});
}

static void line(lv_obj_t *r, const char *label, const char *value)
{
    if (!value || !value[0]) {
        return;
    }
    cap(r, label, OS_C_FAINT);
    cap(r, value, OS_C_TEXT);
}

static void build_event(lv_obj_t *r)
{
    view_root(r);
    cap(r, s_ev.summary, OS_C_TEXT);

    char when[64];
    if (s_ev.all_day) {
        snprintf(when, sizeof when, "%s", T(T_ALLDAY));
    } else {
        snprintf(when, sizeof when, "%02d:%02d – %02d:%02d", s_ev.start.hour, s_ev.start.minute,
            s_ev.end.year ? s_ev.end.hour : s_ev.start.hour,
            s_ev.end.year ? s_ev.end.minute : s_ev.start.minute);
    }
    line(r, T(T_STARTS), when);
    line(r, T(T_PLACE), s_ev.location);
    line(r, T(T_NOTES), s_ev.description);

    if (s_ev.rrule.opaque) {
        line(r, T(T_REPEAT), T(T_R_KEPT));
    } else if (s_ev.rrule.freq != ICAL_FREQ_NONE) {
        for (unsigned i = 0; i < sizeof FREQS / sizeof FREQS[0]; i++) {
            if (FREQS[i] == s_ev.rrule.freq) {
                line(r, T(T_REPEAT), T(FREQ_IDS[i]));
            }
        }
    }
    for (unsigned i = 0; i < sizeof ALERTS / sizeof ALERTS[0]; i++) {
        if (ALERTS[i] == s_ev.alarm_min && s_ev.alarm_min >= 0) {
            line(r, T(T_ALERT), T(ALERT_IDS[i]));
        }
    }

    lv_obj_t *br = row(r);
    lv_obj_set_style_pad_top(br, 10, LV_PART_MAIN);
    btn(br, T(T_EDIT), OS_C_BLUE, edit_cb);
    btn(br, T(T_DELETE), OS_C_BAD_FILL, delete_cb);
}

static void open_event(const ical_event_t *e, int y, int m, int d)
{
    s_ev = *e;
    s_vy = y;
    s_vm = m;
    s_vd = d;
    static os_view_t v;
    v.on_create = build_event;
    v.on_destroy = NULL;
    os_view_push(&v);
}

/* --- a whole day ---------------------------------------------------------- */

static void day_row_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < 0 || i >= s_nday) {
        return;
    }
    os_haptic_click();
    open_event(&s_day[i], s_vy, s_vm, s_vd);
}

static void day_add_cb(lv_event_t *e)
{
    (void)e;
    os_haptic_click();
    open_editor_new(s_vy, s_vm, s_vd);
}

static void build_day(lv_obj_t *r)
{
    view_root(r);
    s_nday = svc_calendar_on_day(s_vy, s_vm, s_vd, s_day, DAY_MAX);

    char bnames[8][64];
    int nb = svc_calendar_birthdays_on(s_vy, s_vm, s_vd, bnames, 8);
    for (int i = 0; i < nb; i++) {
        lv_obj_t *c = plain(r);
        lv_obj_set_width(c, LV_PCT(100));
        lv_obj_set_height(c, LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
        event_line(c, T(T_ALLDAY), bnames[i], OS_C_GOOD, NULL, 0);
        /* Read-only, and it says where it came from: editing a birthday means
         * editing the contact, and pretending otherwise here would be a button
         * that cannot keep its promise. */
        cap(c, T(T_FROM_CONTACTS), OS_C_FAINT);
    }
    for (int i = 0; i < s_nday; i++) {
        char when[24];
        when_text(&s_day[i], when, sizeof when);
        event_line(r, when, s_day[i].summary, OS_C_LINK, day_row_cb, i);
    }
    if (!nb && !s_nday) {
        cap(r, T(T_NOEVENTS), OS_C_DIM);
    }

    lv_obj_t *a = lv_label_create(r);
    /* A text link is still a control. Set the height rather than padding it:
     * a label's pad does not reach the size the audit measures. */
    lv_obj_set_height(a, OS_CHIP_H);
    lv_obj_set_style_text_align(a, LV_TEXT_ALIGN_LEFT, LV_PART_MAIN);
    lv_obj_set_ext_click_area(a, OS_CHIP_EXT);
    lv_label_set_text_fmt(a, "%s  %s", LV_SYMBOL_PLUS, T(T_ADD));
    lv_obj_set_style_text_color(a, lv_color_hex(OS_C_GOOD), LV_PART_MAIN);
    lv_obj_set_style_pad_top(a, 8, LV_PART_MAIN);
    lv_obj_set_clickable(a, true);
    lv_obj_add_event_cb(a, day_add_cb, LV_EVENT_CLICKED, NULL);
}

static void open_day(int y, int m, int d)
{
    s_vy = y;
    s_vm = m;
    s_vd = d;
    static os_view_t v;
    static char title[48];
    snprintf(title, sizeof title, "%d %s", d, os_time_month_name(m));
    v.on_create = build_day;
    v.on_destroy = NULL;
    os_view_push(&v);
}

/* --- import --------------------------------------------------------------- */

/* The same shape as Contacts' import, on purpose: pick a file from the card,
 * see what it would do, and only then write. A merge into one file has no
 * undo, so the summary is where the answer can still be no. */

#define ICS_MAX 32
/* A directory entry can be 255 bytes; a name that had to be cut will not open. */
typedef struct {
    char name[256];
} ics_name_t;
EXT_RAM_BSS_ATTR static ics_name_t s_ics[ICS_MAX];
static int s_nics;
static char s_ics_path[288];
static char s_ics_picked[256];
static svc_cal_scan_t s_scan;
static int s_scan_total;
/* One line shown under the header the next time the level is built, then
 * forgotten: what an import did, said where the person is looking. */
static char s_flash[112];
static uint32_t s_flash_colour;

static bool is_ics(const char *n)
{
    size_t l = strlen(n);
    return l > 4 && strcasecmp(n + l - 4, ".ics") == 0;
}

static void ics_scan_card(void)
{
    s_nics = 0;
    DIR *d = opendir("/sdcard");
    if (!d) {
        return;
    }
    struct dirent *e;
    while ((e = readdir(d)) && s_nics < ICS_MAX) {
        if (e->d_name[0] != '.' && is_ics(e->d_name)) {
            snprintf(s_ics[s_nics++].name, sizeof s_ics[0].name, "%s", e->d_name);
        }
    }
    closedir(d);
}

static void import_commit_cb(lv_event_t *e)
{
    (void)e;
    os_haptic_click();
    int added = 0;
    svc_cal_err_t err = svc_calendar_import(s_ics_path, &added);

    /* Land where the new events are, not where the person started. */
    if (s_scan.has_first && added) {
        s_level = LV_MONTH;
        s_year = s_scan.first.year;
        s_month = s_scan.first.month;
        s_sel_y = s_scan.first.year;
        s_sel_m = s_scan.first.month;
        s_sel_d = s_scan.first.day;
    }
    switch (err) {
    case SVC_CAL_OK:
        snprintf(s_flash, sizeof s_flash, T(T_IMPORTED), added);
        s_flash_colour = 0x8ddb9c;
        break;
    case SVC_CAL_FULL:
        snprintf(s_flash, sizeof s_flash, T(T_IMPORT_CAP), added);
        s_flash_colour = 0xf0b64d;
        break;
    case SVC_CAL_NO_SPACE:
        snprintf(s_flash, sizeof s_flash, "%s", T(T_NOSPACE));
        s_flash_colour = OS_C_BAD;
        break;
    case SVC_CAL_UNREADABLE:
        snprintf(s_flash, sizeof s_flash, "%s", T(T_UNREADABLE));
        s_flash_colour = OS_C_BAD;
        break;
    default:
        snprintf(s_flash, sizeof s_flash, "%s", T(T_SAVEFAIL));
        s_flash_colour = OS_C_BAD;
        break;
    }
    os_view_pop();                 /* the summary */
    os_view_pop();                 /* the file list */
    /* on_resume rebuilds when the import changed the calendar, and that build
     * shows the line and clears it. A failed write changes no revision, so
     * nothing rebuilt and the line is still waiting: build it here. */
    if (s_root && s_flash[0]) {
        build();
    }
}

static void import_cancel_cb(lv_event_t *e)
{
    (void)e;
    os_view_pop();
}

static void build_import_summary(lv_obj_t *r)
{
    view_root(r);
    lv_obj_t *h = cap(r, s_ics_picked, OS_C_TEXT);
    lv_obj_set_style_text_font(h, &aether_font_32, LV_PART_MAIN);

    if (svc_calendar_unreadable()) {
        cap(r, T(T_UNREADABLE), OS_C_BAD);
    } else if (s_scan_total == 0 && s_scan.skipped == 0) {
        cap(r, T(T_SUM_NONE), OS_C_DIM);
    } else {
        char line[112];
        snprintf(line, sizeof line, T(T_SUM_NEW), s_scan.fresh);
        cap(r, line, 0x56d364);
        if (s_scan.dup) {
            snprintf(line, sizeof line, T(T_SUM_DUP), s_scan.dup);
            cap(r, line, OS_C_DIM);
        }
        if (s_scan.opaque) {
            snprintf(line, sizeof line, T(T_SUM_OPAQUE), s_scan.opaque);
            cap(r, line, 0xf0883e);
        }
        if (s_scan.skipped) {
            snprintf(line, sizeof line, T(T_SUM_SKIP), s_scan.skipped);
            cap(r, line, OS_C_DIM);
        }
        /* Said plainly, because this screen exists so the answer can still be no. */
        lv_obj_t *ask = cap(r, T(T_SUM_ASK), OS_C_DIM);
        lv_obj_set_style_pad_top(ask, 8, LV_PART_MAIN);
    }

    lv_obj_t *rw = row(r);
    lv_obj_set_style_pad_column(rw, OS_TOUCH_GAP, LV_PART_MAIN);
    lv_obj_set_style_pad_top(rw, 12, LV_PART_MAIN);
    lv_obj_t *c = btn(rw, T(T_CANCEL), OS_C_BTN, import_cancel_cb);
    lv_obj_set_height(c, OS_ROW_MIN);
    if (s_scan.fresh > 0 && !svc_calendar_unreadable()) {
        lv_obj_t *g = btn(rw, T(T_IMPORT), OS_C_GOOD_FILL, import_commit_cb);
        lv_obj_set_height(g, OS_ROW_MIN);
    }
}

static void ics_pick_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < 0 || i >= s_nics) {
        return;
    }
    os_haptic_click();
    snprintf(s_ics_picked, sizeof s_ics_picked, "%s", s_ics[i].name);
    snprintf(s_ics_path, sizeof s_ics_path, "/sdcard/%s", s_ics[i].name);
    s_scan_total = svc_calendar_scan_file(s_ics_path, &s_scan);

    static os_view_t v;
    v.on_create = build_import_summary;
    v.on_destroy = NULL;
    os_view_push(&v);
}

static lv_obj_t *s_card_root;
static char s_export_msg[160];   /* what the last export did, shown once */
static uint32_t s_export_colour;

static void build_import_list(lv_obj_t *r);

static void export_cb(lv_event_t *e)
{
    (void)e;
    os_haptic_click();
    char name[128];
    if (svc_calendar_export(T(T_FILE_STEM), name, sizeof name)) {
        snprintf(s_export_msg, sizeof s_export_msg, T(T_EXPORTED), name);
        s_export_colour = 0x8ddb9c;
    } else {
        snprintf(s_export_msg, sizeof s_export_msg, "%s", T(T_EXPORT_FAIL));
        s_export_colour = OS_C_BAD;
    }
    if (s_card_root) {
        lv_obj_clean(s_card_root);
        build_import_list(s_card_root);
    }
}

/* The card, both ways: export above, import below -- the same screen Contacts
 * shows, reached from the Years level. */
static void build_import_list(lv_obj_t *r)
{
    s_card_root = r;
    view_root(r);
    lv_obj_t *h = cap(r, T(T_CARD_TITLE), OS_C_TEXT);
    lv_obj_set_style_text_font(h, &aether_font_32, LV_PART_MAIN);
    if (!board_sd_mounted()) {
        cap(r, T(T_NO_CARD), OS_C_DIM);
        return;
    }

    cap(r, T(T_TO_CARD), OS_C_DIM);
    int n = svc_calendar_count();
    char label[64];
    if (n == 1) {
        snprintf(label, sizeof label, "%s", T(T_EXPORT_1));
    } else {
        snprintf(label, sizeof label, T(T_EXPORT_N), n);
    }
    lv_obj_t *er = row(r);
    lv_obj_t *eb = btn(er, label, OS_C_BLUE, export_cb);
    lv_obj_set_height(eb, OS_ROW_MIN);
    /* Nothing honest to write: the button stays, off, rather than creating an
     * empty file or exporting a calendar that could not be read. */
    if (n == 0 || svc_calendar_unreadable()) {
        lv_obj_set_state(eb, LV_STATE_DISABLED, true);
        lv_obj_set_style_bg_opa(eb, LV_OPA_40, LV_PART_MAIN);
    }
    if (s_export_msg[0]) {
        lv_obj_t *f = plain(r);
        lv_obj_set_width(f, LV_PCT(100));
        lv_obj_set_height(f, LV_SIZE_CONTENT);
        lv_obj_set_style_bg_opa(f, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_bg_color(f, lv_color_hex(OS_C_CARD), LV_PART_MAIN);
        lv_obj_set_style_radius(f, 14, LV_PART_MAIN);
        lv_obj_set_style_pad_all(f, 14, LV_PART_MAIN);
        cap(f, s_export_msg, s_export_colour);
        s_export_msg[0] = '\0';
    } else {
        cap(r, T(T_EXPORT_NOTE), OS_C_DIM);
    }

    lv_obj_t *from = cap(r, T(T_FROM_CARD), OS_C_DIM);
    lv_obj_set_style_pad_top(from, 16, LV_PART_MAIN);
    ics_scan_card();
    if (s_nics == 0) {
        cap(r, T(T_NO_ICS), OS_C_DIM);
        return;
    }
    for (int i = 0; i < s_nics; i++) {
        lv_obj_t *b = lv_button_create(r);
        lv_obj_set_width(b, LV_PCT(100));
        lv_obj_set_height(b, OS_ROW_MIN);
        lv_obj_set_style_bg_color(b, lv_color_hex(OS_C_CARD), LV_PART_MAIN);
        lv_obj_set_style_radius(b, 10, LV_PART_MAIN);
        lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_hor(b, 18, LV_PART_MAIN);
        lv_obj_add_event_cb(b, ics_pick_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_t *l = lv_label_create(b);
        lv_label_set_text(l, s_ics[i].name);
        os_label_scroll(l);
        lv_obj_set_width(l, LV_PCT(100));
        lv_obj_set_style_text_color(l, lv_color_hex(OS_C_TEXT), LV_PART_MAIN);
        lv_obj_align(l, LV_ALIGN_LEFT_MID, 0, 0);
    }
}

static void card_destroy(void)
{
    s_card_root = NULL;
}

static void import_cb(lv_event_t *e)
{
    (void)e;
    os_haptic_click();
    static os_view_t v;
    v.on_create = build_import_list;
    v.on_destroy = card_destroy;
    os_view_push(&v);
}

/* --- navigation ------------------------------------------------------- */

static void on_resume(void)
{
    /* os_view_pop() reveals the root exactly as it was left, so an event just
     * added would have no dot and the panel would show a stale list.
     * Rebuilding costs a scroll position and buys a screen that is true.
     *
     * ONLY WHEN SOMETHING CHANGED, THOUGH. The year view is twelve grid
     * layouts and four hundred objects: an unconditional rebuild is a third of
     * a second of frozen interface every time a detail screen closes over it,
     * almost always to redraw exactly what is already there. The service
     * counts its own changes, which is the one thing this cannot tell for
     * itself. */
    if (s_root && svc_calendar_revision() != s_seen_rev) {
        build();
    }
}

static void go_up(lv_event_t *ev)
{
    (void)ev;
    if (s_level == LV_YEARS) {
        return;
    }
    os_haptic_click();
    s_level = (s_level == LV_MONTH) ? LV_YEAR : LV_YEARS;
    build();
}

static void step(int delta)
{
    if (s_level == LV_YEAR) {
        int y = s_year + delta;
        if (y < CAL_YEAR_MIN || y > CAL_YEAR_MAX) {
            return;
        }
        s_year = y;
    } else if (s_level == LV_MONTH) {
        if (!cal_add_months(&s_year, &s_month, delta)) {
            return;
        }
    } else {
        return;
    }
    os_haptic_tick();
    build();
}

static void prev_cb(lv_event_t *ev)
{
    (void)ev;
    step(-1);
}
static void next_cb(lv_event_t *ev)
{
    (void)ev;
    step(1);
}

static void today_cb(lv_event_t *ev)
{
    (void)ev;
    os_haptic_click();
    s_year = s_today_y;
    s_month = s_today_m;
    s_sel_y = s_today_y;
    s_sel_m = s_today_m;
    s_sel_d = s_today_d;
    s_level = LV_MONTH;
    build();
}

/* Horizontal swipe changes the year, but only where the vertical axis is not
 * already spoken for by a scroll. */
static void on_gesture(lv_event_t *ev)
{
    (void)ev;
    if (s_level != LV_YEAR) {
        return;
    }
    lv_dir_t d = lv_indev_get_gesture_dir(lv_indev_active());
    if (d == LV_DIR_LEFT) {
        step(1);
    } else if (d == LV_DIR_RIGHT) {
        step(-1);
    }
}

static void on_resize(lv_event_t *ev)
{
    (void)ev;
    bool ls = landscape();
    if (ls == s_was_landscape) {
        return;
    }
    s_was_landscape = ls;
    build();
}

/* --- shell ------------------------------------------------------------ */

static lv_obj_t *icon_button(lv_obj_t *parent, const char *sym, lv_event_cb_t cb)
{
    lv_obj_t *b = lv_button_create(parent);
    /* 38 x 34 was 3.0 x 2.7 mm; 96 x 96 was bigger than the dates they scroll.
     * A chip, drawn 64 and reaching 88 — os_metrics.h. */
    lv_obj_set_size(b, OS_CHIP_H, OS_CHIP_H);
    lv_obj_set_ext_click_area(b, OS_CHIP_EXT);
    lv_obj_set_style_radius(b, 16, LV_PART_MAIN);
    lv_obj_set_style_bg_color(b, lv_color_hex(OS_C_CARD), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(b, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, sym);
    lv_obj_set_style_text_font(l, &aether_font_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, lv_color_hex(OS_C_TEXT), LV_PART_MAIN);
    lv_obj_center(l);
    return b;
}

static void build(void)
{
    /* Whatever prompted it, this frame is the calendar as it is now. */
    s_seen_rev = svc_calendar_revision();
    if (!s_root) {
        return;
    }
    lv_async_call_cancel(position_month, NULL);
    lv_obj_clean(s_root);
    s_scroller = NULL;
    s_panel = NULL;

    lv_obj_t *bar = plain(s_root);
    lv_obj_set_width(bar, LV_PCT(100));
    lv_obj_set_height(bar, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_bottom(bar, 8, LV_PART_MAIN);

    lv_obj_t *left = plain(bar);
    lv_obj_set_size(left, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(left, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(left, 8, LV_PART_MAIN);
    lv_obj_set_clickable(left, true);
    lv_obj_add_event_cb(left, go_up, LV_EVENT_CLICKED, NULL);
    /* The whole strip is the target, not the words in it: "agosto 2026" and the
     * up-link beside it are one tap that goes up a level. 151 x 21 was 12 x 1.7
     * mm — long enough to look tappable and far too thin to be. */
    lv_obj_set_height(left, OS_CHIP_H);
    lv_obj_set_ext_click_area(left, OS_CHIP_EXT);

    s_title = lv_label_create(left);
    lv_obj_set_style_text_color(s_title, lv_color_hex(OS_C_TEXT), LV_PART_MAIN);
    switch (s_level) {
    case LV_YEARS:
        lv_label_set_text(s_title, T(T_YEARS));
        break;
    case LV_YEAR:
        lv_label_set_text_fmt(s_title, "%d", s_year);
        break;
    default:
        lv_label_set_text_fmt(s_title, "%s %d", os_time_month_name(s_month), s_year);
        break;
    }

    s_up = lv_label_create(left);
    lv_obj_set_style_text_color(s_up, lv_color_hex(OS_C_LINK), LV_PART_MAIN);
    if (s_level == LV_YEARS) {
        lv_label_set_text(s_up, "");
    } else if (s_level == LV_YEAR) {
        lv_label_set_text_fmt(s_up, LV_SYMBOL_UP " %s", T(T_YEARS));
    } else {
        lv_label_set_text_fmt(s_up, LV_SYMBOL_UP " %d", s_year);
    }

    lv_obj_t *right = plain(bar);
    lv_obj_set_size(right, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(right, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(right, OS_CHIP_GAP, LV_PART_MAIN);

    /* Import lives at the top of the hierarchy, where the whole calendar is
     * in view and the header has room; the month header is already full. */
    if (s_level == LV_YEARS) {
        lv_obj_t *imp = lv_button_create(right);
        lv_obj_set_height(imp, OS_CHIP_H);
        lv_obj_set_ext_click_area(imp, OS_CHIP_EXT);
        lv_obj_set_style_pad_hor(imp, 18, LV_PART_MAIN);
        lv_obj_set_style_radius(imp, 16, LV_PART_MAIN);
        lv_obj_set_style_bg_color(imp, lv_color_hex(OS_C_CARD), LV_PART_MAIN);
        lv_obj_set_style_shadow_width(imp, 0, LV_PART_MAIN);
        lv_obj_add_event_cb(imp, import_cb, LV_EVENT_CLICKED, NULL);
        lv_obj_t *il = lv_label_create(imp);
        lv_label_set_text(il, T(T_CARD));
        lv_obj_set_style_text_font(il, &aether_font_20, LV_PART_MAIN);   /* §7 */
        lv_obj_set_style_text_color(il, lv_color_hex(OS_C_TEXT), LV_PART_MAIN);
        lv_obj_center(il);
    }

    lv_obj_t *today = lv_button_create(right);
    lv_obj_set_height(today, OS_CHIP_H);
    lv_obj_set_ext_click_area(today, OS_CHIP_EXT);
    lv_obj_set_style_pad_hor(today, 18, LV_PART_MAIN);
    lv_obj_set_style_radius(today, 16, LV_PART_MAIN);
    lv_obj_set_style_bg_color(today, lv_color_hex(OS_C_CARD), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(today, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(today, today_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *tl = lv_label_create(today);
    lv_label_set_text(tl, T(T_TODAY));
    lv_obj_set_style_text_font(tl, &aether_font_20, LV_PART_MAIN);   /* §7 */
    lv_obj_set_style_text_color(tl, lv_color_hex(OS_C_TEXT), LV_PART_MAIN);
    lv_obj_center(tl);

    if (s_level != LV_YEARS) {
        /* Up/down in the month view, because that is the axis its scroll uses. */
        bool vert = (s_level == LV_MONTH);
        icon_button(right, vert ? LV_SYMBOL_UP : LV_SYMBOL_LEFT, prev_cb);
        icon_button(right, vert ? LV_SYMBOL_DOWN : LV_SYMBOL_RIGHT, next_cb);
    }

    if (s_flash[0]) {
        lv_obj_t *f = plain(s_root);
        lv_obj_set_width(f, LV_PCT(100));
        lv_obj_set_height(f, LV_SIZE_CONTENT);
        lv_obj_set_style_bg_opa(f, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_bg_color(f, lv_color_hex(OS_C_CARD), LV_PART_MAIN);
        lv_obj_set_style_radius(f, 14, LV_PART_MAIN);
        lv_obj_set_style_pad_all(f, 14, LV_PART_MAIN);
        lv_obj_set_style_margin_bottom(f, 8, LV_PART_MAIN);
        lv_obj_t *fl = cap(f, s_flash, s_flash_colour);
        lv_obj_set_style_text_align(fl, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
        s_flash[0] = '\0';
    }

    s_body = plain(s_root);
    lv_obj_set_width(s_body, LV_PCT(100));
    lv_obj_set_flex_grow(s_body, 1);
    lv_obj_set_flex_flow(s_body, LV_FLEX_FLOW_COLUMN);

    switch (s_level) {
    case LV_YEARS:
        build_years();
        break;
    case LV_YEAR:
        build_year();
        break;
    default:
        build_month();
        break;
    }
}

/* --- an event from a scanned code ---------------------------------------- */

static ical_event_t s_pending_ev;
static bool s_pending;

static void open_pending(void *arg)
{
    (void)arg;
    if (!s_pending || !s_root) {
        return;
    }
    s_pending = false;
    s_ev = s_pending_ev;
    s_ev_new = true;
    s_ev_match = svc_calendar_match(&s_ev);
    static os_view_t v;
    v.on_create = build_editor;
    v.on_destroy = NULL;
    os_view_push(&v);
}

bool app_calendar_create_from(const char *payload)
{
    if (!payload) {
        return false;
    }
    ical_event_t e;
    if (ical_parse(payload, strlen(payload), &e, 1) != 1 || !e.start.year) {
        return false;
    }
    s_pending_ev = e;
    s_pending = true;
    os_app_open("calendar");
    return true;
}

static void on_create(lv_obj_t *root)
{
    s_root = root;
    read_today();
    s_year = s_today_y;
    s_month = s_today_m;
    s_sel_y = s_today_y;
    s_sel_m = s_today_m;
    s_sel_d = s_today_d;
    /* Behind the editor, the month the event is in: Save comes back here, and
     * the new dot should be on screen rather than months away. */
    if (s_pending && s_pending_ev.start.year >= CAL_YEAR_MIN && s_pending_ev.start.year <= CAL_YEAR_MAX) {
        s_year = s_pending_ev.start.year;
        s_month = s_pending_ev.start.month;
        s_sel_y = s_year;
        s_sel_m = s_month;
        s_sel_d = s_pending_ev.start.day;
    }
    s_level = LV_MONTH;
    s_was_landscape = landscape();
    s_busy = false;

    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 10, LV_PART_MAIN);
    lv_obj_set_scrollable(root, false);
    lv_obj_add_event_cb(root, on_resize, LV_EVENT_SIZE_CHANGED, NULL);
    lv_obj_add_event_cb(root, on_gesture, LV_EVENT_GESTURE, NULL);

    build();
    if (s_pending) {
        lv_async_call(open_pending, NULL);
    }
}

static void on_destroy(void)
{
    lv_async_call_cancel(position_month, NULL);
    lv_async_call_cancel(open_pending, NULL);
    s_root = s_title = s_up = s_body = s_panel = s_scroller = NULL;
    s_win_n = 0;
}

static const char *name(void)
{
    return T(T_NAME);
}

static const os_app_t APP = {
    .id = "calendar",
    .name = name,
    .icon = AETHER_SYM_CALENDAR,
    .color = 0xd99e0b,
    .on_create = on_create,
    .on_destroy = on_destroy,
    .on_resume = on_resume,
    .notifies = true,
};

/* --- the words the service posts ------------------------------------------ */

static void reminder_words(const ical_event_t *e, int minutes, char *out, size_t max)
{
    char at[16];
    snprintf(at, sizeof at, "%02d:%02d", e->start.hour, e->start.minute);
    /* "in 15 min", "now", "10 min ago" — and the clock time either way, which
     * is the part that stays true however long the notification sits there. */
    char rel[32];
    if (minutes > 1) {
        snprintf(rel, sizeof rel, T(T_IN_MIN), minutes);
    } else if (minutes >= 0) {
        snprintf(rel, sizeof rel, "%s", T(T_NOW));
    } else {
        snprintf(rel, sizeof rel, T(T_AGO_MIN), -minutes);
    }

    if (e->location[0]) {
        snprintf(out, max, "%s · %s · %s", rel, at, e->location);
    } else {
        snprintf(out, max, "%s · %s", rel, at);
    }
}

static void birthday_words(const char names[][64], int n, char *title, size_t tmax, char *body, size_t bmax)
{
    snprintf(title, tmax, "%s", T(T_BIRTHDAY));
    if (n == 1) {
        snprintf(body, bmax, "%s", names[0]);
        return;
    }
    /* Names, not a count: "3 birthdays" makes you open the app to find out
     * whose, which is the one thing the notification could have told you. */
    size_t o = 0;
    for (int i = 0; i < n && o + 2 < bmax; i++) {
        int w = snprintf(body + o, bmax - o, "%s%s", i ? ", " : "", names[i]);
        if (w < 0 || (size_t)w >= bmax - o) {
            break;
        }
        o += (size_t)w;
    }
}

static const svc_calendar_words_t WORDS = {
    .reminder = reminder_words,
    .birthday = birthday_words,
};

void app_calendar_register(void)
{
    os_app_register(&APP);
    /* The OS owns the timing, the app owns the words -- installed at
     * registration and not in on_create, because a reminder has to fire with
     * this app closed. */
    svc_calendar_set_words(&WORDS);
}
