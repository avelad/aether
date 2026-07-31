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
#include <time.h>

#include "aether_icons.h"
#include "cal_dates.h"
#include "os_core.h"
#include "os_haptic.h"
#include "os_i18n.h"
#include "os_time.h"

/* --- i18n ------------------------------------------------------------- */

enum { T_NAME, T_YEARS, T_TODAY, T_WEEK, T_DAYOFYEAR, T_LEFT, T_COUNT };

static const char *const STR[OS_LANG_COUNT][T_COUNT] = {
    [OS_LANG_EN] = {[T_NAME] = "Calendar", [T_YEARS] = "Years", [T_TODAY] = "Today", [T_WEEK] = "week", [T_DAYOFYEAR] = "day", [T_LEFT] = "left"},
    [OS_LANG_ES] = {[T_NAME] = "Calendario", [T_YEARS] = "Años", [T_TODAY] = "Hoy", [T_WEEK] = "semana", [T_DAYOFYEAR] = "día", [T_LEFT] = "quedan"},
    [OS_LANG_FR] = {[T_NAME] = "Calendrier", [T_YEARS] = "Années", [T_TODAY] = "Aujourd'hui", [T_WEEK] = "semaine", [T_DAYOFYEAR] = "jour", [T_LEFT] = "restants"},
    [OS_LANG_DE] = {[T_NAME] = "Kalender", [T_YEARS] = "Jahre", [T_TODAY] = "Heute", [T_WEEK] = "Woche", [T_DAYOFYEAR] = "Tag", [T_LEFT] = "übrig"},
    [OS_LANG_IT] = {[T_NAME] = "Calendario", [T_YEARS] = "Anni", [T_TODAY] = "Oggi", [T_WEEK] = "settimana", [T_DAYOFYEAR] = "giorno", [T_LEFT] = "rimanenti"},
    [OS_LANG_PT] = {[T_NAME] = "Calendário", [T_YEARS] = "Anos", [T_TODAY] = "Hoje", [T_WEEK] = "semana", [T_DAYOFYEAR] = "dia", [T_LEFT] = "restantes"},
};

static const char *T(int id)
{
    const char *s = STR[os_i18n_lang()][id];
    return s ? s : STR[OS_LANG_EN][id];
}

/* --- state ------------------------------------------------------------ */

typedef enum { LV_YEARS, LV_YEAR, LV_MONTH } level_t;

#define WINDOW_MAX  9      /* month blocks kept alive in the scroller */
#define EDGE_PX    400     /* how close to an end before extending */

static level_t s_level = LV_MONTH;
static int s_year, s_month;          /* cursor */
static int s_sel_y, s_sel_m, s_sel_d;
static int s_today_y, s_today_m, s_today_d;

static lv_obj_t *s_root;
static lv_obj_t *s_title;
static lv_obj_t *s_up;               /* "go up a level" hint next to the title */
static lv_obj_t *s_body;
static lv_obj_t *s_foot;
static lv_obj_t *s_scroller;         /* month level only */
static int  s_win_y[WINDOW_MAX], s_win_m[WINDOW_MAX];
static int  s_win_n;
static bool s_busy;                  /* re-entrancy guard for the scroll fixups */
static bool s_was_landscape;

static const int32_t COL7[] = {
    LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_FR(1),
    LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_TEMPLATE_LAST
};
/* One row, for the weekday header. It used ROW6 -- six equal rows inside a
 * 24 px strip -- so each was 4 px and the letters were sliced in half. */
static const int32_t ROW1[] = {LV_GRID_FR(1), LV_GRID_TEMPLATE_LAST};

static const int32_t ROW6[] = {
    LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_FR(1),
    LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_TEMPLATE_LAST
};

static void build(void);

static bool landscape(void)
{
    return lv_display_get_horizontal_resolution(NULL) >
           lv_display_get_vertical_resolution(NULL);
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
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}

