/*
 * Sky — the sun, the moon, the planets and what is coming in the sky, for
 * where the board is and any day from 1900 to 2100 (docs/apps/SKY.md). An
 * external app: built from apps/sky/ and loaded from the microSD
 * (docs/apps/EXTERNAL-APPS.md).
 *
 * sky_astro.c works everything out on the board; only the satellites'
 * orbits are downloaded (sky_sats.c). The position comes from the GPS once and
 * is kept, or is typed in.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "aether/app.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "os_appdata.h"
#include "os_i18n.h"
#include "os_input.h"
#include "os_location.h"
#include "os_metrics.h"
#include "os_modal.h"
#include "os_time.h"
#include "sky_local.h"
#include "sky_sats.h"
#include "sky_ui.h"

#include "sky_i18n_T.inc"

static const char *T(int id)
{
    const char *s = T_STR[os_i18n_lang()][id];
    return s ? s : T_STR[OS_LANG_EN][id];
}

#define NIGHT (-18.0f)
#define NAUTICAL (-12.0f)
#define CIVIL (-6.0f)
#define GOLD_LOW (-4.0f)
#define GOLD_HIGH 6.0f

/* ------------------------------------------------------------------- state */

typedef enum { G_NONE, G_ASK, G_SEARCH, G_OFF } gate_t;
typedef enum { SHOW_MAIN, SHOW_ECLIPSES, SHOW_SHOWERS, SHOW_PHASES, SHOW_SEASONS, SHOW_COUNT } show_t;

static lv_obj_t *s_root;
static lv_timer_t *s_tick;
static bool s_pending;
bool s_wide;
static int s_rw, s_rh;     /* the root's size */
int s_cw, s_ch;     /* what is left inside the margins */
view_t s_view;
static gate_t s_gate;
int s_tab;
static long s_minute;      /* the one the screen was drawn in */

sky_place_t s_place;
static bool s_has_place;
static bool s_manual;      /* typed in, not the GPS's */
static int64_t s_place_at; /* when the GPS gave it; 0 = unknown */
bool s_stars;
static show_t s_show;

#define NO_DAY 1.0 /* no date is this: they are whole days */
double s_day;       /* the day looked at, as sky_utc() of its date */
bool s_follow;      /* it is today, and goes on being it */
static bool s_picked;      /* without a clock: a day was chosen */
static int s_cal_y, s_cal_m;
static int s_year;         /* the year's screen */
static int s_year_day;
static int s_planet;
static double s_sky_t;     /* the instant on the map of the sky */
static double s_sky_day;   /* and the night it belongs to */

static sky_event_t s_ev[SKY_EVENTS_MAX];
static int s_ev_n;
static int s_ev_year;      /* what s_ev holds; 0 = nothing */
static int s_ev_shown;     /* the year on the list */
static sky_event_t s_event; /* the one open */
static sky_place_t s_else;  /* an eclipse seen from another place */
static bool s_has_else;
static bool s_for_else;     /* the position being typed is for that */

static bool s_gps_on;
static int64_t s_gps_until;

live_t s_live;

static lv_obj_t *s_lat, *s_lon, *s_typed;
static lv_obj_t *s_half[2]; /* the letters: N or S, E or W */
static bool s_minus[2];

double now_utc(void)
{
    return os_time_is_set() ? (double)os_time_now() : s_day + 12 * HOUR;
}

/* -------------------------------------------------------------- local time */

static double zone(double t)
{
    char st[48];
    os_time_stamp((long long)floor(t), st, sizeof st);
    return sky_zone_minutes(st, floor(t)) * 60.0;
}

double to_local(double t) { return t + zone(t); }

double to_utc(double local)
{
    const double t = local - zone(local);
    return local - zone(t);
}

double date_of(double t)
{
    return floor(to_local(t) / SKY_DAY) * SKY_DAY;
}

double today(void) { return date_of(now_utc()); }

static double limit_day(double d)
{
    const double first = sky_utc(SKY_YEAR_MIN, 1, 1, 0);
    const double last = sky_utc(SKY_YEAR_MAX, 12, 31, 0);
    if (d < first) {
        return first;
    }
    return d > last ? last : d;
}

static void set_day(double d)
{
    s_day = limit_day(d);
    s_follow = os_time_is_set() && s_day == today();
}

/* -------------------------------------------------------------- formatting */

/* The n-th of "one|two|three". */
const char *nth(const char *list, int n, char *out, size_t cap)
{
    const char *p = list;
    while (n-- > 0) {
        const char *q = strchr(p, '|');
        if (!q) {
            break;
        }
        p = q + 1;
    }
    const char *e = strchr(p, '|');
    snprintf(out, cap, "%.*s", (int)(e ? (size_t)(e - p) : strlen(p)), p);
    return out;
}

static void capital(char *s)
{
    if (s[0] >= 'a' && s[0] <= 'z') {
        s[0] = (char)(s[0] - 'a' + 'A');
    }
}

/* {w} weekday, {d} day, {m} {M} month short and long, {y} year; d is a date
 * as sky_utc() gives it. */
static const char *fmt_date(int id, double d, char *out, size_t cap)
{
    int y;
    int m;
    int day;
    sky_ymd(d, &y, &m, &day);
    size_t n = 0;
    out[0] = '\0';
    for (const char *p = T(id); *p && n + 1 < cap;) {
        if (p[0] != '{' || !p[1] || p[2] != '}') {
            out[n++] = *p++;
            out[n] = '\0';
            continue;
        }
        char part[24];
        switch (p[1]) {
        case 'w': nth(T(T_WEEKDAYS), sky_weekday(d), part, sizeof part); break;
        case 'm': nth(T(T_MONTHS_SHORT), m - 1, part, sizeof part); break;
        case 'M': nth(T(T_MONTHS), m - 1, part, sizeof part); break;
        case 'd': snprintf(part, sizeof part, "%d", day); break;
        default: snprintf(part, sizeof part, "%d", y); break;
        }
        snprintf(out + n, cap - n, "%s", part);
        n = strlen(out);
        p += 3;
    }
    return out;
}

/* The date of an instant. */
static const char *fmt_day(int id, double t, char *out, size_t cap)
{
    return fmt_date(id, date_of(t + 30), out, cap);
}

const char *fmt_short(double t, char *out, size_t cap) { return fmt_day(T_FMT_SHORT, t, out, cap); }

/* To the nearest minute, as the user has the clock. */
const char *fmt_clock(double t, char *out, size_t cap)
{
    if (t <= -1e17) {
        snprintf(out, cap, "–");
        return out;
    }
    char st[48];
    os_time_stamp((long long)floor((t + 30) / 60) * 60, st, sizeof st);
    snprintf(out, cap, "%s", sky_stamp_clock(st));
    return out;
}

void fmt_range(double a, double b, char *out, size_t cap)
{
    char x[16];
    char y[16];
    fmt_clock(a, x, sizeof x);
    fmt_clock(b, y, sizeof y);
    char *am = strchr(x, ' '); /* "9:00 – 9:59 PM": both of them */
    const char *pm = strchr(y, ' ');
    if (am && pm && strcmp(am, pm) == 0) {
        *am = '\0';
    }
    snprintf(out, cap, "%s – %s", x, y);
}

void fmt_length(double s, char *out, size_t cap)
{
    const int m = (int)(s / 60 + 0.5);
    if (m < 60) {
        snprintf(out, cap, "%d min", m);
    } else {
        snprintf(out, cap, "%d h %02d min", m / 60, m % 60);
    }
}

/* With `dec` decimals, one at most, and the language's mark. */
const char *fmt_num(float v, int dec, char *out, size_t cap)
{
    const int x = (int)((v < 0 ? -v : v) * (dec ? 10.0f : 1.0f) + 0.5f);
    const char *sign = v < 0 && x ? "\xE2\x88\x92" : "";
    if (dec) {
        snprintf(out, cap, "%s%d%c%d", sign, x / 10, os_i18n_lang() == OS_LANG_EN ? '.' : ',', x % 10);
    } else {
        snprintf(out, cap, "%s%d", sign, x);
    }
    return out;
}

const char *fmt_dir(float az, char *out, size_t cap)
{
    return nth(T(T_DIRS), (int)(az / 45.0f + 0.5f) & 7, out, cap);
}

/* "26° SO": how high and where. */
static const char *fmt_where(sky_hz_t h, char *out, size_t cap)
{
    char n[8];
    char d[8];
    snprintf(out, cap, "%s° %s", fmt_num(sky_seen(h.alt), 0, n, sizeof n), fmt_dir(h.az, d, sizeof d));
    return out;
}

/* "121° SE": towards where. */
static const char *fmt_bearing(float az, char *out, size_t cap)
{
    char d[8];
    snprintf(out, cap, "%d° %s", (int)(az + 0.5f) % 360, fmt_dir(az, d, sizeof d));
    return out;
}

/* 356700 -> "357 000": the moon's distance needs no more. */
static const char *fmt_thousands(float km, char *out, size_t cap)
{
    snprintf(out, cap, "%d%s000", (int)(km / 1000 + 0.5f), os_i18n_lang() == OS_LANG_EN ? "," : "\xC2\xA0");
    return out;
}

static const char *fmt_place(const sky_place_t *p, int dec, char *out, size_t cap)
{
    const int scale = dec == 4 ? 10000 : 100;
    const int y = (int)(fabsf(p->lat) * (float)scale + 0.5f);
    const int x = (int)(fabsf(p->lon) * (float)scale + 0.5f);
    const char mark = os_i18n_lang() == OS_LANG_EN ? '.' : ',';
    char ns[8];
    char ew[8];
    snprintf(out, cap, "%d%c%0*d° %s · %d%c%0*d° %s", y / scale, mark, dec, y % scale,
        nth(T(T_DIRS), p->lat < 0 ? 4 : 0, ns, sizeof ns), x / scale, mark, dec, x % scale,
        nth(T(T_DIRS), p->lon < 0 ? 6 : 2, ew, sizeof ew));
    return out;
}

/* -------------------------------------------------------------------- kept */

#define FILE_NAME    "settings"
#define FILE_VERSION 1
#define FILE_SIZE    24

static void settings_load(void)
{
    uint8_t b[FILE_SIZE];
    s_has_place = s_manual = false;
    s_stars = true;
    s_show = SHOW_MAIN;
    s_place_at = 0;
    sats_options_set(0);
    if (os_appdata_read(FILE_NAME, b, sizeof b) != FILE_SIZE || b[0] != FILE_VERSION) {
        return;
    }
    s_manual = b[1] & 1;
    s_stars = b[1] & 2;
    s_has_place = b[1] & 4;
    s_show = b[2] < SHOW_COUNT ? (show_t)b[2] : SHOW_MAIN;
    sats_options_set(b[3]);
    memcpy(&s_place, b + 4, sizeof s_place);
    memcpy(&s_place_at, b + 12, sizeof s_place_at);
    if (!(fabsf(s_place.lat) <= 90 && fabsf(s_place.lon) <= 180)) {
        s_has_place = false;
    }
}

void settings_save(void)
{
    uint8_t b[FILE_SIZE] = {FILE_VERSION, (uint8_t)((s_manual ? 1 : 0) | (s_stars ? 2 : 0) | (s_has_place ? 4 : 0)),
        (uint8_t)s_show, sats_options()};
    memcpy(b + 4, &s_place, sizeof s_place);
    memcpy(b + 12, &s_place_at, sizeof s_place_at);
    os_appdata_write(FILE_NAME, b, sizeof b);
}

/* ---------------------------------------------------------------- pictures */

#define PICS (SKY_EVENTS_MAX + 8) /* a year of events, one each */
static lv_image_dsc_t s_dsc[PICS];
static int s_pics;

static void pics_free(void)
{
    while (s_pics > 0) {
        heap_caps_free((void *)(uintptr_t)s_dsc[--s_pics].data);
        s_dsc[s_pics].data = NULL;
    }
}

/* A picture to paint on, in the background's colour. Without memory it is
 * empty, and painting on it does nothing. */
lv_obj_t *picture(lv_obj_t *parent, int w, int h, uint32_t bg, sky_pic_t *out)
{
    lv_obj_t *img = lv_image_create(parent);
    lv_obj_set_size(img, w, h);
    lv_obj_set_clickable(img, false);
    *out = (sky_pic_t){0};
    const size_t bytes = (size_t)w * (size_t)h * 2;
    uint16_t *px = s_pics < PICS ? heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM) : NULL;
    if (!px) {
        return img;
    }
    lv_image_dsc_t *d = &s_dsc[s_pics++];
    memset(d, 0, sizeof *d);
    d->header.magic = LV_IMAGE_HEADER_MAGIC;
    d->header.cf = LV_COLOR_FORMAT_RGB565;
    d->header.w = (uint16_t)w;
    d->header.h = (uint16_t)h;
    d->header.stride = (uint16_t)(w * 2);
    d->data_size = (uint32_t)bytes;
    d->data = (const uint8_t *)px;
    *out = (sky_pic_t){px, w, h};
    sky_fill(out, 0, 0, w, h, bg, 1);
    lv_image_set_src(img, d);
    return img;
}

/* ----------------------------------------------------------------- widgets */

