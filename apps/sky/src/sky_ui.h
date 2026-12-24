/*
 * What sky.c lends to the screens of the satellites, sky_sats.c: the state
 * they share, times and directions written out, and the widgets.
 */
#pragma once

#include "aether_font.h"
#include "aether_icons.h"
#include "lvgl.h"
#include "sky_astro.h"
#include "sky_draw.h"

/* Short names, and not for the firmware to see. */
#pragma GCC visibility push(hidden)

#define C_BG     0x070a0e
#define C_CARD   0x161b22
#define C_BTN    0x26303b
#define C_LINE   0x2c3642
#define C_TEXT   0xe6edf3
#define C_DIM    0x9da7b3
#define C_SUN    0xffc94d
#define C_DARK   0x2b1d00
#define C_WARM   0x2b2310 /* the card of what the sun does next */
#define C_COOL   0x16243a
#define C_NOTE   0x1d2433
#define C_MOON   0xc9d6f2
#define C_SHOWER 0x9fd0ff
#define C_ECL    0xff9d5c
#define C_WARN   0xffb020
#define C_GOOD   0x3fd97f
#define C_NORTH  0xff7b72

#define F20 (&aether_font_20)
#define F26 (&aether_font_26)
#define F32 (&aether_font_32)

#define HOUR 3600.0
#define NEVER (-1e18)

/* ------------------------------------------------------------------- state */

enum { TAB_SUN, TAB_MOON, TAB_PLANETS, TAB_EVENTS, TAB_SATS, TABS };
typedef enum {
    V_TABS, V_YEAR, V_CAL, V_PLANET, V_EVENT, V_SETTINGS, V_MANUAL, V_PASS, V_SAT, V_SAT_SHOW
} view_t;

extern bool s_wide;
extern int s_cw, s_ch;     /* what is left inside the margins */
extern view_t s_view;
extern int s_tab;
extern sky_place_t s_place;
extern double s_day;       /* the day looked at, as sky_utc() of its date */
extern bool s_follow;      /* it is today, and goes on being it */
extern bool s_stars;

/* What a finger on a drawing moves. */
typedef struct {
    lv_obj_t *dot, *text, *title, *value, *line, *labels;
    lv_obj_t *row[5];
    sky_pic_t pic;
    lv_obj_t *img;
    double a, b; /* the drawing's ends */
    float lo, hi;
    int w, h;
    double t;
} live_t;
extern live_t s_live;

void request_render(void);
void settings_save(void);

/* ---------------------------------------------------------------- the times */

double now_utc(void);
double to_local(double t);
double to_utc(double local);
double date_of(double t); /* the local date of an instant, as s_day */
double today(void);
double night_date(void);  /* s_day, or the one before until the sun rises */

const char *nth(const char *list, int n, char *out, size_t cap); /* of "one|two|three" */
const char *fmt_clock(double t, char *out, size_t cap);
void fmt_range(double a, double b, char *out, size_t cap);
void fmt_length(double s, char *out, size_t cap);
const char *fmt_num(float v, int dec, char *out, size_t cap);
const char *fmt_short(double t, char *out, size_t cap); /* "24 dic" */
const char *fmt_dir(float az, char *out, size_t cap);   /* one of eight */

/* -------------------------------------------------------------- the widgets */

typedef enum {
    A_TAB, A_PREV, A_NEXT, A_CAL, A_SETTINGS, A_YEAR, A_YEAR_BY, A_MONTH_BY, A_MONTH_PICK, A_MONTH_SET, A_PICK_YEAR_BY,
    A_CAL_DAY, A_CAL_TODAY, A_CAL_GO, A_PLANET, A_LIST_YEAR_BY, A_FILTER, A_SHOW, A_EVENT, A_ELSE, A_HERE, A_GPS,
    A_TYPE, A_LAST, A_CANCEL, A_SAVE, A_MODE_GPS, A_STARS, A_POINT, A_HALF, A_SAT
} action_t;

#define ACT(a, v) ((void *)(uintptr_t)(((uintptr_t)(a) << 16) | (uint16_t)(int16_t)(v)))
void act_cb(lv_event_t *e);

lv_obj_t *picture(lv_obj_t *parent, int w, int h, uint32_t bg, sky_pic_t *out);
lv_obj_t *box(lv_obj_t *parent, uint32_t bg, int radius);
lv_obj_t *text(lv_obj_t *parent, const char *s, const lv_font_t *font, uint32_t colour);
lv_obj_t *wrap_text(lv_obj_t *parent, const char *s, const lv_font_t *font, uint32_t colour);
lv_obj_t *fit_text(lv_obj_t *parent, const char *s, const lv_font_t *font, uint32_t colour);
void set_text(lv_obj_t *l, const char *s);
lv_obj_t *row(lv_obj_t *parent, int gap);
lv_obj_t *col(lv_obj_t *parent, int gap);
lv_obj_t *grow_col(lv_obj_t *parent, int gap);
lv_obj_t *card(lv_obj_t *parent, uint32_t bg, int pad_hor, int pad_ver, int gap);
void rule_above(lv_obj_t *parent);
lv_obj_t *button(lv_obj_t *parent, int h, uint32_t bg, action_t a, int v);
lv_obj_t *chip(lv_obj_t *parent, const char *sym, const char *s, const lv_font_t *font, bool on, action_t a, int v);
lv_obj_t *wide_button(lv_obj_t *parent, const char *s, bool on, action_t a, int v);
void big_button(lv_obj_t *parent, const char *s, bool on, action_t a, int v);
lv_obj_t *toggle(lv_obj_t *parent, bool on, action_t a, int v);
lv_obj_t *radio_dot(lv_obj_t *parent, bool on);
lv_obj_t *fact(lv_obj_t *parent, const char *k, const char *v, const char *where, bool hot);
lv_obj_t *scroller(lv_obj_t *parent, int gap);
void split(lv_obj_t *body, int left, lv_obj_t **a, lv_obj_t **b);
lv_obj_t *heading(lv_obj_t *page, const char *title, const char *right);
/* What is missing, in the middle of the screen; `sym` may be NULL, and then
 * the 96 px disc for a drawing goes to `disc`. */
lv_obj_t *notice(lv_obj_t *page, const char *sym, uint32_t c, const char *title, const char *body, lv_obj_t **disc);

/* --------------------------------------------------------- the sky as a map */

/* A square of `z` for the map, in s_live, and its ground at the time t. */
void map_create(lv_obj_t *parent, int z);
void map_ground(double t);
void map_stars(double t, bool names);
/* Where it falls; false when it is under the horizon. */
bool map_spot(sky_hz_t h, float *x, float *y);
/* Keeps the names off a place, and puts one beside a point. */
void map_take(int x0, int y0, int x1, int y1);
void map_name(const char *s, float x, float y, float r, uint32_t c, bool must);

#pragma GCC visibility pop