static lv_obj_t *day_cell(lv_obj_t *grid, int col, int row, const char *txt)
{
    lv_obj_t *l = lv_label_create(grid);
    lv_label_set_text(l, txt);
    lv_obj_set_grid_cell(l, LV_GRID_ALIGN_CENTER, col, 1, LV_GRID_ALIGN_CENTER, row, 1);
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
        lv_obj_set_style_bg_color(b, lv_color_hex(now ? 0xe5484d : 0x161b22), LV_PART_MAIN);
        lv_obj_add_event_cb(b, pick_year, LV_EVENT_CLICKED, (void *)(intptr_t)y);

        lv_obj_t *l = lv_label_create(b);
        lv_label_set_text_fmt(l, "%d", y);
        lv_obj_set_style_text_color(l, lv_color_hex(now ? 0xffffff : 0xe6edf3), LV_PART_MAIN);
        lv_obj_center(l);
        if (y == s_year) current = b;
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
    lv_obj_set_style_text_color(name, lv_color_hex(0x4c8dff), LV_PART_MAIN);

    lv_obj_t *g = plain(box);
    lv_obj_set_width(g, LV_PCT(100));
    lv_obj_set_flex_grow(g, 1);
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
        lv_obj_set_style_text_color(c, lv_color_hex(0xc9d1d9), LV_PART_MAIN);
        if (y == s_today_y && m == s_today_m && d == s_today_d)
            mark_cell(c, 0xe5484d, 0xffffff, 2);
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
        for (int c = 0; c < cols; c++) mini_month(row, s_year, r * cols + c + 1, week_start);
    }
}

/* --- level 3: months, scrolling without end --------------------------- */

/* The footer is the whole reason a day is tappable: with no day view, it is
 * where the selected date explains itself. */
static void refresh_foot(void)
{
    if (!s_foot || !s_sel_d) return;
    int wd = cal_weekday(s_sel_y, s_sel_m, s_sel_d);
    int doy = cal_day_of_year(s_sel_y, s_sel_m, s_sel_d);
    lv_label_set_text_fmt(s_foot, "%s %d %s  ·  %s %d  ·  %s %d  ·  %s %d",
                          os_time_weekday_name(wd), s_sel_d, os_time_month_abbr(s_sel_m),
                          T(T_WEEK), cal_iso_week(s_sel_y, s_sel_m, s_sel_d),
                          T(T_DAYOFYEAR), doy,
                          T(T_LEFT), cal_days_in_year(s_sel_y) - doy);
}

static void pick_day(lv_event_t *ev)
{
    int v = (int)(intptr_t)lv_event_get_user_data(ev);
    os_haptic_tick();
    s_sel_y = v / 10000;
    s_sel_m = (v / 100) % 100;
    s_sel_d = v % 100;
    refresh_foot();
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
    lv_obj_set_style_text_color(hdr, lv_color_hex(0x4c8dff), LV_PART_MAIN);
    lv_obj_set_style_pad_bottom(hdr, 4, LV_PART_MAIN);

    lv_obj_t *g = plain(blk);
    lv_obj_set_width(g, LV_PCT(100));
    lv_obj_set_height(g, rows * 46);
    /* The grid descriptor is shared and 6 rows long; a 4- or 5-row month simply
     * leaves the tail empty, and the explicit height above keeps the block
     * honest so the scroll fixups can trust it. */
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
        lv_obj_set_style_text_color(c, lv_color_hex(0xe6edf3), LV_PART_MAIN);
        lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(c, pick_day, LV_EVENT_CLICKED,
                            (void *)(intptr_t)(y * 10000 + m * 100 + d));
        if (y == s_today_y && m == s_today_m && d == s_today_d)
            mark_cell(c, 0xe5484d, 0xffffff, 6);
        else if (y == s_sel_y && m == s_sel_m && d == s_sel_d)
            mark_cell(c, 0x1f3050, 0xffffff, 6);
    }
    return blk;
}

/* Extend the window at one end and drop the far one, correcting the scroll
 * offset by exactly the height moved. Getting that correction wrong is what
 * makes a continuous scroller judder, so both directions do it explicitly. */