lv_obj_t *box(lv_obj_t *parent, uint32_t bg, int radius)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_set_style_bg_color(o, lv_color_hex(bg), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(o, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(o, radius, LV_PART_MAIN);
    lv_obj_set_style_pad_all(o, 0, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(o, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(o, false);
    lv_obj_set_clickable(o, false);
    return o;
}

lv_obj_t *text(lv_obj_t *parent, const char *s, const lv_font_t *font, uint32_t colour)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, lv_color_hex(colour), LV_PART_MAIN);
    lv_label_set_text(l, s);
    return l;
}

lv_obj_t *wrap_text(lv_obj_t *parent, const char *s, const lv_font_t *font, uint32_t colour)
{
    lv_obj_t *l = text(parent, s, font, colour);
    lv_obj_set_width(l, lv_pct(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    return l;
}

/* One line, as wide as what is left of its row. */
lv_obj_t *fit_text(lv_obj_t *parent, const char *s, const lv_font_t *font, uint32_t colour)
{
    lv_obj_t *l = text(parent, s, font, colour);
    lv_obj_set_flex_grow(l, 1);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_height(l, font->line_height);
    return l;
}

void set_text(lv_obj_t *l, const char *s)
{
    if (l && strcmp(lv_label_get_text(l), s) != 0) {
        lv_label_set_text(l, s);
    }
}

static lv_obj_t *flex(lv_obj_t *parent, lv_flex_flow_t flow, int gap)
{
    lv_obj_t *o = box(parent, 0, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_width(o, lv_pct(100));
    lv_obj_set_height(o, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(o, flow);
    lv_obj_set_style_pad_row(o, gap, LV_PART_MAIN);
    lv_obj_set_style_pad_column(o, gap, LV_PART_MAIN);
    if (flow == LV_FLEX_FLOW_ROW) {
        lv_obj_set_flex_align(o, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    }
    return o;
}

lv_obj_t *row(lv_obj_t *parent, int gap) { return flex(parent, LV_FLEX_FLOW_ROW, gap); }
lv_obj_t *col(lv_obj_t *parent, int gap) { return flex(parent, LV_FLEX_FLOW_COLUMN, gap); }

/* A column that takes what is left of its row. */
lv_obj_t *grow_col(lv_obj_t *parent, int gap)
{
    lv_obj_t *c = col(parent, gap);
    lv_obj_set_width(c, 1);
    lv_obj_set_flex_grow(c, 1);
    return c;
}

lv_obj_t *card(lv_obj_t *parent, uint32_t bg, int pad_hor, int pad_ver, int gap)
{
    lv_obj_t *c = col(parent, gap);
    lv_obj_set_style_bg_color(c, lv_color_hex(bg), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(c, 16, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(c, pad_hor, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(c, pad_ver, LV_PART_MAIN);
    return c;
}

void rule_above(lv_obj_t *parent)
{
    lv_obj_t *l = box(parent, C_LINE, 0);
    lv_obj_set_size(l, lv_pct(100), 1);
}

lv_obj_t *button(lv_obj_t *parent, int h, uint32_t bg, action_t a, int v)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_style_bg_color(b, lv_color_hex(bg), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(b, h / 2, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(b, 0, LV_PART_MAIN);
    lv_obj_set_height(b, h);
    lv_obj_add_event_cb(b, act_cb, LV_EVENT_CLICKED, ACT(a, v));
    if (h < OS_TOUCH_FLOOR) {
        lv_obj_set_ext_click_area(b, (OS_TOUCH_FLOOR - h) / 2);
    }
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(b, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(b, 8, LV_PART_MAIN);
    return b;
}

lv_obj_t *chip(lv_obj_t *parent, const char *sym, const char *s, const lv_font_t *font, bool on, action_t a, int v)
{
    lv_obj_t *b = button(parent, OS_CHIP_H, on ? C_SUN : C_BTN, a, v);
    lv_obj_set_style_pad_hor(b, 18, LV_PART_MAIN);
    if (sym) {
        text(b, sym, &aether_icons_28, on ? C_DARK : C_TEXT);
    }
    if (s) {
        text(b, s, font, on ? C_DARK : C_TEXT);
    }
    return b;
}

static lv_obj_t *round_button(lv_obj_t *parent, const char *sym, action_t a, int v)
{
    lv_obj_t *b = button(parent, OS_CHIP_H, C_BTN, a, v);
    lv_obj_set_width(b, OS_CHIP_H);
    lv_obj_set_style_pad_hor(b, 0, LV_PART_MAIN);
    text(b, sym, &aether_icons_28, C_TEXT);
    return b;
}

lv_obj_t *wide_button(lv_obj_t *parent, const char *s, bool on, action_t a, int v)
{
    lv_obj_t *b = button(parent, s_wide ? OS_TOUCH_FLOOR : OS_ROW_MIN, on ? C_SUN : C_BTN, a, v);
    lv_obj_set_width(b, lv_pct(100));
    text(b, s, F26, on ? C_DARK : C_TEXT);
    return b;
}

static void pair(lv_obj_t *parent, const char *k, const char *v)
{
    lv_obj_t *r = row(parent, 16);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    text(r, k, F20, C_DIM);
    lv_obj_t *l = text(r, v, F26, C_TEXT);
    lv_obj_set_flex_grow(l, 1);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
}

/* One of three side by side: what, when, where. */
lv_obj_t *fact(lv_obj_t *parent, const char *k, const char *v, const char *where, bool hot)
{
    lv_obj_t *c = card(parent, hot ? C_WARM : C_CARD, 14, s_wide ? 8 : 12, 2);
    lv_obj_set_width(c, 1);
    lv_obj_set_flex_grow(c, 1);
    fit_text(row(c, 0), k, F20, hot ? C_SUN : C_DIM);
    lv_obj_t *l = text(c, v, strlen(v) > 5 ? F26 : F32, C_TEXT);
    lv_obj_set_height(l, F32->line_height); /* so the three are as tall */
    fit_text(row(c, 0), where, F20, C_DIM);
    return c;
}

lv_obj_t *scroller(lv_obj_t *parent, int gap)
{
    lv_obj_t *o = col(parent, gap);
    lv_obj_set_clickable(o, true);
    lv_obj_set_scrollable(o, true);
    lv_obj_set_scroll_dir(o, LV_DIR_VER);
    lv_obj_set_flex_grow(o, 1);
    lv_obj_set_style_pad_bottom(o, 8, LV_PART_MAIN);
    return o;
}

/* Upright one column holds both; sideways they go side by side, the left one
 * `left` wide. */
void split(lv_obj_t *body, int left, lv_obj_t **a, lv_obj_t **b)
{
    if (!s_wide) {
        *a = *b = body;
        return;
    }
    lv_obj_t *r = row(body, 20);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    *a = col(r, 12);
    lv_obj_set_width(*a, left);
    *b = grow_col(r, 12);
}

/* A title and, at the end of its row, something else. */
lv_obj_t *heading(lv_obj_t *page, const char *title, const char *right)
{
    lv_obj_t *r = row(page, 12);
    lv_obj_set_height(r, OS_CHIP_H);
    fit_text(r, title, F32, C_TEXT);
    if (right) {
        text(r, right, F20, C_DIM);
    }
    return r;
}

/* ---------------------------------------------------- a finger on a drawing */

typedef enum { SCRUB_DAY, SCRUB_YEAR, SCRUB_SKY, SCRUB_ECLIPSE } scrub_t;
static void scrub_cb(lv_event_t *e);

/* An invisible slider over a drawing: where the finger is, from 0 to max. */
static lv_obj_t *scrub(lv_obj_t *over, int w, int h, int max, int value, scrub_t what)
{
    lv_obj_t *s = lv_slider_create(over);
    lv_obj_set_pos(s, 0, 0);
    lv_obj_set_size(s, w, h);
    lv_slider_set_range(s, 0, max);
    lv_slider_set_value(s, value, LV_ANIM_OFF);
    lv_obj_set_style_bg_opa(s, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s, LV_OPA_TRANSP, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(s, LV_OPA_TRANSP, LV_PART_KNOB);
    lv_obj_set_style_shadow_width(s, 0, LV_PART_KNOB);
    lv_obj_set_style_border_width(s, 0, LV_PART_KNOB);
    lv_obj_add_event_cb(s, scrub_cb, LV_EVENT_VALUE_CHANGED, (void *)(uintptr_t)what);
    return s;
}

/* The slider people see. */
static void bar(lv_obj_t *parent, int max, int value, scrub_t what)
{
    lv_obj_t *r = row(parent, 0);
    lv_obj_set_height(r, 36);
    lv_obj_set_style_pad_hor(r, 14, LV_PART_MAIN);
    lv_obj_t *s = lv_slider_create(r);
    lv_obj_set_flex_grow(s, 1);
    lv_obj_set_height(s, 8);
    lv_slider_set_range(s, 0, max);
    lv_slider_set_value(s, value, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(s, lv_color_hex(C_BTN), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s, lv_color_hex(C_SUN), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s, lv_color_hex(C_SUN), LV_PART_KNOB);
    lv_obj_set_style_pad_all(s, 12, LV_PART_KNOB);
    lv_obj_set_ext_click_area(s, (OS_TOUCH_FLOOR - 8) / 2);
    lv_obj_add_event_cb(s, scrub_cb, LV_EVENT_VALUE_CHANGED, (void *)(uintptr_t)what);
}

/* ---------------------------------------------------------------- the chart */

static float chart_y(float alt)
{
    return 8 + (s_live.hi - alt) / (s_live.hi - s_live.lo) * (float)(s_live.h - 16);
}

static float chart_x(double t)
{
    return (float)((t - s_live.a) / (s_live.b - s_live.a)) * (float)s_live.w;
}

/* How high things are between a and b, over the colour of the sky. Leaves
 * the scale in s_live for what is put on it. */
static lv_obj_t *chart(lv_obj_t *parent, int w, int h, double a, double b, float lo, float hi)
{
    lv_obj_t *o = box(parent, 0, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_size(o, w, h);
    s_live.a = a;
    s_live.b = b;
    s_live.lo = lo;
    s_live.hi = hi;
    s_live.w = w;
    s_live.h = h;
    s_live.img = picture(o, w, h, C_BG, &s_live.pic);
    const sky_target_t sun = {SKY_SUN, 0, 0};
    enum { STEPS = 48 };
    float alt[STEPS + 1];
    for (int i = 0; i <= STEPS; i++) {
        alt[i] = sky_hz(&sun, a + (b - a) * i / STEPS, &s_place).alt;
    }
    const int ground = (int)chart_y(0);
    for (int x = 0; x < w; x++) {
        const float f = (float)x / (float)w * STEPS;
        const int i = (int)f;
        const uint32_t c = sky_colour(alt[i] + (alt[i + 1] - alt[i]) * (f - (float)i));
        sky_fill(&s_live.pic, x, 0, 1, ground, c, 1);
        sky_fill(&s_live.pic, x, ground, 1, h - ground, sky_mix(c, 0x05080c, 0.5f), 1);
    }
    sky_fill(&s_live.pic, 0, ground - 1, w, 2, 0xffffff, 0.55f);
    return o;
}

static void chart_curve(const sky_target_t *what, uint32_t c, float width, bool dotted)
{
    enum { STEPS = 96 };
    const float dx = (float)s_live.w / STEPS;
    float y0 = 0;
    float to_dot = 0;
    for (int i = 0; i <= STEPS; i++) {
        const float y = chart_y(sky_hz(what, s_live.a + (s_live.b - s_live.a) * i / STEPS, &s_place).alt);
        const float x = (float)i * dx;
        if (i && y0 < (float)s_live.h && y < (float)s_live.h) {
            if (dotted) {
                const float length = sqrtf(dx * dx + (y - y0) * (y - y0));
                const float gap = 3 * width;
                const int dots = to_dot < length ? (int)((length - to_dot) / gap) + 1 : 0;
                for (int k = 0; k < dots; k++) {
                    const float f = (to_dot + (float)k * gap) / length;
                    sky_disc(&s_live.pic, x - dx * (1 - f), y0 + (y - y0) * f, width / 2, c, 0.9f);
                }
                to_dot += (float)dots * gap - length;
            } else {
                sky_line(&s_live.pic, x - dx, y0, x, y, width, c, 1);
            }
        }
        y0 = y;
    }
}

/* Centred on x, inside the drawing. */
static lv_obj_t *chart_text(lv_obj_t *o, float x, float y, const char *s, uint32_t c)
{
    lv_obj_t *l = text(o, s, F20, c);
    lv_obj_update_layout(l);
    const float w = (float)lv_obj_get_width(l);
    float left = x - w / 2;
    left = left > (float)s_live.w - w - 8 ? (float)s_live.w - w - 8 : left;
    lv_obj_set_pos(l, (int)(left < 8 ? 8 : left), (int)(y < 4 ? 4 : y));
    return l;
}

static void chart_hours(lv_obj_t *o, int every)
{
    sky_round(&s_live.pic, 16, C_BG);
    const double first = ceil(to_local(s_live.a) / (every * HOUR)) * every * HOUR;
    const int marks = (int)ceil((to_local(s_live.b) - first) / (every * HOUR));
    for (int i = 0; i < marks; i++) {
        const double t = to_utc(first + i * every * HOUR);
        const float x = chart_x(t);
        if (x < 28 || x > (float)s_live.w - 28) {
            continue;
        }
        char s[16];
        fmt_clock(t, s, sizeof s);
        char *colon = strchr(s, ':'); /* "18:00" -> "18", "6:00 PM" -> "6 PM" */
        if (colon && strlen(colon) >= 3) {
            memmove(colon, colon + 3, strlen(colon + 3) + 1);
        }
        chart_text(o, x, (float)s_live.h - 32, s, C_TEXT);
    }
}

static lv_obj_t *chart_dot(lv_obj_t *o, uint32_t c)
{
    lv_obj_t *halo = box(o, c, 24);
    lv_obj_set_size(halo, 48, 48);
    lv_obj_set_style_bg_opa(halo, LV_OPA_30, LV_PART_MAIN);
    lv_obj_t *d = box(halo, c, 13);
    lv_obj_set_size(d, 26, 26);
    lv_obj_center(d);
    return halo;
}

static void dot_move(lv_obj_t *dot, double t, float alt)
{
    lv_obj_set_pos(dot, (int)chart_x(t) - 24, (int)chart_y(alt) - 24);
}

static void legend(lv_obj_t *parent, uint32_t c, const char *solid, const char *dotted)
{
    lv_obj_t *r = row(parent, 12);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *l = box(r, c, 2);
    lv_obj_set_size(l, 24, 5);
    text(r, solid, F20, C_DIM);
    for (int i = 0; i < 3; i++) {
        l = box(r, C_MOON, 2);
        lv_obj_set_size(l, 4, 4);
    }
    text(r, dotted, F20, C_DIM);
}

/* ------------------------------------------------------------ the tabs' head */

/* Of the row, sideways, for the date and the settings. */
#define TABS_ROOM 476

static void head(lv_obj_t *page)
{
    static const int TAB_T[TABS] = {T_SUN, T_MOON, T_PLANETS, T_EVENTS, T_SATS};
    lv_obj_t *top = row(page, 12);
    /* The tabs scroll sideways where a language's do not fit. */
    lv_obj_t *tabs = row(top, 8);
    lv_obj_set_width(tabs, s_wide ? s_cw - TABS_ROOM : s_cw);
    lv_obj_set_scrollable(tabs, true);
    lv_obj_set_scroll_dir(tabs, LV_DIR_HOR);
    lv_obj_set_style_bg_opa(tabs, LV_OPA_TRANSP, LV_PART_SCROLLBAR);
    lv_obj_t *on = NULL;
    int used = 0;
    for (int i = 0; i < TABS; i++) {
        lv_obj_t *c = chip(tabs, NULL, T(TAB_T[i]), F20, i == s_tab, A_TAB, i);
        lv_obj_set_style_pad_hor(c, s_wide ? 16 : 14, LV_PART_MAIN);
        lv_obj_update_layout(c);
        used += lv_obj_get_width(c) + 8;
        on = i == s_tab ? c : on;
    }
    if (used - 8 > lv_obj_get_width(tabs)) {
        lv_obj_scroll_to_view(on, LV_ANIM_OFF);
    } else if (!s_wide) {
        lv_obj_set_flex_align(tabs, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    }
    lv_obj_t *r = top;
    if (s_wide) {
        lv_obj_t *gap = row(top, 0);
        lv_obj_set_width(gap, 1);
        lv_obj_set_flex_grow(gap, 1);
    } else {
        r = row(page, 16);
    }
    if (s_tab == TAB_EVENTS) {
        char y[8];
        snprintf(y, sizeof y, "%d", s_ev_shown);
        round_button(r, AETHER_SYM_CHEVRON_LEFT, A_LIST_YEAR_BY, -1);
        text(r, y, F26, C_TEXT);
        round_button(r, AETHER_SYM_CHEVRON, A_LIST_YEAR_BY, 1);
        static const int SHOW_T[SHOW_COUNT] = {T_SHOW_MAIN, T_SHOW_ECLIPSES, T_SHOW_SHOWERS_SHORT, T_SHOW_PHASES_SHORT, T_SHOW_SEASONS};
        lv_obj_t *f = chip(r, AETHER_SYM_SORT, T(SHOW_T[s_show]), F20, s_show != SHOW_MAIN, A_FILTER, 0);
        if (!s_wide) {
            lv_obj_set_flex_grow(f, 1);
        }
        return;
    }
    char d[40];
    char s[56];
    int y;
    int y1;
    int m;
    int k;
    sky_ymd(s_day, &y, &m, &k);
    sky_ymd(today(), &y1, &m, &k);
    fmt_date(y == y1 ? T_FMT_SHORT : T_FMT_FULL, s_day, d, sizeof d);
    snprintf(s, sizeof s, s_follow ? T(T_TODAY) : "%s", d);
    round_button(r, AETHER_SYM_CHEVRON_LEFT, A_PREV, 0);
    lv_obj_t *c = chip(r, AETHER_SYM_CALENDAR, s, F26, false, A_CAL, 0);
    if (s_wide) {
        lv_obj_set_width(c, 220);
    } else {
        lv_obj_set_flex_grow(c, 1);
    }
    lv_obj_set_style_pad_hor(c, 8, LV_PART_MAIN);
    round_button(r, AETHER_SYM_CHEVRON, A_NEXT, 0);
    round_button(r, AETHER_SYM_SETTINGS, A_SETTINGS, 0);
}

/* ------------------------------------------------------------------ the sun */

static const sky_target_t SUN = {SKY_SUN, 0, 0};
static const sky_target_t MOON = {SKY_MOON, 0, 0};

/* When the sun crosses an altitude on each side of its noon. */
typedef struct {
    double noon;
    float high, low; /* the day's highest and lowest */
    double up[6], down[6];
} sun_day_t;
static const float LEVELS[6] = {NIGHT, NAUTICAL, CIVIL, GOLD_LOW, SKY_RISE_SUN, GOLD_HIGH};
enum { L_NIGHT, L_NAUTICAL, L_CIVIL, L_GOLD, L_RISE, L_HIGH };

static void sun_day(double date, sun_day_t *d)
{
    const double mid = to_utc(date + 12 * HOUR);
    d->noon = sky_highest(&SUN, mid - 6 * HOUR, mid + 6 * HOUR, &s_place);
    d->high = sky_hz(&SUN, d->noon, &s_place).alt;
    d->low = sky_hz(&SUN, d->noon + 12 * HOUR, &s_place).alt;
    for (int i = 0; i < 6; i++) {
        sky_cross_t x[3];
        d->up[i] = d->down[i] = NEVER;
        const int n = sky_alt_crossings(&SUN, LEVELS[i], d->noon - 12 * HOUR, d->noon + 12 * HOUR, &s_place, x, 3);
        for (int k = 0; k < n; k++) {
            *(x[k].up ? &d->up[i] : &d->down[i]) = x[k].t;
        }
    }
}

static void sun_row(lv_obj_t *c, const char *am, const char *name, const char *pm, bool hot)
{
    rule_above(c);
    lv_obj_t *r = row(c, 4);
    lv_obj_set_height(r, s_wide ? 38 : 45);
    const lv_font_t *f = hot ? F26 : F20;
    if (!pm) { /* one stretch around noon */
        lv_obj_set_flex_align(r, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        text(r, name, F20, C_DIM);
        text(r, am, F20, C_TEXT);
        return;
    }
    lv_obj_t *l = text(r, am, f, hot ? C_SUN : C_TEXT);
    lv_obj_set_flex_grow(l, 1);
    text(r, name, F20, hot ? C_SUN : C_DIM);
    l = text(r, pm, f, hot ? C_SUN : C_TEXT);
    lv_obj_set_flex_grow(l, 1);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
}

/* The stretch between two altitudes, morning and evening: in one piece when
 * the sun does not reach the upper one. */
static void sun_band(lv_obj_t *c, const sun_day_t *d, int lo, int hi, const char *name)
{
    char am[48];
    char pm[48];
    char t[16];
    if (d->high < LEVELS[lo] || d->low > LEVELS[hi]) {
        return;
    }
    if (d->up[hi] <= NEVER) {
        if (d->up[lo] > NEVER) {
            fmt_range(d->up[lo], d->down[lo], am, sizeof am);
            sun_row(c, am, name, NULL, false);
        }
        return;
    }
    if (d->up[lo] <= NEVER) { /* it never gets darker than this */
        snprintf(am, sizeof am, T(T_UNTIL), fmt_clock(d->up[hi], t, sizeof t));
        snprintf(pm, sizeof pm, T(T_FROM), fmt_clock(d->down[hi], t, sizeof t));
    } else {
        fmt_range(d->up[lo], d->up[hi], am, sizeof am);
        fmt_range(d->down[hi], d->down[lo], pm, sizeof pm);
    }
    sun_row(c, am, name, pm, false);
}

static void sun_table(lv_obj_t *parent, const sun_day_t *d)
{
    char am[48];
    char pm[48];
    char t[16];
    lv_obj_t *c = card(parent, C_CARD, 20, 6, 0);
    lv_obj_t *h = row(c, 0);
    lv_obj_set_height(h, s_wide ? 30 : 34);
    lv_obj_set_flex_align(h, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    text(h, T(T_MORNING), F20, C_DIM);
    text(h, T(T_EVENING), F20, C_DIM);
    if (d->up[L_NIGHT] > NEVER) {
        snprintf(am, sizeof am, T(T_UNTIL), fmt_clock(d->up[L_NIGHT], t, sizeof t));
        snprintf(pm, sizeof pm, T(T_FROM), fmt_clock(d->down[L_NIGHT], t, sizeof t));
        sun_row(c, am, T(T_DARK), pm, false);
    }
    sun_band(c, d, L_NAUTICAL, L_CIVIL, T(T_NAUTICAL));
    sun_band(c, d, L_CIVIL, L_GOLD, T(T_BLUE));
    sun_band(c, d, L_GOLD, L_HIGH, T(T_GOLDEN));
    if (d->up[L_RISE] > NEVER) {
        fmt_clock(d->up[L_RISE], am, sizeof am);
        fmt_clock(d->down[L_RISE], pm, sizeof pm);
        sun_row(c, am, T(T_RISE_SET), pm, true);
        fmt_bearing(sky_hz(&SUN, d->up[L_RISE], &s_place).az, am, sizeof am);
        fmt_bearing(sky_hz(&SUN, d->down[L_RISE], &s_place).az, pm, sizeof pm);
        sun_row(c, am, T(T_DIRECTION), pm, false);
    }
}

/* The next golden or blue hour, or the evening's golden one on another day. */
static void sun_next(lv_obj_t *parent, const sun_day_t *d)
{
    const struct {
        int name;
        double a, b;
    } W[] = {
        {T_BLUE, d->up[L_CIVIL], d->up[L_GOLD]}, {T_GOLDEN, d->up[L_GOLD], d->up[L_HIGH]},
        {T_GOLDEN, d->down[L_HIGH], d->down[L_GOLD]}, {T_BLUE, d->down[L_GOLD], d->down[L_CIVIL]},
    };
    const double now = now_utc();
    int k = -1;
    for (int i = 0; s_follow && i < 4 && k < 0; i++) {
        if (W[i].a > NEVER && W[i].b > now) {
            k = i;
        }
    }
    const bool timed = k >= 0;
    k = timed ? k : 2;
    if (W[k].a <= NEVER || W[k].b <= NEVER) {
        return;
    }
    char s[64];
    char v[48];
    char name[32];
    snprintf(name, sizeof name, "%s", T(W[k].name));
    if (os_i18n_lang() != OS_LANG_DE && name[0] >= 'A' && name[0] <= 'Z') { /* inside a sentence */
        name[0] = (char)(name[0] - 'A' + 'a');
    }
    lv_obj_t *c = card(parent, C_WARM, 20, s_wide ? 10 : 14, 0);
    lv_obj_t *r = row(c, 16);
    sky_pic_t p;
    picture(r, 40, 40, C_WARM, &p);
    sky_icon(&p, 20, 20, 40, SKY_IC_SUN, C_SUN, 0);
    lv_obj_t *l = grow_col(r, 2);
    const bool running = timed && W[k].a <= now;
    if (timed) {
        snprintf(s, sizeof s, T(running ? T_NOW_IS : T_NEXT_IS), name);
    } else {
        snprintf(s, sizeof s, "%s", T(T_GOLDEN_EVENING));
    }
    fit_text(row(l, 0), s, F20, C_SUN);
    fmt_range(W[k].a, W[k].b, v, sizeof v);
    text(l, v, s_wide || strlen(v) > 16 ? F26 : F32, C_TEXT);
    if (timed) {
        l = col(r, 2);
        lv_obj_set_width(l, LV_SIZE_CONTENT);
        lv_obj_set_flex_align(l, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_START);
        text(l, T(running ? T_LEFT : T_IN), F20, C_DIM);
        fmt_length((running ? W[k].b : W[k].a) - now, v, sizeof v);
        text(l, v, F26, C_TEXT);
    }
}

/* Where the sun stays down, or up, all day: until when. */
static void sun_never(lv_obj_t *parent, const sun_day_t *d)
{
    const bool down = d->high < SKY_RISE_SUN;
    char s[160] = "";
    char day[48];
    char a[16];
    char b[16];
    if (down && d->up[L_CIVIL] > NEVER) {
        snprintf(s, sizeof s, T(T_SOME_LIGHT), fmt_clock(d->up[L_CIVIL], a, sizeof a), fmt_clock(d->down[L_CIVIL], b, sizeof b));
    }
    for (int i = 1; i < 200; i++) {
        const float alt = sky_hz(&SUN, (down ? d->noon : d->noon + 12 * HOUR) + i * SKY_DAY, &s_place).alt;
        if ((alt < SKY_RISE_SUN) != down) {
            fmt_date(T_FMT_LONG, s_day + i * SKY_DAY, day, sizeof day);
            const size_t n = strlen(s);
            snprintf(s + n, sizeof s - n, T(down ? T_BACK_ON : T_SETS_ON), day);
            break;
        }
    }
    lv_obj_t *c = card(parent, C_NOTE, 20, 14, 4);
    wrap_text(c, T(down ? T_NO_SUN : T_NO_NIGHT), F26, C_TEXT);
    wrap_text(c, s, F20, C_DIM);
}

static void day_label(double t)
{
    char w[24];
    char c[16];
    char s[64];
    const sky_hz_t h = sky_hz(&SUN, t, &s_place);
    snprintf(s, sizeof s, T(T_AT), fmt_where(h, w, sizeof w), fmt_clock(t, c, sizeof c));
    set_text(s_live.text, s);
    lv_obj_update_layout(s_live.text);
    const int tw = lv_obj_get_width(s_live.text);
    int x = (int)chart_x(t) - tw / 2;
    x = x > s_live.w - tw - 8 ? s_live.w - tw - 8 : x;
    const int y = (int)chart_y(h.alt) - 56;
    lv_obj_set_pos(s_live.text, x < 8 ? 8 : x, y < 4 ? (int)chart_y(h.alt) + 26 : y);
}

static void day_length(lv_obj_t *parent, const sun_day_t *d)
{
    char s[64];
    char v[32];
    lv_obj_t *c = grow_col(parent, 2);
    if (d->up[L_RISE] <= NEVER) {
        char h[8];
        text(c, T(T_NOON), s_wide ? F20 : F26, C_TEXT);
        snprintf(s, sizeof s, "%s · %s°", fmt_clock(d->noon, v, sizeof v), fmt_num(d->high, 1, h, sizeof h));
        text(c, s, F20, C_DIM);
        return;
    }
    const double length = d->down[L_RISE] - d->up[L_RISE];
    fmt_length(length, v, sizeof v);
    snprintf(s, sizeof s, T(T_DAY_OF), v);
    text(c, s, s_wide ? F20 : F26, C_TEXT);
    sky_cross_t x[3];
    if (sky_alt_crossings(&SUN, SKY_RISE_SUN, d->noon - 1.5 * SKY_DAY, d->noon - 0.5 * SKY_DAY, &s_place, x, 3) == 2 && x[0].up) {
        const int more = (int)floor(length - (x[1].t - x[0].t) + 0.5);
        const int a = more < 0 ? -more : more;
        if (a < 100) {
            snprintf(v, sizeof v, "%d s", a);
        } else {
            snprintf(v, sizeof v, "%d min %02d s", a / 60, a % 60);
        }
        snprintf(s, sizeof s, T(more < 0 ? T_LESS_THAN : T_MORE_THAN), v);
        text(c, s, F20, C_DIM);
    }
}

static void build_sun(lv_obj_t *body)
{
    sun_day_t d;
    sun_day(s_day, &d);
    const bool never = d.up[L_RISE] <= NEVER;
    lv_obj_t *a;
    lv_obj_t *b;
    const int w = s_wide ? s_cw * 53 / 100 : s_cw;
    split(body, w, &a, &b);
    const int extra = s_wide ? s_ch - 472 : s_ch - 960;
    int h = s_wide ? 250 : 232;
    h += never && !s_wide ? 60 : 0;
    h += extra > 0 ? extra : 0;
    const double t0 = d.noon - 12 * HOUR;
    const float top = (d.high > 0 ? d.high : 0) + 45; /* room for the label over the noon */
    lv_obj_t *o = chart(a, w, h, t0, t0 + SKY_DAY, never ? -50.0f : -45.0f, top);
    chart_curve(&MOON, C_MOON, 4, true);
    chart_curve(&SUN, C_SUN, 5, false);
    chart_hours(o, 6);
    char s[16];
    if (!never) {
        chart_text(o, chart_x(d.up[L_RISE]) - 36, chart_y(0) - 28, fmt_clock(d.up[L_RISE], s, sizeof s), 0xffffff);
        chart_text(o, chart_x(d.down[L_RISE]) + 36, chart_y(0) - 28, fmt_clock(d.down[L_RISE], s, sizeof s), 0xffffff);
    }
    s_live.dot = chart_dot(o, C_SUN);
    s_live.text = text(o, "", F20, 0xffffff);
    const double now = now_utc();
    const bool on_it = s_follow && now > t0 && now < t0 + SKY_DAY;
    const double at = on_it ? now : d.noon;
    dot_move(s_live.dot, at, sky_hz(&SUN, at, &s_place).alt);
    day_label(d.noon);
    scrub(o, w, h, w - 1, (int)chart_x(at), SCRUB_DAY);
    legend(a, C_SUN, T(T_SUN), T(T_MOON));
    if (never) {
        sun_never(b, &d);
    } else {
        sun_next(b, &d);
    }
    sun_table(b, &d);
    lv_obj_t *foot = row(a, 16);
    day_length(foot, &d);
    chip(foot, AETHER_SYM_SPECTRUM, T(T_YEAR), F20, false, A_YEAR, 0);
}

/* ----------------------------------------------------------------- the year */

static void year_day_texts(void)
{
    char s[64];
    char v[32];
    const double date = sky_utc(s_year, 1, 1, 0) + s_year_day * SKY_DAY;
    fmt_date(T_FMT_LONG, date, s, sizeof s);
    capital(s);
    set_text(s_live.title, s);
    sun_day_t d;
    sun_day(date, &d);
    if (d.up[L_RISE] <= NEVER) {
        set_text(s_live.value, T(d.high < SKY_RISE_SUN ? T_NO_SUN_DAY : T_NO_NIGHT_DAY));
        set_text(s_live.text, "");
    } else {
        fmt_range(d.up[L_RISE], d.down[L_RISE], s, sizeof s);
        set_text(s_live.value, s);
        fmt_length(d.down[L_RISE] - d.up[L_RISE], v, sizeof v);
        snprintf(s, sizeof s, T(T_OF_LIGHT), v);
        set_text(s_live.text, s);
    }
    lv_obj_set_pos(s_live.line, s_year_day * (s_live.w - 1) / 365 - 1, 0);
}

/* Each column a day, each row an hour: the colour is how dark it is. */
static void year_picture(const sky_pic_t *p)
{
    static const uint32_t C[] = {0x0a0f22, 0x101a3a, 0x1f2f63, 0x50548c, 0x4d86bd};
    const float at[] = {NIGHT, NAUTICAL, CIVIL, SKY_RISE_SUN};
    const float rad = 0.0174532925f;
    const double jan = sky_utc(s_year, 1, 1, 0);
    for (int x = 0; x < p->w; x++) {
        const double mid = to_utc(jan + floor(x * 365.0 / p->w) * SKY_DAY + 12 * HOUR);
        sky_pos_t s;
        sky_pos(SKY_SUN, mid, &s);
        const sky_hz_t h = sky_hz_fixed(s.ra, s.dec, mid, &s_place);
        const float cc = cosf(s.dec * rad) * cosf(s_place.lat * rad);
        const float ss = sinf(s.dec * rad) * sinf(s_place.lat * rad);
        /* The hour angle now, from the altitude, east negative: noon is that
         * much away from midday on the clock. */
        const float H = atan2f(-sinf(h.az * rad) * cosf(h.alt * rad), (sinf(h.alt * rad) - ss) / cosf(s_place.lat * rad)) / rad;
        const float noon = 12.0f - H / 15.0f;
        float half[4];
        for (int i = 0; i < 4; i++) {
            const float c = (sinf(at[i] * rad) - ss) / (cc > 1e-4f ? cc : 1e-4f);
            half[i] = c >= 1 ? -1 : atan2f(sqrtf(c > -1 ? 1 - c * c : 0), c > -1 ? c : -1) / rad / 15.0f;
        }
        for (int y = 0; y < p->h; y++) {
            float dist = fabsf(((float)y + 0.5f) * 24.0f / (float)p->h - noon);
            dist = dist > 12 ? 24 - dist : dist;
            int i = 0;
            while (i < 4 && dist <= half[i]) {
                i++;
            }
            sky_dot(p, x, y, C[i], 1);
        }
    }
}

static void build_year(lv_obj_t *page)
{
    char s[80];
    char v[32];
    lv_obj_t *r = heading(page, T(T_YEAR), NULL);
    round_button(r, AETHER_SYM_CHEVRON_LEFT, A_YEAR_BY, -1);
    snprintf(s, sizeof s, "%d", s_year);
    text(r, s, F26, C_TEXT);
    round_button(r, AETHER_SYM_CHEVRON, A_YEAR_BY, 1);
    lv_obj_t *body = scroller(page, s_wide ? 12 : 16);
    lv_obj_t *a;
    lv_obj_t *b;
    const int w = s_wide ? s_cw * 575 / 1000 : s_cw;
    const int h = s_wide ? s_ch - 126 : s_ch - 530;
    split(body, w, &a, &b);
    lv_obj_t *o = box(a, C_BG, 0);
    lv_obj_set_size(o, w, h);
    s_live.w = w;
    s_live.h = h;
    s_live.img = picture(o, w, h, C_BG, &s_live.pic);
    year_picture(&s_live.pic);
    for (int hour = 6; hour < 24; hour += 6) {
        const int y = h * hour / 24;
        sky_fill(&s_live.pic, 0, y, w, 1, 0xffffff, 0.3f);
        char c[16];
        fmt_clock(to_utc(sky_utc(s_year, 1, 15, hour)), c, sizeof c);
        lv_obj_t *l = text(o, c, F20, 0xffffff);
        lv_obj_set_pos(l, 8, y - 28);
    }
    sky_round(&s_live.pic, 16, C_BG);
    for (int m = 0; m < 12; m++) {
        nth(T(T_MONTH_LETTERS), m, v, sizeof v);
        chart_text(o, ((float)m + 0.5f) * (float)w / 12, (float)h - 32, v, C_TEXT);
    }
    s_live.line = box(o, C_SUN, 0);
    lv_obj_set_size(s_live.line, 3, h);
    scrub(o, w, h, 364, s_year_day, SCRUB_YEAR);
    lv_obj_t *k = row(a, 8);
    lv_obj_set_flex_align(k, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    static const struct {
        int name;
        uint32_t c;
    } KEY[] = {{T_KEY_DAY, 0x4d86bd}, {T_KEY_CIVIL, 0x50548c}, {T_KEY_NAUTICAL, 0x1f2f63}, {T_KEY_ASTRO, 0x101a3a}};
    for (int i = 0; i < 4; i++) {
        lv_obj_t *e = row(k, 8);
        lv_obj_set_width(e, LV_SIZE_CONTENT);
        lv_obj_t *q = box(e, KEY[i].c, 6);
        lv_obj_set_size(q, 20, 20);
        lv_obj_set_style_border_width(q, 1, LV_PART_MAIN);
        lv_obj_set_style_border_color(q, lv_color_hex(0x55627a), LV_PART_MAIN);
        text(e, T(KEY[i].name), F20, C_DIM);
    }
    lv_obj_t *c = card(b, C_WARM, 20, 12, 2);
    s_live.title = text(c, "", F26, C_SUN);
    r = row(c, 12);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    s_live.value = text(r, "", F26, C_TEXT);
    s_live.text = text(r, "", F20, C_DIM);
    year_day_texts();
    c = card(b, C_CARD, 20, 4, 0);
    static const int NAME[] = {T_SPRING_EQ, T_SUMMER_SOL, T_AUTUMN_EQ, T_WINTER_SOL};
    for (int i = 0; i < 4; i++) {
        const double t = sky_season(s_year, i);
        if (i) {
            rule_above(c);
        }
        r = row(c, 8);
        lv_obj_set_height(r, s_wide ? 56 : 66);
        lv_obj_t *l = grow_col(r, 0);
        fit_text(row(l, 0), T(NAME[(i + (s_place.lat < 0 ? 2 : 0)) & 3]), s_wide ? F20 : F26, C_TEXT);
        if (!s_wide) {
            sun_day_t d;
            sun_day(date_of(t), &d);
            if (d.up[L_RISE] > NEVER) {
                fmt_length(d.down[L_RISE] - d.up[L_RISE], v, sizeof v);
                snprintf(s, sizeof s, T(T_DAY_OF), v);
                text(l, s, F20, C_DIM);
            }
        }
        char day[24];
        snprintf(s, sizeof s, "%s, %s", fmt_day(T_FMT_SHORT, t, day, sizeof day), fmt_clock(t, v, sizeof v));
        text(r, s, F20, C_TEXT);
    }
}

/* ------------------------------------------------------------- the calendar */

static int days_in(int y, int m)
{
    return (int)((sky_utc(m == 12 ? y + 1 : y, m == 12 ? 1 : m + 1, 1, 0) - sky_utc(y, m, 1, 0)) / SKY_DAY + 0.5);
}

static bool in_show(const sky_event_t *e, show_t show)
{
    switch (show) {
    case SHOW_MAIN: return e->kind != SKY_EV_PHASE || e->super;
    case SHOW_ECLIPSES: return e->kind == SKY_EV_SUN_ECLIPSE || e->kind == SKY_EV_MOON_ECLIPSE;
    case SHOW_SHOWERS: return e->kind == SKY_EV_SHOWER;
    case SHOW_PHASES: return e->kind == SKY_EV_PHASE;
    default: return e->kind == SKY_EV_SEASON;
    }
}

static const char *event_name(const sky_event_t *e)
{
    static const int SHOWER[SKY_SHOWERS] = {T_QUA, T_LYR, T_ETA, T_PER, T_ORI, T_LEO, T_GEM};
    static const int SEASON[] = {T_SPRING, T_SUMMER, T_AUTUMN, T_WINTER};
    static const int PHASE[] = {T_NEW_MOON, T_FIRST_Q, T_FULL_MOON, T_LAST_Q};
    switch (e->kind) {
    case SKY_EV_SHOWER: return T(SHOWER[e->sub]);
    case SKY_EV_SEASON: return T(SEASON[(e->sub + (s_place.lat < 0 ? 2 : 0)) & 3]);
    case SKY_EV_SUN_ECLIPSE: return T(T_SUN_ECLIPSE);
    case SKY_EV_MOON_ECLIPSE: return T(T_MOON_ECLIPSE);
    default: return T(e->super ? T_SUPERMOON : PHASE[e->sub]);
    }
}

static const char *moon_name(float e)
{
    static const struct {
        float to;
        int name;
    } N[] = {{6, T_NEW_MOON}, {84, T_WAX_CRESCENT}, {96, T_FIRST_Q}, {172, T_WAX_GIBBOUS}, {188, T_FULL_MOON},
        {264, T_WAN_GIBBOUS}, {276, T_LAST_Q}, {354, T_WAN_CRESCENT}};
    for (unsigned i = 0; i < sizeof N / sizeof N[0]; i++) {
        if (e < N[i].to) {
            return T(N[i].name);
        }
    }
    return T(T_NEW_MOON);
}

static void cal_info(lv_obj_t *parent, const sky_event_t *ev, int n)
{
    char s[128];
    char v[32];
    lv_obj_t *c = card(parent, C_CARD, 20, 14, s_wide ? 6 : 8);
    fmt_date(T_FMT_LONG, s_day, s, sizeof s);
    capital(s);
    wrap_text(c, s, F26, C_SUN);
    sun_day_t d;
    sun_day(s_day, &d);
    if (d.up[L_RISE] > NEVER) {
        fmt_range(d.up[L_RISE], d.down[L_RISE], s, sizeof s);
    } else {
        snprintf(s, sizeof s, "%s", T(d.high < SKY_RISE_SUN ? T_NO_SUN_DAY : T_NO_NIGHT_DAY));
    }
    pair(c, T(T_SUN), s);
    const double night = to_utc(s_day + 21 * HOUR);
    snprintf(s, sizeof s, "%s, %s" "\xC2\xA0" "%%", moon_name(sky_moon_elong(night)), fmt_num(sky_moon_lit(night) * 100, 0, v, sizeof v));
    pair(c, T(T_MOON), s);
    s[0] = '\0';
    for (int i = 0; i < n; i++) {
        if (in_show(&ev[i], SHOW_MAIN) && date_of(ev[i].t) == s_day) {
            const size_t k = strlen(s);
            snprintf(s + k, sizeof s - k, "%s%s", k ? ", " : "", event_name(&ev[i]));
        }
    }
    pair(c, T(T_EVENTS), s[0] ? s : T(T_NONE));
}

static void build_cal(lv_obj_t *page)
{
    char s[48];
    lv_obj_t *body = page;
    lv_obj_t *a;
    lv_obj_t *b;
    const int w = s_wide ? s_cw * 61 / 100 : s_cw;
    split(body, w, &a, &b);
    lv_obj_t *r = row(a, 12);
    fmt_date(T_FMT_MONTH, sky_utc(s_cal_y, s_cal_m, 1, 0), s, sizeof s);
    capital(s);
    lv_obj_t *c = chip(r, NULL, s, F26, false, A_MONTH_PICK, 0);
    lv_obj_set_flex_grow(c, 1);
    if (os_time_is_set()) {
        chip(r, NULL, T(T_TODAY_ONLY), F20, false, A_CAL_TODAY, 0);
    }
    round_button(r, AETHER_SYM_CHEVRON_LEFT, A_MONTH_BY, -1);
    round_button(r, AETHER_SYM_CHEVRON, A_MONTH_BY, 1);

    const double first = sky_utc(s_cal_y, s_cal_m, 1, 0);
    const int lead = sky_weekday(first);
    const int days = days_in(s_cal_y, s_cal_m);
    const int rows = (lead + days + 6) / 7;
    const int room = s_wide ? s_ch - 64 - 12 - 30 : s_ch - 480;
    int ch = room / rows;
    const int most = s_wide ? 72 : 96;
    ch = ch > most ? most : ch;
    const int cw = w / 7;
    lv_obj_t *g = box(a, C_BG, 0);
    lv_obj_set_size(g, w, 30 + rows * ch);
    sky_pic_t p;
    picture(g, w, 30 + rows * ch, C_BG, &p);
    for (int i = 0; i < 7; i++) {
        nth(T(T_WEEK_LETTERS), i, s, sizeof s);
        lv_obj_t *l = text(g, s, F20, C_DIM);
        lv_obj_set_width(l, cw);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
        lv_obj_set_pos(l, i * cw, 0);
    }
    static sky_event_t ev[24];
    const int n = sky_events(to_utc(first), to_utc(first + days * SKY_DAY), &s_place, ev, 24);
    const double now = today();
    for (int i = 0; i < days; i++) {
        const double date = first + i * SKY_DAY;
        const int x = (lead + i) % 7 * cw;
        const int y = 30 + (lead + i) / 7 * ch;
        const bool on = date == s_day;
        lv_obj_t *cell = box(g, C_WARM, 14);
        lv_obj_set_pos(cell, x + 2, y + 1);
        lv_obj_set_size(cell, cw - 4, ch - 3);
        lv_obj_set_style_bg_opa(cell, LV_OPA_TRANSP, LV_PART_MAIN);
        if (on) {
            lv_obj_set_style_border_width(cell, 2, LV_PART_MAIN);
            lv_obj_set_style_border_color(cell, lv_color_hex(C_SUN), LV_PART_MAIN);
        }
        lv_obj_set_clickable(cell, true);
        lv_obj_add_event_cb(cell, act_cb, LV_EVENT_CLICKED, ACT(A_CAL_DAY, i));
        snprintf(s, sizeof s, "%d", i + 1);
        lv_obj_t *l = text(cell, s, F26, on || (os_time_is_set() && date == now) ? C_SUN : C_TEXT);
        const float e = sky_moon_elong(to_utc(date + 21 * HOUR));
        const float mx = (float)x + (s_wide ? (float)cw * 0.73f : (float)cw / 2);
        const float my = (float)y + (s_wide ? (float)ch / 2 : (float)ch * 0.68f);
        sky_moon(&p, mx, my, s_wide ? 11 : 13, e, s_place.lat < 0);
        if (s_wide) {
            lv_obj_align(l, LV_ALIGN_LEFT_MID, cw / 5, 0);
        } else {
            lv_obj_align(l, LV_ALIGN_TOP_MID, 0, ch / 16);
        }
        for (int k = 0; k < n; k++) {
            if (in_show(&ev[k], SHOW_MAIN) && date_of(ev[k].t) == date) {
                sky_disc(&p, (float)(x + cw - 12), (float)(y + 13), 5, C_SUN, 1);
            }
        }
    }
    if (s_wide) {
        cal_info(b, ev, n);
    }
    r = row(b, 10);
    lv_obj_t *dot = box(r, C_SUN, 5);
    lv_obj_set_size(dot, 10, 10);
    text(r, T(T_HAS_EVENT), F20, C_DIM);
    if (!s_wide) {
        cal_info(b, ev, n);
    }
    wide_button(b, T(T_SEE_DAY), true, A_CAL_GO, 0);
}

static int s_pick_y;

static void month_sheet(void)
{
    char s[24];
    lv_obj_t *c = os_modal_open(OS_MODAL_CENTRE);
    lv_obj_t *r = row(c, 8);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_ver(r, 12, LV_PART_MAIN);
    chip(r, NULL, "\xE2\x88\x92" "10", F20, false, A_PICK_YEAR_BY, -10);
    round_button(r, AETHER_SYM_CHEVRON_LEFT, A_PICK_YEAR_BY, -1);
    snprintf(s, sizeof s, "%d", s_pick_y);
    text(r, s, F32, C_TEXT);
    round_button(r, AETHER_SYM_CHEVRON, A_PICK_YEAR_BY, 1);
    chip(r, NULL, "+10", F20, false, A_PICK_YEAR_BY, 10);
    for (int i = 0; i < 12; i += 4) {
        r = row(c, 8);
        lv_obj_set_style_pad_ver(r, 8, LV_PART_MAIN);
        for (int k = i; k < i + 4; k++) {
            nth(T(T_MONTHS_SHORT), k, s, sizeof s);
            capital(s);
            lv_obj_t *b = chip(r, NULL, s, F20, s_pick_y == s_cal_y && k + 1 == s_cal_m, A_MONTH_SET, k + 1);
            lv_obj_set_style_pad_hor(b, 4, LV_PART_MAIN);
            lv_obj_set_width(b, 1);
            lv_obj_set_flex_grow(b, 1);
        }
    }
}

/* ----------------------------------------------------------------- the moon */

static void moon_fact(lv_obj_t *r, const char *k, double t, bool *next_day)
{
    char v[24];
    char d[24];
    if (t <= NEVER) {
        fact(r, k, "–", "", false);
        return;
    }
    fmt_clock(t, v, sizeof v);
    if (date_of(t + 30) != s_day) {
        const bool after = date_of(t + 30) > s_day;
        snprintf(v + strlen(v), sizeof v - strlen(v), after ? " +1" : " \xE2\x88\x92" "1");
        *next_day = true;
    }
    fact(r, k, v, fmt_bearing(sky_hz(&MOON, t, &s_place).az, d, sizeof d), false);
}

static void moon_phases(lv_obj_t *parent, double from)
{
    char s[32];
    lv_obj_t *r = row(card(parent, C_CARD, 12, s_wide ? 10 : 16, 0), 0);
    double t[4];
    int k[4];
    for (int i = 0; i < 4; i++) {
        t[i] = sky_next_phase(from, i);
        k[i] = i;
        for (int j = i; j > 0 && t[j] < t[j - 1]; j--) {
            const double x = t[j];
            const int y = k[j];
            t[j] = t[j - 1];
            k[j] = k[j - 1];
            t[j - 1] = x;
            k[j - 1] = y;
        }
    }
    for (int i = 0; i < 4; i++) {
        lv_obj_t *c = grow_col(r, 4);
        lv_obj_set_flex_align(c, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        const int d = s_wide ? 50 : 58;
        sky_pic_t p;
        picture(c, d, d, C_CARD, &p);
        sky_moon(&p, (float)d / 2, (float)d / 2, (float)d / 2 - 1, (float)k[i] * 90, s_place.lat < 0);
        text(c, fmt_day(T_FMT_SHORT, t[i], s, sizeof s), F20, C_TEXT);
        text(c, fmt_clock(t[i], s, sizeof s), F20, C_DIM);
    }
}

static void build_moon(lv_obj_t *body)
{
    char s[96];
    char v[32];
    const double now = now_utc();
    const double t = s_follow ? now : to_utc(s_day + 21 * HOUR);
    /* The moon that is up now, or else the one that rises that day. */
    double from = to_utc(s_day);
    if (s_follow && sky_hz(&MOON, now, &s_place).alt > SKY_RISE_MOON) {
        from = now - 20 * HOUR;
        sky_cross_t x[3];
        const int n = sky_alt_crossings(&MOON, SKY_RISE_MOON, from, now, &s_place, x, 3);
        for (int i = 0; i < n; i++) {
            from = x[i].up ? x[i].t - 60 : from;
        }
    }
    sky_cross_t x[4];
    const int n = sky_alt_crossings(&MOON, SKY_RISE_MOON, from, from + 50 * HOUR, &s_place, x, 4);
    double rise = NEVER;
    double set = NEVER;
    for (int i = 0; i < n; i++) {
        if (x[i].up && rise <= NEVER) {
            rise = x[i].t;
        } else if (!x[i].up && rise > NEVER && set <= NEVER) {
            set = x[i].t;
        }
    }
    const double mid = to_utc(s_day + 12 * HOUR);
    const double top = rise > NEVER && set > NEVER ? sky_highest(&MOON, rise, set, &s_place) : NEVER;

    lv_obj_t *a;
    lv_obj_t *b;
    split(body, s_cw * 485 / 1000, &a, &b);
    const float r = s_wide ? 92 : 102;
    lv_obj_t *h = row(a, 20);
    sky_pic_t p;
    picture(h, (int)r * 2, (int)r * 2, C_BG, &p);
    const float e = sky_moon_elong(t);
    sky_moon(&p, r, r, r - 1, e, s_place.lat < 0);
    lv_obj_t *c = grow_col(h, 4);
    wrap_text(c, moon_name(e), F32, C_TEXT);
    snprintf(s, sizeof s, T(T_LIT), fmt_num(sky_moon_lit(t) * 100, 0, v, sizeof v));
    wrap_text(c, s, F26, C_MOON);
    sky_pos_t m;
    sky_pos(SKY_MOON, t, &m);
    const bool super = m.km < SKY_SUPERMOON_KM && e > 165 && e < 195;
    snprintf(s, sizeof s, T(super ? T_KM_SUPER : T_KM), fmt_thousands(m.km, v, sizeof v));
    wrap_text(c, s, F20, C_DIM);

    bool other_day = false;
    if (rise <= NEVER && set <= NEVER) {
        c = card(b, C_NOTE, 20, 14, 0);
        wrap_text(c, T(sky_hz(&MOON, mid, &s_place).alt > 0 ? T_MOON_ALWAYS : T_MOON_NEVER), F26, C_TEXT);
    } else {
        lv_obj_t *f = row(b, 12);
        moon_fact(f, T(T_RISES), rise, &other_day);
        moon_fact(f, T(T_HIGHEST), top, &other_day);
        moon_fact(f, T(T_SETS), set, &other_day);
    }
    const int w = s_wide ? s_cw - s_cw * 485 / 1000 - 20 : s_cw;
    const int extra = s_wide ? s_ch - 472 : s_ch - 960;
    const int ch = (s_wide ? 246 : 204) + (extra > 0 ? extra : 0) - (s_wide && other_day ? 36 : 0);
    const double centre = top > NEVER ? top : mid;
    lv_obj_t *o = chart(b, w, ch, centre - 12 * HOUR, centre + 12 * HOUR, -22, 95);
    chart_curve(&MOON, C_MOON, 5, false);
    chart_hours(o, 6);
    if (top > NEVER) {
        const float alt = sky_hz(&MOON, top, &s_place).alt;
        dot_move(chart_dot(o, 0xffffff), top, alt);
        char deg[8];
        snprintf(s, sizeof s, "%s°", fmt_num(alt, 0, deg, sizeof deg));
        chart_text(o, chart_x(top), chart_y(alt) + 26, s, 0xffffff);
    }
    if (!s_wide) {
        text(a, T(T_NEXT_PHASES), F20, C_DIM);
    }
    moon_phases(a, s_follow ? now : from);
    if (other_day) {
        wrap_text(b, T(T_OTHER_DAY), F20, C_DIM);
    }
}

/* -------------------------------------------------------------- the planets */

static const sky_body_t PLANET[] = {SKY_VENUS, SKY_JUPITER, SKY_MARS, SKY_MERCURY, SKY_SATURN};
static const int PLANET_T[] = {T_VENUS, T_JUPITER, T_MARS, T_MERCURY, T_SATURN};
static const uint32_t PLANET_C[] = {0xfff1c9, 0xf1d3a5, 0xff8a5c, 0xb9b2a8, 0xe3c878};
static const int PLANET_PIC[] = {1, 3, 2, 0, 4};
#define PLANETS 5

typedef struct {
    double dusk, dawn; /* sunset and sunrise, or six and six without them */
    double seen_a[PLANETS], seen_b[PLANETS]; /* in the dark and over the horizon */
} night_t;

static void night_of(double date, night_t *n)
{
    const double noon = to_utc(date + 12 * HOUR);
    sky_cross_t x[3];
    n->dusk = noon + 6 * HOUR;
    n->dawn = noon + 18 * HOUR;
    const int k = sky_alt_crossings(&SUN, SKY_RISE_SUN, noon, noon + SKY_DAY, &s_place, x, 3);
    if (k == 2 && !x[0].up) {
        n->dusk = x[0].t;
        n->dawn = x[1].t;
    }
    for (int i = 0; i < PLANETS; i++) {
        n->seen_a[i] = n->seen_b[i] = NEVER;
    }
    /* Every ten minutes, and the longest stretch: Venus can have two. */
    double from[PLANETS] = {0};
    const double step = 600;
    for (double t = n->dusk;; t += step) {
        const bool dark = t < n->dawn && sky_hz(&SUN, t, &s_place).alt < CIVIL;
        for (int i = 0; i < PLANETS; i++) {
            const sky_target_t p = {PLANET[i], 0, 0};
            const bool up = dark && sky_hz(&p, t, &s_place).alt > 3;
            if (up && from[i] == 0) {
                from[i] = t;
            } else if (!up && from[i] != 0) {
                if (t - from[i] > n->seen_b[i] - n->seen_a[i] || n->seen_a[i] <= NEVER) {
                    n->seen_a[i] = from[i];
                    n->seen_b[i] = t;
                }
                from[i] = 0;
            }
        }
        if (t >= n->dawn) {
            break;
        }
    }
}

/* Before the sun rises, tonight is still last night. */
double night_date(void)
{
    if (!s_follow) {
        return s_day;
    }
    const double now = now_utc();
    const double local = to_local(now);
    const bool before_noon = local - floor(local / SKY_DAY) * SKY_DAY < 12 * HOUR;
    return before_noon && sky_hz(&SUN, now, &s_place).alt < SKY_RISE_SUN ? s_day - SKY_DAY : s_day;
}

/* Now if it is night, or when most planets can be seen. */
static double best_time(const night_t *n)
{
    const double now = now_utc();
    if (s_follow && now > n->dusk && now < n->dawn) {
        return now;
    }
    double best = (n->dusk + n->dawn) / 2;
    int most = 0;
    const int quarters = (int)((n->dawn - n->dusk) / 900);
    for (int q = 0; q <= quarters; q++) {
        const double t = n->dusk + q * 900.0;
        int k = 0;
        for (int i = 0; i < PLANETS; i++) {
            k += t >= n->seen_a[i] && t < n->seen_b[i];
        }
        if (k > most) {
            most = k;
            best = t;
        }
    }
    return best;
}

static const struct {
    const char *name; /* NULL: the point only */
    float ra, dec;
} STAR[] = {
    {"Sirius", 101.29f, -16.72f}, {"Capella", 79.17f, 46.0f}, {"Rigel", 78.63f, -8.2f}, {"Betelgeuse", 88.79f, 7.41f},
    {"Vega", 279.23f, 38.78f}, {"Arcturus", 213.92f, 19.18f}, {"Aldebaran", 68.98f, 16.51f}, {"Procyon", 114.83f, 5.22f},
    {"Spica", 201.3f, -11.16f}, {"Antares", 247.35f, -26.43f}, {"Regulus", 152.09f, 11.97f}, {NULL, 37.95f, 89.26f},
    {"Pollux", 116.33f, 28.03f}, {"Deneb", 310.36f, 45.28f}, {"Fomalhaut", 344.41f, -29.62f},
};
#define STARS ((int)(sizeof STAR / sizeof STAR[0]))

typedef struct {
    int x0, y0, x1, y1;
} rect_t;
#define TAKEN 128 /* a track takes sixty */
static rect_t s_taken[TAKEN];
static int s_taken_n;

void map_take(int x0, int y0, int x1, int y1)
{
    if (s_taken_n < TAKEN) {
        s_taken[s_taken_n++] = (rect_t){x0, y0, x1, y1};
    }
}

/* A name beside its point where it covers nothing; a star's is left out when
 * there is no such place. */
void map_name(const char *s, float x, float y, float r, uint32_t c, bool must)
{
    lv_obj_t *l = text(s_live.labels, s, F20, c);
    lv_obj_update_layout(l);
    const int w = lv_obj_get_width(l);
    const int h = lv_obj_get_height(l);
    const int gap = (int)r + 4;
    const int at[4][2] = {{(int)x - w / 2, (int)y + gap}, {(int)x - w / 2, (int)y - gap - h}, {(int)x + gap, (int)y - h / 2},
        {(int)x - gap - w, (int)y - h / 2}};
    for (int i = 0; i < 4; i++) {
        const rect_t a = {at[i][0], at[i][1], at[i][0] + w, at[i][1] + h};
        bool free_ = a.x0 >= 0 && a.y0 >= 0 && a.x1 <= s_live.w && a.y1 <= s_live.w;
        for (int k = 0; k < s_taken_n && free_; k++) {
            const rect_t *q = &s_taken[k];
            free_ = a.x1 < q->x0 || a.x0 > q->x1 || a.y1 < q->y0 || a.y0 > q->y1;
        }
        if (free_) {
            lv_obj_set_pos(l, a.x0, a.y0);
            map_take(a.x0, a.y0, a.x1, a.y1);
            return;
        }
    }
    if (must) {
        const int left = at[0][0] < 0 ? 0 : at[0][0];
        lv_obj_set_pos(l, left, at[0][1]);
        map_take(left, at[0][1], left + w, at[0][1] + h);
    } else {
        lv_obj_delete(l);
    }
}

/* The sky from below: the zenith in the middle, north up and east right, as
 * on a map and in Compass. */
bool map_spot(sky_hz_t h, float *x, float *y)
{
    const float half = (float)s_live.w / 2;
    const float r = (half - 28) * (90 - h.alt) / 90;
    *x = half + r * sinf(h.az * 0.0174532925f);
    *y = half - r * cosf(h.az * 0.0174532925f);
    return h.alt > 0;
}

void map_create(lv_obj_t *parent, int z)
{
    lv_obj_t *r = row(parent, 0);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *o = box(r, C_BG, 0);
    lv_obj_set_size(o, z, z);
    s_live.w = s_live.h = z;
    s_live.img = picture(o, z, z, C_BG, &s_live.pic);
    s_live.labels = box(o, 0, 0);
    lv_obj_set_style_bg_opa(s_live.labels, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_size(s_live.labels, z, z);
}

void map_ground(double t)
{
    const sky_pic_t *p = &s_live.pic;
    const float half = (float)s_live.w / 2;
    char v[24];
    sky_fill(p, 0, 0, p->w, p->h, C_BG, 1);
    sky_disc(p, half, half, half - 28, sky_colour(sky_hz(&SUN, t, &s_place).alt), 1);
    sky_ring(p, half, half, half - 28, 3, 0, 0x4a5a85, 1);
    sky_ring(p, half, half, (half - 28) / 3, 1.5f, 5, 0x6d7ca8, 0.7f);
    sky_ring(p, half, half, (half - 28) * 2 / 3, 1.5f, 5, 0x6d7ca8, 0.7f);
    lv_obj_clean(s_live.labels);
    s_taken_n = 0;
    static const float AT[4][2] = {{0.5f, 0}, {1, 0.5f}, {0.5f, 1}, {0, 0.5f}};
    for (int i = 0; i < 4; i++) {
        lv_obj_t *l = text(s_live.labels, nth(T(T_DIRS), i * 2, v, sizeof v), F20, i ? C_DIM : C_NORTH);
        lv_obj_set_width(l, 28);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
        const int left = (int)(AT[i][0] * (float)(s_live.w - 28));
        const int over = (int)(AT[i][1] * (float)(s_live.w - 26));
        lv_obj_set_pos(l, left, over);
        map_take(left, over, left + 28, over + 26);
    }
}

/* First the points, which nothing may cover, and at the end their names. */
void map_stars(double t, bool names)
{
    float x;
    float y;
    for (int i = 0; s_stars && i < STARS; i++) {
        if (!map_spot(sky_hz_fixed(STAR[i].ra, STAR[i].dec, t, &s_place), &x, &y)) {
            continue;
        }
        if (names) {
            map_name(STAR[i].name ? STAR[i].name : T(T_POLARIS), x, y, 3, 0xa9b5d6, false);
        } else {
            sky_disc(&s_live.pic, x, y, 3, 0xc3cde6, 1);
            map_take((int)x - 3, (int)y - 3, (int)x + 3, (int)y + 3);
        }
    }
}

static void sky_paint(void)
{
    const sky_pic_t *p = &s_live.pic;
    const double t = s_live.t;
    char s[48];
    char v[24];
    map_ground(t);
    float px[PLANETS + 1];
    float py[PLANETS + 1];
    bool up[PLANETS + 1];
    for (int i = 0; i < PLANETS; i++) {
        const sky_target_t b = {PLANET[i], 0, 0};
        const sky_hz_t h = sky_hz(&b, t, &s_place);
        up[i] = map_spot(h, &px[i], &py[i]);
        if (up[i]) {
            map_take((int)px[i] - 9, (int)py[i] - 9, (int)px[i] + 9, (int)py[i] + 9);
        }
        lv_obj_t *l = s_live.row[i];
        if (l) {
            set_text(l, up[i] ? fmt_where(h, v, sizeof v) : T(T_BELOW));
            lv_obj_set_style_text_color(l, lv_color_hex(up[i] ? C_SUN : C_DIM), LV_PART_MAIN);
        }
    }
    up[PLANETS] = map_spot(sky_hz(&MOON, t, &s_place), &px[PLANETS], &py[PLANETS]);
    if (up[PLANETS]) {
        map_take((int)px[PLANETS] - 15, (int)py[PLANETS] - 15, (int)px[PLANETS] + 15, (int)py[PLANETS] + 15);
    }
    map_stars(t, false);
    if (up[PLANETS]) {
        sky_moon(p, px[PLANETS], py[PLANETS], 14, sky_moon_elong(t), s_place.lat < 0);
        map_name(T(T_MOON), px[PLANETS], py[PLANETS], 15, 0xffffff, true);
    }
    for (int i = 0; i < PLANETS; i++) {
        if (up[i]) {
            sky_disc(p, px[i], py[i], 16, PLANET_C[i], 0.25f);
            sky_disc(p, px[i], py[i], 8, PLANET_C[i], 1);
            map_name(T(PLANET_T[i]), px[i], py[i], 12, 0xffffff, true);
        }
    }
    map_stars(t, true);
    lv_obj_invalidate(s_live.img);
    const char *clock = fmt_clock(t, v, sizeof v);
    const bool tomorrow = date_of(t) > today();
    snprintf(s, sizeof s, T(s_follow && tomorrow ? T_TOMORROW_AT : T_AT_TIME), clock);
    set_text(s_live.title, s);
}

static void planet_when(const night_t *n, int i, char *out, size_t cap)
{
    if (n->seen_a[i] > NEVER) {
        fmt_range(n->seen_a[i], n->seen_b[i], out, cap);
        return;
    }
    sky_pos_t p;
    sky_pos(PLANET[i], (n->dusk + n->dawn) / 2, &p);
    snprintf(out, cap, "%s", T(p.elong < 20 ? T_NEAR_SUN : T_NOT_SEEN));
}

static void build_planets(lv_obj_t *body)
{
    char s[48];
    const double date = night_date();
    night_t n;
    night_of(date, &n);
    if (s_sky_day != date || s_sky_t < n.dusk || s_sky_t > n.dawn) {
        s_sky_t = best_time(&n);
        s_sky_day = date;
    }
    lv_obj_t *a;
    lv_obj_t *b;
    const int z = s_wide ? s_ch - 80 : s_ch - 632;
    split(body, z, &a, &b);
    map_create(a, z);
    s_live.a = n.dusk;
    s_live.b = n.dawn;
    s_live.t = s_sky_t;
    lv_obj_t *r = row(b, 8);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    text(r, fmt_clock(n.dusk, s, sizeof s), F20, C_DIM);
    s_live.title = text(r, "", F26, C_SUN);
    text(r, fmt_clock(n.dawn, s, sizeof s), F20, C_DIM);
    bar(b, 1000, (int)((s_sky_t - n.dusk) / (n.dawn - n.dusk) * 1000), SCRUB_SKY);
    lv_obj_t *c = card(b, C_CARD, 20, 0, 0);
    for (int i = 0; i < PLANETS; i++) {
        if (i) {
            rule_above(c);
        }
        const bool seen = n.seen_a[i] > NEVER;
        r = row(c, 12);
        lv_obj_set_height(r, s_wide ? 62 : 70);
        lv_obj_set_clickable(r, true);
        lv_obj_add_event_cb(r, act_cb, LV_EVENT_CLICKED, ACT(A_PLANET, i));
        lv_obj_t *d = box(r, seen ? PLANET_C[i] : C_CARD, 12);
        lv_obj_set_size(d, 24, 24);
        lv_obj_set_style_border_width(d, 2, LV_PART_MAIN);
        lv_obj_set_style_border_color(d, lv_color_hex(seen ? PLANET_C[i] : 0x5b6673), LV_PART_MAIN);
        fit_text(r, T(PLANET_T[i]), F26, seen ? C_TEXT : C_DIM);
        planet_when(&n, i, s, sizeof s);
        text(r, s, F20, seen ? C_TEXT : C_DIM);
        s_live.row[i] = text(r, "", F20, C_DIM);
        lv_obj_set_width(s_live.row[i], 78);
        lv_label_set_long_mode(s_live.row[i], LV_LABEL_LONG_CLIP);
        lv_obj_set_style_text_align(s_live.row[i], LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
        text(r, AETHER_SYM_CHEVRON, &aether_icons_28, C_DIM);
    }
    sky_paint();
}

static void build_planet(lv_obj_t *page)
{
    char s[96];
    char v[32];
    char w[24];
    const int i = s_planet;
    const double date = night_date();
    night_t n;
    night_of(date, &n);
    heading(page, T(PLANET_T[i]), s_follow ? T(T_TONIGHT) : fmt_date(T_FMT_FULL, date, s, sizeof s));
    lv_obj_t *body = scroller(page, 16);
    lv_obj_t *a;
    lv_obj_t *b;
    const int cw = s_wide ? s_cw * 58 / 100 : s_cw;
    split(body, cw, &a, &b);
    const sky_target_t what = {PLANET[i], 0, 0};
    const bool seen = n.seen_a[i] > NEVER;
    const double top = seen ? sky_highest(&what, n.seen_a[i], n.seen_b[i], &s_place) : (n.dusk + n.dawn) / 2;
    const sky_hz_t h = sky_hz(&what, top, &s_place);
    sky_pos_t p;
    sky_pos(PLANET[i], top, &p);
    lv_obj_t *r = row(a, 24);
    const int z = s_wide ? 96 : 128;
    sky_pic_t pic;
    picture(r, z, z, C_BG, &pic);
    sky_planet(&pic, (float)z / 2, (float)z / 2, (float)z / 2 - 1, PLANET_PIC[i]);
    lv_obj_t *c = grow_col(r, 4);
    wrap_text(c, T(seen ? T_NAKED_EYE : T_NOT_TONIGHT), F26, C_TEXT);
    int how = T_LIKE_STAR;
    if (!seen) {
        how = p.elong < 20 ? T_TOO_NEAR_SUN : T_IN_DAYLIGHT;
    } else if (p.mag < -1.5f) {
        how = T_BRIGHTEST;
    } else if (p.mag < 0.6f) {
        how = T_LIKE_BRIGHT;
    }
    wrap_text(c, T(how), F20, C_DIM);
    snprintf(s, sizeof s, T(T_MAGNITUDE), fmt_num(p.mag, 1, v, sizeof v));
    wrap_text(c, s, F20, C_DIM);
    if (seen) {
        lv_obj_t *f = row(b, 12);
        snprintf(s, sizeof s, T(T_BY), fmt_dir(sky_hz(&what, n.seen_a[i], &s_place).az, w, sizeof w));
        fact(f, T(T_SINCE), fmt_clock(n.seen_a[i], v, sizeof v), s, false);
        fact(f, T(T_HIGHEST_M), fmt_clock(top, v, sizeof v), fmt_where(h, w, sizeof w), false);
        snprintf(s, sizeof s, T(T_BY), fmt_dir(sky_hz(&what, n.seen_b[i], &s_place).az, w, sizeof w));
        fact(f, T(T_TILL), fmt_clock(n.seen_b[i], v, sizeof v), s, false);
    }
    const int extra = s_wide ? s_ch - 472 : s_ch - 960;
    const int ch = (s_wide ? 270 : 330) + (extra > 0 ? extra : 0);
    lv_obj_t *o = chart(a, cw, ch, n.dusk - HOUR, n.dawn + HOUR, -18, 95);
    chart_curve(&what, PLANET_C[i], 5, false);
    chart_hours(o, 3);
    if (seen) {
        dot_move(chart_dot(o, PLANET_C[i]), top, h.alt);
        snprintf(s, sizeof s, T(T_AT), fmt_where(h, w, sizeof w), fmt_clock(top, v, sizeof v));
        /* Under the top of the curve, or on its empty side when it is only
         * coming up or going down. */
        const float x = chart_x(top);
        if (top - n.seen_a[i] < HOUR) {
            chart_text(o, x + 120, chart_y(h.alt) - 34, s, 0xffffff);
        } else if (n.seen_b[i] - top < HOUR) {
            chart_text(o, x - 120, chart_y(h.alt) - 34, s, 0xffffff);
        } else {
            chart_text(o, x, chart_y(h.alt) + 26, s, 0xffffff);
        }
    }
    c = card(b, C_CARD, 20, 16, 10);
    snprintf(s, sizeof s, T(T_MILLION_KM), fmt_num(p.km / 1e6f, 0, v, sizeof v));
    pair(c, T(T_DISTANCE), s);
    snprintf(s, sizeof s, "%s min", fmt_num(p.km / 299792.458f / 60, p.km < 1.8e8f, v, sizeof v));
    pair(c, T(T_LIGHT_TAKES), s);
}

/* --------------------------------------------------------------- the events */

static void events_load(int year)
{
    if (s_ev_year != year) {
        s_ev_n = sky_events(to_utc(sky_utc(year, 1, 1, 0)), to_utc(sky_utc(year + 1, 1, 1, 0)), &s_place, s_ev, SKY_EVENTS_MAX);
        s_ev_year = year;
    }
}

static int next_event(void)
{
    const double now = now_utc();
    for (int i = 0; i < s_ev_n; i++) {
        if (s_ev[i].t > now && in_show(&s_ev[i], s_show)) {
            return i;
        }
    }
    return -1;
}

static int percent_of(float x) /* 100 only when it is whole */
{
    const int p = (int)(x * 100 + 0.5f);
    return p >= 100 && x < 1 ? 99 : p;
}

static void event_line(const sky_event_t *e, char *out, size_t cap)
{
    char v[24];
    if (e->kind == SKY_EV_SHOWER) {
        snprintf(out, cap, T(T_EV_SHOWER), SKY_SHOWER[e->sub].zhr, percent_of(e->a));
    } else if (e->kind == SKY_EV_SUN_ECLIPSE) {
        static const int S[] = {T_NOT_FROM_HERE, T_EV_PARTIAL, T_EV_ANNULAR, T_EV_TOTAL};
        snprintf(out, cap, T(S[e->sub]), percent_of(e->a));
    } else if (e->kind == SKY_EV_MOON_ECLIPSE) {
        if (!e->sub) {
            snprintf(out, cap, "%s", T(T_NOT_FROM_HERE));
        } else if (e->a <= 0) {
            snprintf(out, cap, "%s", T(T_EV_PENUMBRAL));
        } else {
            snprintf(out, cap, T(e->a >= 1 ? T_EV_MOON_TOTAL : T_EV_MOON_PARTIAL), percent_of(e->a));
        }
    } else if (e->super) {
        snprintf(out, cap, T(T_EV_SUPER), fmt_thousands(e->a, v, sizeof v));
    } else {
        snprintf(out, cap, T(T_AT_CLOCK), fmt_clock(e->t, v, sizeof v));
    }
}

static void event_icon(lv_obj_t *parent, const sky_event_t *e, int size, uint32_t bg)
{
    sky_pic_t p;
    picture(parent, size, size, bg, &p);
    const float m = (float)size / 2;
    static const struct {
        sky_icon_t i;
        uint32_t c;
    } IC[] = {{SKY_IC_METEOR, C_SHOWER}, {SKY_IC_SUN, C_SUN}, {SKY_IC_ECLIPSE, C_ECL}, {SKY_IC_ECLIPSE, C_MOON}, {SKY_IC_MOON, C_MOON}};
    sky_icon(&p, m, m, (float)size, IC[e->kind].i, IC[e->kind].c, (float)e->sub * 90);
}

static void event_row(lv_obj_t *c, int i, bool first)
{
    const sky_event_t *e = &s_ev[i];
    const bool past = os_time_is_set() && e->t < now_utc() - 12 * HOUR;
    char s[96];
    if (!first) {
        rule_above(c);
    }
    lv_obj_t *r = row(c, 14);
    lv_obj_set_height(r, s_wide ? 76 : 84);
    lv_obj_set_clickable(r, true);
    lv_obj_add_event_cb(r, act_cb, LV_EVENT_CLICKED, ACT(A_EVENT, i));
    lv_obj_t *d = col(r, 0);
    lv_obj_set_width(d, 60);
    lv_obj_set_flex_align(d, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    text(d, fmt_day(T_FMT_DAY, e->t, s, sizeof s), F32, past ? C_DIM : C_TEXT);
    text(d, fmt_day(T_FMT_MON, e->t, s, sizeof s), F20, C_DIM);
    event_icon(r, e, 40, C_CARD);
    lv_obj_t *k = grow_col(r, 2);
    fit_text(row(k, 0), event_name(e), F26, past ? C_DIM : C_TEXT);
    event_line(e, s, sizeof s);
    fit_text(row(k, 0), s, F20, C_DIM);
    text(r, AETHER_SYM_CHEVRON, &aether_icons_28, C_DIM);
}

static void next_card(lv_obj_t *parent, int i)
{
    const sky_event_t *e = &s_ev[i];
    char s[96];
    char d[48];
    char v[16];
    lv_obj_t *c = card(parent, C_COOL, 20, 14, 0);
    lv_obj_set_clickable(c, true);
    lv_obj_add_event_cb(c, act_cb, LV_EVENT_CLICKED, ACT(A_EVENT, i));
    lv_obj_t *r = row(c, 16);
    event_icon(r, e, 48, C_COOL);
    lv_obj_t *k = grow_col(r, 2);
    const int days = (int)((date_of(e->t) - today()) / SKY_DAY + 0.5);
    if (days < 1) {
        snprintf(s, sizeof s, "%s", T(T_NEXT_TODAY));
    } else {
        snprintf(s, sizeof s, T(days == 1 ? T_NEXT_IN_DAY : T_NEXT_IN_DAYS), days);
    }
    text(k, s, F20, C_SHOWER);
    fit_text(row(k, 0), event_name(e), F32, C_TEXT);
    snprintf(s, sizeof s, "%s, %s", fmt_day(T_FMT_LONG, e->t, d, sizeof d), fmt_clock(e->t, v, sizeof v));
    capital(s);
    fit_text(row(k, 0), s, F20, C_DIM);
    text(r, AETHER_SYM_CHEVRON, &aether_icons_28, C_DIM);
}

/* Without a year chosen: the one of what comes next. */
static void events_year(void)
{
    if (s_ev_shown) {
        return;
    }
    int y;
    int m;
    int d;
    sky_ymd(today(), &y, &m, &d);
    events_load(y);
    s_ev_shown = next_event() < 0 && y < SKY_YEAR_MAX ? y + 1 : y;
}

static void build_events(lv_obj_t *body)
{
    events_load(s_ev_shown);
    int idx[SKY_EVENTS_MAX];
    int n = 0;
    const int next = os_time_is_set() ? next_event() : -1;
    int y;
    int m;
    int d;
    sky_ymd(today(), &y, &m, &d);
    const bool with_card = next >= 0 && s_ev_shown <= y + 1;
    for (int i = 0; i < s_ev_n; i++) {
        if (in_show(&s_ev[i], s_show) && !(with_card && i == next)) {
            idx[n++] = i;
        }
    }
    lv_obj_t *a;
    lv_obj_t *b;
    split(body, (s_cw - 20) / 2, &a, &b);
    if (with_card) {
        next_card(a, next);
    }
    if (n == 0) {
        if (!with_card) {
            wrap_text(a, T(T_NO_EVENTS), F26, C_DIM);
        }
        return;
    }
    const int left = s_wide ? (n - (with_card ? 2 : 0) + 1) / 2 : n;
    lv_obj_t *c = left > 0 ? card(a, C_CARD, 14, 0, 0) : NULL;
    for (int i = 0; i < n; i++) {
        if (i == (left > 0 ? left : 0) && s_wide) {
            c = card(b, C_CARD, 14, 0, 0);
        }
        event_row(c, idx[i], i == 0 || i == left);
    }
}

lv_obj_t *radio_dot(lv_obj_t *parent, bool on)
{
    lv_obj_t *d = box(parent, C_SUN, 16);
    lv_obj_set_size(d, 32, 32);
    lv_obj_set_style_bg_opa(d, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(d, 3, LV_PART_MAIN);
    lv_obj_set_style_border_color(d, lv_color_hex(on ? C_SUN : 0x6b7684), LV_PART_MAIN);
    if (on) {
        lv_obj_t *in = box(d, C_SUN, 8);
        lv_obj_set_size(in, 16, 16);
        lv_obj_center(in);
    }
    return d;
}

static void filter_open(void)
{
    static const int NAME[SHOW_COUNT] = {T_SHOW_MAIN, T_SHOW_ECLIPSES, T_SHOW_SHOWERS, T_SHOW_PHASES, T_SHOW_SEASONS};
    static const int SUB[SHOW_COUNT] = {T_SUB_MAIN, T_SUB_ECLIPSES, T_SUB_SHOWERS, T_SUB_PHASES, T_SUB_SEASONS};
    lv_obj_t *c = os_modal_open(OS_MODAL_SHEET);
    text(c, T(T_SHOW), F32, C_TEXT);
    for (int i = 0; i < SHOW_COUNT; i++) {
        lv_obj_t *r = row(c, 16);
        lv_obj_set_height(r, s_wide ? 72 : OS_ROW_MIN);
        lv_obj_set_clickable(r, true);
        lv_obj_add_event_cb(r, act_cb, LV_EVENT_CLICKED, ACT(A_SHOW, i));
        radio_dot(r, i == (int)s_show);
        lv_obj_t *k = grow_col(r, 2);
        text(k, T(NAME[i]), F26, C_TEXT);
        fit_text(row(k, 0), T(SUB[i]), F20, C_DIM);
    }
}

/* ------------------------------------------------------ an eclipse of the sun */

static sky_sun_local_t s_sun_ecl;

static const sky_place_t *ecl_place(void) { return s_has_else ? &s_else : &s_place; }

/* As the moon covers it, with the horizon down. */
static void sun_disc(const sky_pic_t *p, float x, float y, float r, double t, uint32_t bg)
{
    sky_sun_ecl_t e;
    sky_sun_eclipse_at(t, ecl_place(), &e);
    const float u = r / e.rs;
    if (e.cover >= 1) { /* the corona, seen only then */
        for (int i = 12; i > 0; i--) {
            sky_disc(p, x, y, r * (1 + 0.03f * (float)i), 0xdfe8ff, 0.07f);
        }
    } else {
        sky_disc(p, x, y, r * 1.2f, 0xff9d3c, 0.14f);
        sky_disc(p, x, y, r, C_SUN, 1);
    }
    sky_disc(p, x + e.dx * u, y - e.dy * u, e.rm * u, bg, 1);
}

static void ecl_paint(void)
{
    char s[64];
    char v[16];
    sky_fill(&s_live.pic, 0, 0, s_live.pic.w, s_live.pic.h, 0x05070a, 1);
    sun_disc(&s_live.pic, (float)s_live.w / 2, (float)s_live.h / 2 + 6, (float)s_live.h * 0.33f, s_live.t, 0x05070a);
    sky_round(&s_live.pic, 16, C_BG);
    lv_obj_invalidate(s_live.img);
    sky_sun_ecl_t e;
    sky_sun_eclipse_at(s_live.t, ecl_place(), &e);
    snprintf(s, sizeof s, "%s · %d" "\xC2\xA0" "%%", fmt_clock(s_live.t, v, sizeof v), percent_of(e.cover));
    set_text(s_live.title, s);
}

static void ecl_fact(lv_obj_t *r, int name, double t, bool hot)
{
    char v[16];
    char w[24];
    const sky_hz_t h = sky_hz(&SUN, t, ecl_place());
    fact(r, T(name), fmt_clock(t, v, sizeof v), h.alt > SKY_RISE_SUN ? fmt_where(h, w, sizeof w) : T(T_SUN_DOWN), hot);
}

static void ecl_place_button(lv_obj_t *parent)
{
    char s[96];
    char v[64];
    if (s_has_else) {
        snprintf(s, sizeof s, T(T_SEEN_FROM), fmt_place(&s_else, 2, v, sizeof v));
        wrap_text(parent, s, F20, C_SUN);
        lv_obj_t *b = chip(parent, AETHER_SYM_GPS, T(T_BACK_HERE), F20, false, A_HERE, 0);
        lv_obj_set_width(b, lv_pct(100));
    }
    lv_obj_t *b = chip(parent, AETHER_SYM_PIN, T(T_ELSEWHERE), F20, false, A_ELSE, 0);
    lv_obj_set_width(b, lv_pct(100));
}

static void build_sun_eclipse(lv_obj_t *page)
{
    char s[128];
    char v[32];
    heading(page, T(T_SUN_ECLIPSE), fmt_day(T_FMT_FULL, s_event.t, s, sizeof s));
    lv_obj_t *body = scroller(page, s_wide ? 12 : 16);
    sky_sun_eclipse(sky_next_phase(s_event.t - 3 * SKY_DAY, 0), ecl_place(), &s_sun_ecl);
    const sky_sun_local_t *e = &s_sun_ecl;
    if (e->kind == SKY_ECL_NONE) {
        lv_obj_t *c = card(body, C_NOTE, 20, 16, 4);
        wrap_text(c, T(s_has_else ? T_NOT_FROM_THERE : T_NOT_FROM_HERE), F26, C_TEXT);
        wrap_text(c, T(T_ELSE_HINT), F20, C_DIM);
        ecl_place_button(body);
        return;
    }
    lv_obj_t *a;
    lv_obj_t *b;
    const int w = s_wide ? s_cw * 385 / 1000 : s_cw;
    const int extra = s_wide ? s_ch - 472 : s_ch - 960;
    const int h = (s_wide ? 230 : 240) + (extra > 0 ? extra : 0);
    split(body, w, &a, &b);
    lv_obj_t *o = box(a, 0x05070a, 16);
    lv_obj_set_size(o, w, h);
    s_live.w = w;
    s_live.h = h;
    s_live.a = e->begin;
    s_live.b = e->end;
    s_live.t = e->best;
    s_live.img = picture(o, w, h, C_BG, &s_live.pic);
    s_live.title = text(o, "", F20, C_DIM);
    lv_obj_set_pos(s_live.title, 16, 10);
    ecl_paint();
    bar(a, 1000, (int)((e->best - e->begin) / (e->end - e->begin) * 1000), SCRUB_ECLIPSE);
    lv_obj_t *r = row(a, 0);
    const int z = s_wide ? 64 : 80;
    const double at[] = {e->begin + 600, (e->begin + e->max) / 2, e->max, (e->max + e->end) / 2, e->end - 600};
    for (int i = 0; i < 5; i++) {
        lv_obj_t *c = grow_col(r, 2);
        lv_obj_set_flex_align(c, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        sky_pic_t p;
        picture(c, z, z, C_BG, &p);
        sun_disc(&p, (float)z / 2, (float)z / 2, (float)z * 0.36f, at[i], C_BG);
        text(c, fmt_clock(at[i], v, sizeof v), F20, i == 2 ? C_SUN : C_DIM);
    }
    r = row(b, 12);
    ecl_fact(r, T_BEGINS, e->begin, false);
    ecl_fact(r, T_MAXIMUM, e->max, true);
    ecl_fact(r, T_ENDS, e->end, false);
    lv_obj_t *c = card(b, C_CARD, 20, s_wide ? 8 : 14, s_wide ? 4 : 8);
    if (e->kind == SKY_ECL_PARTIAL) {
        snprintf(s, sizeof s, "%d" "\xC2\xA0" "%%", percent_of(e->cover));
        pair(c, T(T_COVERED), s);
    } else {
        const int secs = (int)(e->tot_end - e->tot_begin + 0.5);
        snprintf(s, sizeof s, "%d min %02d s", secs / 60, secs % 60);
        pair(c, T(e->kind == SKY_ECL_TOTAL ? T_TOTAL_FOR : T_ANNULAR_FOR), s);
    }
    fmt_length(e->end - e->begin, v, sizeof v);
    pair(c, T(T_LASTS_HERE), v);
    c = card(b, 0x3a2608, 20, s_wide ? 10 : 14, 0);
    r = row(c, 16);
    text(r, AETHER_SYM_WARNING, &aether_icons_40, C_WARN);
    wrap_text(grow_col(r, 0), T(e->kind == SKY_ECL_TOTAL ? T_GLASSES_TOTAL : T_GLASSES), F20, 0xffdca0);
    ecl_place_button(b);
}

/* ----------------------------------------------------- an eclipse of the moon */

static void shadow_picture(lv_obj_t *parent, const sky_moon_ecl_t *e, int w, int h)
{
    sky_shadow_t s;
    sky_shadow_at(e->max, &s);
    const float turn = s_place.lat < 0 ? -1.0f : 1.0f; /* the south sees it upside down */
    float u = (float)w / (2 * (s.penumbra + 3 * s.moon));
    const float tall = (float)h / (s.penumbra + s.moon * 4 + fabsf(s.y) + 0.1f);
    u = u > tall ? tall : u;
    lv_obj_t *o = box(parent, 0x0b0f15, 16);
    lv_obj_set_size(o, w, h);
    sky_pic_t p;
    picture(o, w, h, 0x0b0f15, &p);
    s_live.w = w;
    s_live.h = h;
    const float cx = (float)w / 2;
    const float cy = (float)h / 2 + turn * s.y * u * 0.7f;
    sky_disc(&p, cx, cy, s.penumbra * u, 0x1f2937, 1);
    sky_disc(&p, cx, cy, s.umbra * u, 0x4a1f1a, 1);
    const double at[3] = {e->pen[0], e->max, e->pen[1]};
    for (int i = 0; i < 3; i++) {
        if (at[i] == 0) {
            continue;
        }
        sky_shadow_t m;
        sky_shadow_at(at[i], &m);
        const float x = cx - turn * m.x * u; /* east is to the left, looking up */
        const float y = cy - turn * m.y * u;
        const float r = m.moon * u;
        const int n = (int)r + 1;
        for (int j = -n; j <= n; j++) {
            for (int k = -n; k <= n; k++) {
                const float d = sqrtf((float)(j * j + k * k));
                const float px = x + (float)k;
                const float py = y + (float)j;
                const float sh = sqrtf((px - cx) * (px - cx) + (py - cy) * (py - cy));
                const float in = m.umbra * u - sh;
                const uint32_t lit = i == 1 ? 0xe9e6dc : 0x99a0ab;
                sky_dot(&p, (int)px, (int)py, in > 0 ? 0xa04a35 : lit, r - d + 0.5f > 1 ? 1 : r - d + 0.5f);
            }
        }
        char v[16];
        chart_text(o, x, y - r - 30, fmt_clock(at[i], v, sizeof v), 0xffffff);
    }
    sky_round(&p, 16, C_BG);
    chart_text(o, cx, cy - turn * (s.y > 0 ? -1.0f : 1.0f) * s.umbra * u * 0.35f - 12, T(T_SHADOW), 0xf0b8a8);
}

static void moon_ecl_row(lv_obj_t *c, int name, double t, bool hot, bool first)
{
    char v[16];
    char w[24];
    if (t == 0) { /* it has no such part; before 1970 times are negative */
        return;
    }
    if (!first) {
        rule_above(c);
    }
    lv_obj_t *r = row(c, 8);
    lv_obj_set_height(r, s_wide ? 44 : 50);
    fit_text(r, T(name), F20, hot ? C_TEXT : C_DIM);
    const sky_hz_t h = sky_hz(&MOON, t, &s_place);
    text(r, h.alt > SKY_RISE_MOON ? fmt_where(h, w, sizeof w) : T(T_MOON_DOWN), F20, C_DIM);
    lv_obj_t *l = text(r, fmt_clock(t, v, sizeof v), F26, hot ? C_SUN : C_TEXT);
    lv_obj_set_width(l, strlen(v) > 5 ? 116 : 80);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
}

static void build_moon_eclipse(lv_obj_t *page)
{
    char s[128];
    sky_moon_ecl_t e;
    heading(page, T(T_MOON_ECLIPSE), fmt_day(T_FMT_FULL, s_event.t, s, sizeof s));
    lv_obj_t *body = scroller(page, s_wide ? 12 : 16);
    sky_moon_eclipse(sky_next_phase(s_event.t - 3 * SKY_DAY, 2), &s_place, &e);
    lv_obj_t *a;
    lv_obj_t *b;
    const int w = s_wide ? s_cw * 52 / 100 : s_cw;
    split(body, w, &a, &b);
    shadow_picture(a, &e, w, s_wide ? s_ch - 84 : s_ch - 600);
    lv_obj_t *c = card(b, C_NOTE, 20, 14, 4);
    if (e.umbral >= 1) {
        fmt_length(e.tot[1] - e.tot[0], s, sizeof s);
        char l[96];
        snprintf(l, sizeof l, T(T_MOON_TOTAL), s);
        wrap_text(c, l, F26, C_TEXT);
    } else if (e.umbral > 0) {
        snprintf(s, sizeof s, T(T_MOON_PARTIAL), percent_of(e.umbral));
        wrap_text(c, s, F26, C_TEXT);
    } else {
        wrap_text(c, T(T_MOON_PENUMBRAL), F26, C_TEXT);
    }
    int seen = T_MOON_SEEN_PART;
    if (!e.any) {
        seen = T_NOT_FROM_HERE;
    } else if (e.whole) {
        seen = T_MOON_SEEN_ALL;
    }
    wrap_text(c, T(seen), F20, C_DIM);
    c = card(b, C_CARD, 20, 4, 0);
    moon_ecl_row(c, T_PEN_IN, e.pen[0], false, true);
    moon_ecl_row(c, T_PAR_IN, e.par[0], false, false);
    moon_ecl_row(c, T_TOT_IN, e.tot[0], false, false);
    moon_ecl_row(c, T_MAXIMUM, e.max, true, false);
    moon_ecl_row(c, T_TOT_OUT, e.tot[1], false, false);
    moon_ecl_row(c, T_PAR_OUT, e.par[1], false, false);
    moon_ecl_row(c, T_PEN_OUT, e.pen[1], false, false);
}

/* ------------------------------------------------------------ a meteor shower */

/* The two hours in the dark with the radiant highest. */
static bool shower_best(const sky_target_t *from, double noon, double *a, double *b)
{
    static const float DARK[] = {NAUTICAL, CIVIL};
    for (int k = 0; k < 2; k++) {
        double best = NEVER;
        float top = -90;
        for (int i = 0; i < 144; i++) {
            const double t = noon + i * 600.0;
            const float alt = sky_hz(from, t, &s_place).alt;
            if (alt > top && sky_hz(&SUN, t, &s_place).alt < DARK[k]) {
                top = alt;
                best = t;
            }
        }
        if (best <= NEVER) {
            continue;
        }
        *a = best - HOUR;
        *b = best + HOUR;
        sky_cross_t x[2];
        if (sky_alt_crossings(&SUN, DARK[k], best, best + HOUR, &s_place, x, 2)) {
            *b = x[0].t;
            *a = *b - 2 * HOUR;
        } else if (sky_alt_crossings(&SUN, DARK[k], best - HOUR, best, &s_place, x, 2)) {
            *a = x[0].t;
            *b = *a + 2 * HOUR;
        }
        return top > 5;
    }
    return false;
}

static void build_shower(lv_obj_t *page)
{
    char s[128];
    char v[32];
    char d[48];
    const sky_shower_t *k = &SKY_SHOWER[s_event.sub];
    const sky_target_t from = {SKY_FIXED, k->ra, k->dec};
    /* The night nearest to the peak: noon to noon around it. */
    const double date = floor((to_local(s_event.t) - 12 * HOUR) / SKY_DAY) * SKY_DAY;
    const double noon = to_utc(date + 12 * HOUR);
    heading(page, event_name(&s_event), T(T_SHOWER));
    lv_obj_t *body = scroller(page, 16);
    lv_obj_t *a;
    lv_obj_t *b;
    const int w = s_wide ? s_cw * 555 / 1000 : s_cw;
    double t0 = 0;
    double t1 = 0;
    const bool seen = shower_best(&from, noon, &t0, &t1);
    split(body, w, &a, &b);
    lv_obj_t *c = card(b, seen ? C_COOL : C_NOTE, 20, 14, 2);
    if (seen) {
        text(c, T(T_BEST), F20, C_SHOWER);
        fmt_range(t0, t1, v, sizeof v);
        text(c, v, s_wide || strlen(v) > 16 ? F32 : &aether_display_48, C_TEXT);
        fmt_date(T_FMT_LONG, date, d, sizeof d);
        snprintf(s, sizeof s, T(T_NIGHT_OF), d);
        wrap_text(c, s, F20, C_DIM);
    } else {
        wrap_text(c, T(T_NOT_FROM_HERE), F26, C_TEXT);
        wrap_text(c, T(T_RADIANT_LOW), F20, C_DIM);
    }
    night_t n;
    night_of(date, &n);
    const int extra = s_wide ? s_ch - 472 : s_ch - 960;
    lv_obj_t *o = chart(a, w, (s_wide ? 250 : 290) + (extra > 0 ? extra : 0), n.dusk - HOUR, n.dawn + HOUR, -22, 95);
    chart_curve(&MOON, C_MOON, 4, true);
    chart_curve(&from, C_SHOWER, 5, false);
    chart_hours(o, 3);
    if (seen) {
        const double mid = (t0 + t1) / 2;
        const float alt = sky_hz(&from, mid, &s_place).alt;
        dot_move(chart_dot(o, C_SHOWER), mid, alt);
    }
    legend(a, C_SHOWER, T(T_RADIANT), T(T_MOON));
    c = card(b, C_CARD, 20, 16, 10);
    snprintf(s, sizeof s, "%s, %s", fmt_day(T_FMT_SHORT, s_event.t, d, sizeof d), fmt_clock(s_event.t, v, sizeof v));
    pair(c, T(T_MAXIMUM), s);
    snprintf(s, sizeof s, T(T_UP_TO), k->zhr);
    pair(c, T(T_PER_HOUR), s);
    if (seen) {
        pair(c, T(T_LOOK), fmt_where(sky_hz(&from, (t0 + t1) / 2, &s_place), s, sizeof s));
    }
    snprintf(s, sizeof s, "%d" "\xC2\xA0" "%%", percent_of(sky_moon_lit((n.dusk + n.dawn) / 2)));
    sky_cross_t x[3];
    const int m = sky_alt_crossings(&MOON, SKY_RISE_MOON, n.dusk, n.dawn, &s_place, x, 3);
    if (m > 0) {
        const size_t q = strlen(s);
        snprintf(s + q, sizeof s - q, T(x[0].up ? T_MOON_RISES_AT : T_MOON_SETS_AT), fmt_clock(x[0].t, v, sizeof v));
    }
    pair(c, T(T_MOON), s);
    wrap_text(s_wide ? a : b, T(T_RATE_NOTE), F20, C_DIM);
}

/* ------------------------------------------------------- position, settings */

void big_button(lv_obj_t *parent, const char *s, bool on, action_t a, int v)
{
    lv_obj_t *b = wide_button(parent, s, on, a, v);
    if (s_wide) {
        lv_obj_set_width(b, LV_SIZE_CONTENT);
        lv_obj_set_style_pad_hor(b, 40, LV_PART_MAIN);
    }
}

lv_obj_t *notice(lv_obj_t *page, const char *sym, uint32_t c, const char *title, const char *body, lv_obj_t **disc)
{
    lv_obj_t *o = scroller(page, s_wide ? 20 : 24);
    lv_obj_set_flex_align(o, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *t = box(o, C_CARD, 48);
    lv_obj_set_size(t, 96, 96);
    if (sym) {
        lv_obj_center(text(t, sym, &aether_icons_40, c));
    } else {
        *disc = t;
    }
    lv_obj_t *l = wrap_text(o, title, F32, C_TEXT);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    l = wrap_text(o, body, s_wide ? F20 : F26, C_DIM);
    lv_obj_set_style_max_width(l, 700, LV_PART_MAIN);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    return o;
}

/* A screen with nothing to show yet: what is missing and what to do. */
static void empty(lv_obj_t *page, const char *sym, uint32_t c, int title, int body, const char *yes, action_t ya, const char *no,
    action_t na)
{
    lv_obj_t *o = notice(page, sym, c, T(title), T(body), NULL);
    lv_obj_t *r = s_wide ? row(o, 20) : col(o, 16);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    big_button(r, yes, true, ya, 0);
    if (no) {
        big_button(r, no, false, na, 0);
    }
}

static bool build_gate(lv_obj_t *page)
{
    char s[96];
    char v[64];
    if (s_gate == G_SEARCH) {
        empty(page, AETHER_SYM_GPS, C_GOOD, T_SEARCHING, T_SEARCHING_SUB, T(T_TYPE_IT), A_TYPE, T(T_CANCEL), A_CANCEL);
    } else if (s_gate == G_OFF) {
        if (s_has_place) {
            snprintf(s, sizeof s, T(T_USE_LAST), fmt_place(&s_place, 2, v, sizeof v));
        }
        empty(page, AETHER_SYM_PIN, C_WARN, T_GPS_OFF, T_GPS_OFF_SUB, T(T_TYPE_IT), A_TYPE, s_has_place ? s : NULL, A_LAST);
    } else if (!os_time_is_set() && !s_picked) {
        empty(page, AETHER_SYM_CLOCK, C_WARN, T_NO_CLOCK, T_NO_CLOCK_SUB, T(T_USE_GPS), A_GPS, T(T_PICK_DATE), A_CAL);
    } else if (!s_has_place) {
        empty(page, AETHER_SYM_PIN, C_SUN, T_WHERE, T_WHERE_SUB, T(T_USE_GPS), A_GPS, T(T_TYPE_IT), A_TYPE);
    } else {
        return false;
    }
    return true;
}

lv_obj_t *toggle(lv_obj_t *parent, bool on, action_t a, int v)
{
    lv_obj_t *sw = lv_switch_create(parent);
    lv_obj_set_size(sw, 88, 48);
    lv_obj_set_ext_click_area(sw, 20);
    lv_obj_set_style_bg_color(sw, lv_color_hex(C_SUN), (lv_style_selector_t)LV_PART_INDICATOR | (lv_style_selector_t)LV_STATE_CHECKED);
    if (on) {
        lv_obj_add_state(sw, LV_STATE_CHECKED);
    }
    lv_obj_add_event_cb(sw, act_cb, LV_EVENT_VALUE_CHANGED, ACT(a, v));
    return sw;
}

static void build_settings(lv_obj_t *page)
{
    char s[128];
    heading(page, T(T_SETTINGS), NULL);
    lv_obj_t *body = scroller(page, 16);
    lv_obj_t *a;
    lv_obj_t *b;
    split(body, (s_cw - 20) / 2, &a, &b);
    lv_obj_t *c = card(a, C_CARD, 20, 16, 14);
    text(c, T(T_POSITION), F26, C_TEXT);
    lv_obj_t *r = row(c, 12);
    lv_obj_t *k = chip(r, NULL, "GPS", F20, !s_manual, A_MODE_GPS, 0);
    lv_obj_set_flex_grow(k, 1);
    k = chip(r, NULL, T(T_BY_HAND), F20, s_manual, A_TYPE, 0);
    lv_obj_set_flex_grow(k, 1);
    r = row(c, 16);
    text(r, AETHER_SYM_PIN, &aether_icons_28, s_manual ? C_SUN : C_GOOD);
    k = grow_col(r, 2);
    wrap_text(k, fmt_place(&s_place, 4, s, sizeof s), F26, C_TEXT);
    if (s_manual) {
        snprintf(s, sizeof s, "%s", T(T_TYPED));
    } else {
        char v[48];
        char d[24];
        const double at = (double)s_place_at;
        if (s_place_at) {
            snprintf(v, sizeof v, "%s, ", fmt_day(T_FMT_FULL, at, d, sizeof d));
            fmt_clock(at, v + strlen(v), sizeof v - strlen(v));
        } else {
            snprintf(v, sizeof v, "–");
        }
        snprintf(s, sizeof s, T(T_FROM_GPS), v);
    }
    wrap_text(k, s, F20, C_DIM);
    if (!s_manual) {
        k = button(c, 72, C_BTN, A_GPS, 0);
        lv_obj_set_width(k, lv_pct(100));
        text(k, T(T_UPDATE), F20, C_TEXT);
    }
    c = card(b, C_CARD, 20, 4, 0);
    r = row(c, 16);
    lv_obj_set_height(r, OS_ROW_MIN);
    k = grow_col(r, 2);
    wrap_text(k, T(T_STARS), F26, C_TEXT);
    wrap_text(k, T(T_STARS_SUB), F20, C_DIM);
    toggle(r, s_stars, A_STARS, 0);
    sats_settings(b);
    c = card(b, C_CARD, 20, 16, 8);
    text(c, T(T_HOW), F26, C_TEXT);
    wrap_text(c, T(T_HOW_SUB), F20, C_DIM);
}

/* A number with a point or a comma; false unless it is all of the text. */
static bool parse_degrees(const char *s, float limit, float *out)
{
    char b[24];
    size_t n = 0;
    for (; *s && n + 1 < sizeof b; s++) {
        if (*s != ' ') {
            b[n++] = *s == ',' ? '.' : *s;
        }
    }
    b[n] = '\0';
    char *end;
    const float v = strtof(b, &end);
    if (!n || *end || !(v >= -limit && v <= limit)) {
        return false;
    }
    *out = v;
    return true;
}

/* South and west by the letter; a minus from a real keyboard does as well. */
static bool typed_place(sky_place_t *p)
{
    if (!s_lat || !s_lon || !parse_degrees(lv_textarea_get_text(s_lat), 90, &p->lat) ||
        !parse_degrees(lv_textarea_get_text(s_lon), 180, &p->lon)) {
        return false;
    }
    p->lat = s_minus[0] && p->lat > 0 ? -p->lat : p->lat;
    p->lon = s_minus[1] && p->lon > 0 ? -p->lon : p->lon;
    return true;
}

static void typed_show(void)
{
    sky_place_t p;
    char s[64];
    set_text(s_typed, typed_place(&p) ? fmt_place(&p, 4, s, sizeof s) : T(T_TYPE_BOTH));
}

static void typed_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_READY && lv_event_get_target_obj(e) == s_lat) {
        os_input_focus(s_lon);
        return;
    }
    typed_show();
}

static char decimal_mark(void) { return os_i18n_lang() == OS_LANG_EN ? '.' : ','; }

/* The number keyboard has digits only: the mark comes from here. */
static void type_point(int which)
{
    lv_obj_t *t = which ? s_lon : s_lat;
    const char *old = t ? lv_textarea_get_text(t) : NULL;
    if (!old || strchr(old, '.') || strchr(old, ',')) {
        return;
    }
    char s[24];
    snprintf(s, sizeof s, "%s%c", old[0] ? old : "0", decimal_mark());
    lv_textarea_set_text(t, s);
    os_input_focus(t);
}

static void half_show(int which)
{
    char s[8];
    set_text(s_half[which], nth(T(T_DIRS), (which ? 2 : 0) + (s_minus[which] ? 4 : 0), s, sizeof s));
}

static lv_obj_t *field(lv_obj_t *parent, int which, bool filled, float v)
{
    lv_obj_t *c = s_wide ? grow_col(parent, 6) : col(parent, 6);
    text(c, T(which ? T_LONGITUDE : T_LATITUDE), F20, C_DIM);
    lv_obj_t *r = row(c, OS_TOUCH_GAP);
    lv_obj_t *t = lv_textarea_create(r);
    lv_textarea_set_one_line(t, true);
    lv_textarea_set_max_length(t, 9);
    lv_obj_set_flex_grow(t, 1);
    lv_obj_set_style_text_font(t, F32, LV_PART_MAIN);
    char s[24];
    const char mark[2] = {decimal_mark(), '\0'};
    snprintf(s, sizeof s, which ? "3%s7038" : "40%s4168", mark);
    lv_textarea_set_placeholder_text(t, s);
    if (filled) {
        const int x = (int)(fabsf(v) * 10000 + 0.5f);
        snprintf(s, sizeof s, "%d%s%04d", x / 10000, mark, x % 10000);
        lv_textarea_set_text(t, s);
    }
    s_minus[which] = filled && v < 0;
    os_input_bind_number(t);
    lv_obj_add_event_cb(t, typed_cb, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(t, typed_cb, LV_EVENT_READY, NULL);
    lv_obj_t *b = button(r, OS_CHIP_H, C_BTN, A_POINT, which);
    lv_obj_set_width(b, OS_CHIP_H);
    text(b, mark, F32, C_TEXT);
    b = button(r, OS_CHIP_H, C_BTN, A_HALF, which);
    lv_obj_set_width(b, OS_CHIP_H);
    s_half[which] = text(b, "", F32, C_SUN);
    half_show(which);
    return t;
}

static void build_manual(lv_obj_t *page)
{
    lv_obj_t *r = heading(page, T(s_for_else ? T_OTHER_PLACE : T_BY_HAND_TITLE), NULL);
    chip(r, NULL, T(T_SAVE), F20, true, A_SAVE, 0);
    lv_obj_t *body = scroller(page, 16);
    lv_obj_t *f = s_wide ? row(body, 20) : body;
    const bool filled = s_for_else ? s_has_else : s_has_place;
    const sky_place_t *p = s_for_else ? &s_else : &s_place;
    s_lat = field(f, 0, filled, p->lat);
    s_lon = field(f, 1, filled, p->lon);
    lv_obj_t *c = card(body, C_CARD, 20, 14, 4);
    s_typed = wrap_text(c, "", F26, C_TEXT);
    typed_show();
    char s[96];
    char d[4][8];
    for (int i = 0; i < 4; i++) {
        nth(T(T_DIRS), i * 2, d[i], sizeof d[i]);
    }
    snprintf(s, sizeof s, T(T_LETTERS), d[0], d[2], d[1], d[3]);
    wrap_text(c, s, F20, C_DIM);
}

/* ------------------------------------------------------------------ render */

static void build_event(lv_obj_t *page)
{
    switch (s_event.kind) {
    case SKY_EV_SUN_ECLIPSE: build_sun_eclipse(page); break;
    case SKY_EV_MOON_ECLIPSE: build_moon_eclipse(page); break;
    default: build_shower(page); break;
    }
}

static void build_tabs(lv_obj_t *page)
{
    if (s_tab == TAB_EVENTS) {
        events_year();
    }
    head(page);
    if (s_tab == TAB_SATS) {
        sats_tab(page);
        return;
    }
    lv_obj_t *body = scroller(page, 12);
    switch (s_tab) {
    case TAB_SUN: build_sun(body); break;
    case TAB_MOON: build_moon(body); break;
    case TAB_PLANETS: build_planets(body); break;
    default: build_events(body); break;
    }
}

static void render(void)
{
    s_pending = false;
    if (!s_root) {
        return;
    }
    sats_forget_widgets();
    lv_obj_clean(s_root);
    pics_free();
    memset(&s_live, 0, sizeof s_live);
    s_lat = s_lon = s_typed = s_half[0] = s_half[1] = NULL;
    lv_obj_set_scrollable(s_root, false);
    lv_obj_update_layout(s_root);
    s_rw = lv_obj_get_width(s_root);
    s_rh = lv_obj_get_height(s_root);
    s_wide = s_rw > s_rh;
    s_minute = (long)(now_utc() / 60);
    if (s_follow) {
        set_day(today());
    }
    lv_obj_t *page = box(s_root, C_BG, 0);
    lv_obj_set_size(page, lv_pct(100), lv_pct(100));
    lv_obj_set_style_pad_hor(page, 32, LV_PART_MAIN);
    lv_obj_set_style_pad_top(page, s_wide ? 4 : 8, LV_PART_MAIN);
    lv_obj_set_style_pad_bottom(page, s_wide ? 4 : 8, LV_PART_MAIN);
    lv_obj_set_style_pad_row(page, s_wide ? 10 : 16, LV_PART_MAIN);
    lv_obj_set_flex_flow(page, LV_FLEX_FLOW_COLUMN);
    lv_obj_update_layout(page); /* the root keeps clear of the panel's corners */
    s_cw = lv_obj_get_width(page) - 64;
    s_ch = lv_obj_get_height(page) - (s_wide ? 20 : 24);
    if (s_view == V_MANUAL) {
        build_manual(page);
        return;
    }
    if (s_view == V_CAL) {
        build_cal(page);
        return;
    }
    if (build_gate(page)) {
        return;
    }
    switch (s_view) {
    case V_YEAR: build_year(page); break;
    case V_PLANET: build_planet(page); break;
    case V_EVENT: build_event(page); break;
    case V_SETTINGS: build_settings(page); break;
    case V_PASS: sats_pass(page); break;
    case V_SAT: sats_one(page); break;
    case V_SAT_SHOW: sats_show(page); break;
    default: build_tabs(page); break;
    }
}

static void render_async(void *arg)
{
    (void)arg;
    render();
}

void request_render(void)
{
    if (!s_pending) {
        s_pending = true;
        lv_async_call(render_async, NULL);
    }
}

static void scrub_cb(lv_event_t *e)
{
    const int v = lv_slider_get_value(lv_event_get_target_obj(e));
    switch ((scrub_t)(uintptr_t)lv_event_get_user_data(e)) {
    case SCRUB_DAY: {
        const double t = s_live.a + (s_live.b - s_live.a) * v / (s_live.w - 1);
        s_live.t = t; /* from now on the finger's, not the clock's */
        dot_move(s_live.dot, t, sky_hz(&SUN, t, &s_place).alt);
        day_label(t);
        break;
    }
    case SCRUB_YEAR:
        s_year_day = v;
        year_day_texts();
        break;
    case SCRUB_SKY:
        s_live.t = s_sky_t = s_live.a + (s_live.b - s_live.a) * v / 1000;
        sky_paint();
        break;
    case SCRUB_ECLIPSE:
        s_live.t = s_live.a + (s_live.b - s_live.a) * v / 1000;
        ecl_paint();
        break;
    }
}

/* ---------------------------------------------------------------- the place */

static void gps_stop(void)
{
    if (s_gps_on) {
        os_location_stop();
        s_gps_on = false;
    }
}

static void gps_start(int seconds)
{
    s_gps_on = os_location_start();
    s_gps_until = seconds ? esp_timer_get_time() + seconds * 1000000LL : 0;
}

static void place_set(sky_place_t p, bool by_hand)
{
    /* Twenty kilometres move no time on the screen by more than a minute. */
    const bool moved = !s_has_place || fabsf(p.lat - s_place.lat) > 0.02f || fabsf(p.lon - s_place.lon) > 0.02f;
    s_place = p;
    s_has_place = true;
    s_manual = by_hand;
    s_place_at = !by_hand && os_time_is_set() ? (int64_t)os_time_now() : 0;
    if (moved) {
        s_ev_year = 0;
        s_sky_day = NO_DAY;
    }
    settings_save();
    if (moved || s_view == V_SETTINGS || s_gate != G_NONE) {
        request_render();
    }
}

static void gps_tick(void)
{
    if (!s_gps_on) {
        return;
    }
    os_location_t at = {.size = sizeof at};
    if (os_location_get(&at)) {
        if (os_time_is_set() || s_picked) {
            if (!s_picked && s_day == NO_DAY) {
                set_day(today());
            }
            gps_stop();
            place_set((sky_place_t){(float)at.lat, (float)at.lon}, false);
            s_gate = G_NONE;
        }
        return;
    }
    /* The user may switch the location on or off with the screen open. */
    if (s_gate == G_SEARCH && at.state == OS_LOCATION_OFF) {
        s_gate = G_OFF;
        request_render();
    } else if (s_gate == G_OFF && at.state == OS_LOCATION_SEARCHING) {
        s_gate = G_SEARCH;
        request_render();
    }
    if (s_gate == G_NONE && s_gps_until && esp_timer_get_time() > s_gps_until) {
        gps_stop();
    }
}

static void tick_cb(lv_timer_t *t)
{
    (void)t;
    gps_tick();
    sats_tick();
    if (os_time_is_set() && s_day == NO_DAY) { /* the clock has just been set */
        set_day(today());
        request_render();
    }
    /* Each minute the sun moves on; not under a finger, nor over what the
     * finger left. */
    if (s_view == V_TABS && s_tab == TAB_SUN && s_follow && s_live.t <= 0 && s_live.dot && !os_modal_is_open() &&
        s_minute != (long)(now_utc() / 60)) {
        request_render();
    }
}

/* ------------------------------------------------------------------ actions */

static void show_event(int i)
{
    const sky_event_t *e = &s_ev[i];
    if (e->kind == SKY_EV_PHASE || e->kind == SKY_EV_SEASON) {
        set_day(date_of(e->t));
        s_tab = e->kind == SKY_EV_PHASE ? TAB_MOON : TAB_SUN;
        s_view = V_TABS;
        return;
    }
    s_event = *e;
    s_has_else = false;
    s_view = V_EVENT;
}

static void cal_open(void)
{
    int d;
    if (s_day == NO_DAY) { /* no clock and nothing chosen yet */
        s_day = sky_utc(2027, 1, 1, 0);
    }
    sky_ymd(s_day, &s_cal_y, &s_cal_m, &d);
    s_view = V_CAL;
}

static int limit_year(int y)
{
    if (y < SKY_YEAR_MIN) {
        return SKY_YEAR_MIN;
    }
    return y > SKY_YEAR_MAX ? SKY_YEAR_MAX : y;
}

static void month_by(int by)
{
    const int m = s_cal_y * 12 + s_cal_m - 1 + by;
    if (m / 12 >= SKY_YEAR_MIN && m / 12 <= SKY_YEAR_MAX) {
        s_cal_y = m / 12;
        s_cal_m = m % 12 + 1;
    }
}

static void place_typed(void)
{
    sky_place_t p;
    if (!typed_place(&p)) {
        set_text(s_typed, T(T_TYPE_BOTH));
        return;
    }
    os_input_hide();
    if (s_for_else) {
        s_else = p;
        s_has_else = true;
        s_view = V_EVENT;
    } else {
        gps_stop();
        s_gate = G_NONE;
        s_view = V_TABS;
        place_set(p, true);
    }
}

static void year_open(void)
{
    int m;
    int d;
    sky_ymd(s_day, &s_year, &m, &d);
    s_year_day = (int)((s_day - sky_utc(s_year, 1, 1, 0)) / SKY_DAY + 0.5);
    s_year_day = s_year_day > 364 ? 364 : s_year_day;
    s_view = V_YEAR;
}

static bool act_calendar(action_t a, int v)
{
    switch (a) {
    case A_CAL: cal_open(); break;
    case A_MONTH_BY: month_by(v); break;
    case A_MONTH_PICK:
        s_pick_y = s_cal_y;
        month_sheet();
        return true;
    case A_PICK_YEAR_BY:
        s_pick_y = limit_year(s_pick_y + v);
        month_sheet();
        return true;
    case A_MONTH_SET:
        s_cal_y = s_pick_y;
        s_cal_m = v;
        os_modal_close();
        break;
    case A_CAL_DAY: set_day(sky_utc(s_cal_y, s_cal_m, v + 1, 0)); break;
    case A_CAL_TODAY:
        set_day(today());
        cal_open();
        break;
    case A_CAL_GO:
        s_picked = !os_time_is_set();
        s_view = V_TABS;
        break;
    default: return false;
    }
    request_render();
    return true;
}

static bool act_place(action_t a)
{
    switch (a) {
    case A_ELSE:
        s_for_else = true;
        s_view = V_MANUAL;
        break;
    case A_HERE: s_has_else = false; break;
    case A_MODE_GPS:
        if (!s_manual) {
            return true;
        }
        s_gate = G_SEARCH;
        s_view = V_TABS;
        gps_start(0);
        break;
    case A_GPS:
        s_gate = G_SEARCH;
        s_view = V_TABS;
        gps_start(0);
        break;
    case A_TYPE:
        s_for_else = false;
        s_view = V_MANUAL;
        break;
    case A_LAST:
    case A_CANCEL:
        gps_stop();
        s_gate = G_NONE;
        break;
    case A_SAVE: place_typed(); break;
    default: return false;
    }
    request_render();
    return true;
}

void act_cb(lv_event_t *e)
{
    const uintptr_t c = (uintptr_t)lv_event_get_user_data(e);
    const action_t a = (action_t)(c >> 16);
    const int v = (int16_t)(uint16_t)(c & 0xffff);
    if (act_calendar(a, v) || act_place(a)) {
        return;
    }
    switch (a) {
    case A_TAB: s_tab = v; break;
    case A_PREV: set_day(s_day - SKY_DAY); break;
    case A_NEXT: set_day(s_day + SKY_DAY); break;
    case A_SETTINGS: s_view = V_SETTINGS; break;
    case A_YEAR: year_open(); break;
    case A_YEAR_BY: s_year = limit_year(s_year + v); break;
    case A_PLANET:
        s_planet = v;
        s_view = V_PLANET;
        break;
    case A_LIST_YEAR_BY: s_ev_shown = limit_year(s_ev_shown + v); break;
    case A_FILTER: filter_open(); return;
    case A_POINT: type_point(v); return;
    case A_HALF:
        s_minus[v] = !s_minus[v];
        half_show(v);
        typed_show();
        return;
    case A_SHOW:
        s_show = (show_t)v;
        settings_save();
        os_modal_close();
        break;
    case A_EVENT: show_event(v); break;
    case A_SAT: sats_act(v); return;
    case A_STARS:
        s_stars = lv_obj_has_state(lv_event_get_target_obj(e), LV_STATE_CHECKED);
        settings_save();
        return;
    default: return;
    }
    request_render();
}

/* ---------------------------------------------------------------- lifecycle */

static void on_resize(lv_event_t *e)
{
    (void)e;
    /* The keyboard takes the bottom of the screen: drawing again would delete
     * the field it types into. */
    if (s_view == V_MANUAL && lv_obj_get_width(s_root) == s_rw) {
        return;
    }
    request_render();
}

static void on_create(lv_obj_t *root)
{
    s_root = root;
    s_pending = false;
    s_view = V_TABS;
    s_gate = G_NONE;
    s_tab = TAB_SUN;
    s_ev_year = s_ev_shown = 0;
    s_sky_day = NO_DAY;
    s_day = NO_DAY;
    s_follow = s_picked = s_has_else = s_for_else = s_gps_on = false;
    settings_load();
    sats_open();
    if (os_time_is_set()) {
        set_day(today());
    }
    if (s_has_place && !s_manual) {
        gps_start(180); /* where it was serves until it is found again */
    }
    s_tick = lv_timer_create(tick_cb, 1000, NULL);
    render();
    lv_obj_add_event_cb(root, on_resize, LV_EVENT_SIZE_CHANGED, NULL);
}

static void on_destroy(void)
{
    if (s_tick) {
        lv_timer_delete(s_tick);
        s_tick = NULL;
    }
    if (s_pending) {
        lv_async_call_cancel(render_async, NULL);
        s_pending = false;
    }
    if (os_modal_is_open()) {
        os_modal_close();
    }
    gps_stop();
    sats_close();
    lv_obj_clean(s_root); /* before the pictures it shows go */
    pics_free();
    s_root = NULL;
}

static bool on_back(void)
{
    if (s_view == V_MANUAL) {
        os_input_hide();
        s_view = s_for_else ? V_EVENT : V_TABS;
        s_for_else = false;
    } else if (s_view == V_CAL && !os_time_is_set() && !s_picked) {
        s_day = NO_DAY;
        s_view = V_TABS;
    } else if (sats_back()) {
        /* it chose */
    } else if (s_view != V_TABS) {
        s_view = V_TABS;
    } else if (s_gate != G_NONE) {
        gps_stop();
        s_gate = G_NONE;
    } else {
        return false;
    }
    request_render();
    return true;
}

/* Its name, icon and colour are in apps/sky/manifest.json. */
static const aether_app_t APP = {
    .api = AETHER_API,
    .on_create = on_create,
    .on_destroy = on_destroy,
    .on_back = on_back,
};
AETHER_APP(APP) // NOLINT(bugprone-casting-through-void): the SDK's entry macro; C has no reinterpret_cast