static void extend(bool downwards)
{
    if (s_busy || !s_scroller || s_win_n == 0) return;
    s_busy = true;

    if (downwards) {
        int y = s_win_y[s_win_n - 1], m = s_win_m[s_win_n - 1];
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
        int y = s_win_y[0], m = s_win_m[0];
        if (cal_add_months(&y, &m, -1)) {
            /* Same ordering rule: make room, then insert. Dropping from the
             * bottom moves nothing visible, so no scroll fixup is needed. */
            if (s_win_n == WINDOW_MAX) {
                lv_obj_t *last = lv_obj_get_child(s_scroller, s_win_n - 1);
                if (last) lv_obj_delete(last);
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
    if (s_busy || !s_scroller) return;
    if (lv_obj_get_scroll_bottom(s_scroller) < EDGE_PX) extend(true);
    else if (lv_obj_get_scroll_top(s_scroller) < EDGE_PX) extend(false);

    /* The title follows whichever month occupies the top of the viewport. */
    int32_t top = lv_obj_get_scroll_y(s_scroller);
    int32_t acc = 0;
    for (int i = 0; i < s_win_n; i++) {
        lv_obj_t *b = lv_obj_get_child(s_scroller, i);
        if (!b) break;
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

static void build_month(void)
{
    int week_start = os_time_week_start();

    lv_obj_t *wk = plain(s_body);
    lv_obj_set_width(wk, LV_PCT(100));
    lv_obj_set_height(wk, 28);
    lv_obj_set_grid_dsc_array(wk, COL7, ROW1);
    lv_obj_set_layout(wk, LV_LAYOUT_GRID);
    for (int i = 0; i < 7; i++) {
        lv_obj_t *l = day_cell(wk, i, 0, os_time_weekday_short((i + week_start) % 7));
        lv_obj_set_style_text_color(l, lv_color_hex(0x8a949e), LV_PART_MAIN);
    }

    s_scroller = lv_obj_create(s_body);
    lv_obj_set_width(s_scroller, LV_PCT(100));
    lv_obj_set_flex_grow(s_scroller, 1);
    lv_obj_set_style_bg_opa(s_scroller, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_scroller, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_scroller, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(s_scroller, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scroll_dir(s_scroller, LV_DIR_VER);
    lv_obj_add_event_cb(s_scroller, on_scroll, LV_EVENT_SCROLL, NULL);

    /* Start with the cursor month in the middle so there is room to scroll
     * both ways before the first fixup is needed. */
    s_win_n = 0;
    int y = s_year, m = s_month;
    cal_add_months(&y, &m, -(WINDOW_MAX / 2));
    for (int i = 0; i < WINDOW_MAX; i++) {
        month_block(s_scroller, y, m, (uint32_t)i);
        s_win_y[i] = y;
        s_win_m[i] = m;
        s_win_n = i + 1;
        if (!cal_add_months(&y, &m, 1)) break;
    }

    lv_obj_update_layout(s_scroller);
    /* scroll_to_view() moves the minimum needed, which left the current month
     * sitting at the bottom edge. Put its top at the top of the viewport. */
    int32_t offset = 0;
    for (int i = 0; i < s_win_n; i++) {
        if (s_win_y[i] == s_year && s_win_m[i] == s_month) {
            lv_obj_scroll_to_y(s_scroller, offset, LV_ANIM_OFF);
            break;
        }
        lv_obj_t *b = lv_obj_get_child(s_scroller, i);
        if (b) offset += lv_obj_get_height(b) + 10;   /* block + its pad_bottom */
    }

    s_foot = lv_label_create(s_body);
    lv_obj_set_width(s_foot, LV_PCT(100));
    lv_obj_set_style_text_color(s_foot, lv_color_hex(0x8a949e), LV_PART_MAIN);
    lv_obj_set_style_pad_top(s_foot, 6, LV_PART_MAIN);
    lv_label_set_text(s_foot, "");
    refresh_foot();
}

/* --- navigation ------------------------------------------------------- */

static void go_up(lv_event_t *ev)
{
    (void)ev;
    if (s_level == LV_YEARS) return;
    os_haptic_click();
    s_level = (s_level == LV_MONTH) ? LV_YEAR : LV_YEARS;
    build();
}

static void step(int delta)
{
    if (s_level == LV_YEAR) {
        int y = s_year + delta;
        if (y < CAL_YEAR_MIN || y > CAL_YEAR_MAX) return;
        s_year = y;
    } else if (s_level == LV_MONTH) {
        if (!cal_add_months(&s_year, &s_month, delta)) return;
    } else {
        return;
    }
    os_haptic_tick();
    build();
}

static void prev_cb(lv_event_t *ev) { (void)ev; step(-1); }
static void next_cb(lv_event_t *ev) { (void)ev; step(1); }

static void today_cb(lv_event_t *ev)
{
    (void)ev;
    os_haptic_click();
    s_year = s_today_y;
    s_month = s_today_m;
    s_sel_y = s_today_y; s_sel_m = s_today_m; s_sel_d = s_today_d;
    s_level = LV_MONTH;
    build();
}

/* Horizontal swipe changes the year, but only where the vertical axis is not
 * already spoken for by a scroll. */
static void on_gesture(lv_event_t *ev)
{
    (void)ev;
    if (s_level != LV_YEAR) return;
    lv_dir_t d = lv_indev_get_gesture_dir(lv_indev_active());
    if (d == LV_DIR_LEFT) step(1);
    else if (d == LV_DIR_RIGHT) step(-1);
}

static void on_resize(lv_event_t *ev)
{
    (void)ev;
    bool ls = landscape();
    if (ls == s_was_landscape) return;
    s_was_landscape = ls;
    build();
}

/* --- shell ------------------------------------------------------------ */

static lv_obj_t *icon_button(lv_obj_t *parent, const char *sym, lv_event_cb_t cb)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_size(b, 38, 34);
    lv_obj_set_style_radius(b, 8, LV_PART_MAIN);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x161b22), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(b, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, sym);
    lv_obj_set_style_text_color(l, lv_color_hex(0xc9d1d9), LV_PART_MAIN);
    lv_obj_center(l);
    return b;
}

static void build(void)
{
    if (!s_root) return;
    lv_obj_clean(s_root);
    s_scroller = NULL;
    s_foot = NULL;

    lv_obj_t *bar = plain(s_root);
    lv_obj_set_width(bar, LV_PCT(100));
    lv_obj_set_height(bar, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_bottom(bar, 8, LV_PART_MAIN);

    lv_obj_t *left = plain(bar);
    lv_obj_set_size(left, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(left, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(left, 8, LV_PART_MAIN);
    lv_obj_add_flag(left, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(left, go_up, LV_EVENT_CLICKED, NULL);

    s_title = lv_label_create(left);
    lv_obj_set_style_text_color(s_title, lv_color_hex(0xe6edf3), LV_PART_MAIN);
    switch (s_level) {
        case LV_YEARS: lv_label_set_text(s_title, T(T_YEARS)); break;
        case LV_YEAR:  lv_label_set_text_fmt(s_title, "%d", s_year); break;
        default:       lv_label_set_text_fmt(s_title, "%s %d",
                                             os_time_month_name(s_month), s_year); break;
    }

    s_up = lv_label_create(left);
    lv_obj_set_style_text_color(s_up, lv_color_hex(0x4c8dff), LV_PART_MAIN);
    if (s_level == LV_YEARS)     lv_label_set_text(s_up, "");
    else if (s_level == LV_YEAR) lv_label_set_text_fmt(s_up, LV_SYMBOL_UP " %s", T(T_YEARS));
    else                         lv_label_set_text_fmt(s_up, LV_SYMBOL_UP " %d", s_year);

    lv_obj_t *right = plain(bar);
    lv_obj_set_size(right, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(right, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(right, 6, LV_PART_MAIN);

    lv_obj_t *today = lv_button_create(right);
    lv_obj_set_height(today, 34);
    lv_obj_set_style_radius(today, 8, LV_PART_MAIN);
    lv_obj_set_style_bg_color(today, lv_color_hex(0x161b22), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(today, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(today, today_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *tl = lv_label_create(today);
    lv_label_set_text(tl, T(T_TODAY));
    lv_obj_set_style_text_color(tl, lv_color_hex(0xc9d1d9), LV_PART_MAIN);
    lv_obj_center(tl);

    if (s_level != LV_YEARS) {
        /* Up/down in the month view, because that is the axis its scroll uses. */
        bool vert = (s_level == LV_MONTH);
        icon_button(right, vert ? LV_SYMBOL_UP : LV_SYMBOL_LEFT, prev_cb);
        icon_button(right, vert ? LV_SYMBOL_DOWN : LV_SYMBOL_RIGHT, next_cb);
    }

    s_body = plain(s_root);
    lv_obj_set_width(s_body, LV_PCT(100));
    lv_obj_set_flex_grow(s_body, 1);
    lv_obj_set_flex_flow(s_body, LV_FLEX_FLOW_COLUMN);

    switch (s_level) {
        case LV_YEARS: build_years(); break;
        case LV_YEAR:  build_year(); break;
        default:       build_month(); break;
    }
}

static void on_create(lv_obj_t *root)
{
    s_root = root;
    read_today();
    s_year = s_today_y;
    s_month = s_today_m;
    s_sel_y = s_today_y; s_sel_m = s_today_m; s_sel_d = s_today_d;
    s_level = LV_MONTH;
    s_was_landscape = landscape();
    s_busy = false;

    lv_obj_set_style_bg_color(root, lv_color_hex(0x0d1117), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 10, LV_PART_MAIN);
    lv_obj_remove_flag(root, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(root, on_resize, LV_EVENT_SIZE_CHANGED, NULL);
    lv_obj_add_event_cb(root, on_gesture, LV_EVENT_GESTURE, NULL);

    build();
}

static void on_destroy(void)
{
    s_root = s_title = s_up = s_body = s_foot = s_scroller = NULL;
    s_win_n = 0;
}

static const char *name(void) { return T(T_NAME); }

static const os_app_t APP = {
    .id = "calendar",
    .name = name,
    .icon = AETHER_SYM_CALENDAR,
    .color = 0xd99e0b,
    .on_create = on_create,
    .on_destroy = on_destroy,
};

void app_calendar_register(void) { os_app_register(&APP); }
