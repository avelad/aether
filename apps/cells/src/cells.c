/*
 * Cell Scanner — the 2G, 4G, 5G and NB-IoT cells around you and what they
 * broadcast (docs/apps/CELLS.md). An external app: built from apps/cells/ and loaded
 * from the microSD (docs/apps/EXTERNAL-APPS.md).
 *
 * cl_air.c receives on a task of its own; this file only draws the state it
 * copies out and asks for the next thing. A screen is laid out again when
 * what it shows changes, and the figures that move are set in place.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "aether/app.h"
#include "aether_font.h"
#include "cl_air.h"
#include "cl_nb.h"
#include "cl_plan.h"
#include "esp_timer.h"
#include "lvgl.h"
#include "os_appdata.h"
#include "os_chips.h"
#include "os_empty.h"
#include "os_i18n.h"
#include "os_metrics.h"
#include "os_modal.h"
#include "os_palette.h"
#include "os_power.h"
#include "os_rf.h"
#include "os_fmt.h"
#include "os_label.h"
#include "os_loading.h"
#include "os_signal.h"
#include "os_time.h"

#include "cells_i18n_T.inc"

static const char *T(int id)
{
    const char *s = T_STR[os_i18n_lang()][id];
    return s ? s : T_STR[OS_LANG_EN][id];
}

#define C_ACCENT 0x3fb6e8

static uint32_t tech_colour(int tech)
{
    switch (tech) {
    case 5:
        return 0x9a8cff;
    case 4:
        return 0x3fb6e8;
    case 3:
        return 0xb8c0ca;
    case CL_IOT:
        return 0x35c9a5;
    default:
        return OS_C_WARN;
    }
}

static const char *tech_name(int tech)
{
    static const char *const NAME[] = {"", "IoT", "2G", "3G", "4G", "5G"};
    return NAME[tech];
}

typedef enum {
    V_LIST,
    V_CELL,
    V_MAP,
    V_SPECTRUM
} view_t;

static lv_obj_t *s_root;
static lv_timer_t *s_tick;
static cl_state_t s;
static uint32_t s_gen_seen, s_signature;
static bool s_pending, s_wide;
static view_t s_view;
static unsigned s_want; /* what to search: CL_WANT_* */
static bool s_nag;      /* a search was asked for with nothing chosen */
static int s_filter; /* 0 for all, or the technology */
static int s_cell;
static int s_band;
static int s_pick = -1; /* the map's node, or the spectrum's cell */
static bool s_more;     /* all of a 2G cell's announced channels */
static bool s_asked;    /* the open cell's reading has been asked for */
static lv_obj_t *s_status, *s_graph, *s_level;
static lv_obj_t *s_sheet; /* the switches over the list, while they are open */
static lv_obj_t *s_ring; /* the search's, before the first cell */
/* A list screen's parts, kept while it is the same screen: its scroller stays,
 * so what changes under it does not move it. */
static lv_obj_t *s_head, *s_scroll, *s_body, *s_foot;
static bool s_fresh; /* another screen, or another part of this one */
static int s_shown_w;
static lv_point_precise_t s_points[CL_SPEC_MAX];
static int s_graph_w, s_graph_h;

/* -------------------------------------------------------------- formatting */

static void fmt_operator(const cl_cell_t *c, int which, char *out, size_t cap)
{
    if (which < c->info.plmn_count) {
        const cl_plmn_t *p = &c->info.plmn[which];
        cl_operator(p->mcc, p->mnc, p->mnc_digits, out, cap);
    } else {
        snprintf(out, cap, "%s", T(T_UNNAMED));
    }
}
/* "a" or "a · b", in place. */
static void add(char *out, size_t cap, const char *more)
{
    const size_t n = strlen(out);
    snprintf(out + n, cap - n, "%s%s", n ? " · " : "", more);
}
static int band_of(const cl_cell_t *c)
{
    return c->info.band ? c->info.band : cl_band_of(c->khz, c->nr);
}

/* The receiver's levels run from about 15 dB, where a cell is just found, to
 * 50 next to one. */
static int level_bars(float level)
{
    return 1 + (level >= 20) + (level >= 28) + (level >= 38);
}

/* ----------------------------------------------------------------- widgets */

static lv_obj_t *box(lv_obj_t *parent, uint32_t bg, int radius)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_set_style_bg_color(o, lv_color_hex(bg), LV_PART_MAIN);
    /* The ground is the shell's: it differs with the panel. */
    lv_obj_set_style_bg_opa(o, bg == OS_C_BG ? LV_OPA_TRANSP : LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(o, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(o, radius, LV_PART_MAIN);
    lv_obj_set_style_pad_all(o, 0, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(o, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(o, false);
    lv_obj_set_clickable(o, false);
    return o;
}
static lv_obj_t *text(lv_obj_t *parent, const char *t, const lv_font_t *font, uint32_t colour)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, lv_color_hex(colour), LV_PART_MAIN);
    lv_label_set_text(l, t);
    return l;
}
static lv_obj_t *wrap_text(lv_obj_t *parent, const char *t, const lv_font_t *font, uint32_t colour)
{
    lv_obj_t *l = text(parent, t, font, colour);
    lv_obj_set_width(l, lv_pct(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    return l;
}
static lv_obj_t *flex(lv_obj_t *parent, lv_flex_flow_t flow, int gap)
{
    lv_obj_t *o = box(parent, OS_C_BG, 0);
    lv_obj_set_width(o, lv_pct(100));
    lv_obj_set_height(o, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(o, flow);
    lv_obj_set_style_pad_row(o, gap, LV_PART_MAIN);
    lv_obj_set_style_pad_column(o, gap, LV_PART_MAIN);
    return o;
}
static lv_obj_t *card(lv_obj_t *parent)
{
    lv_obj_t *c = box(parent, OS_C_CARD, 16);
    lv_obj_set_width(c, lv_pct(100));
    lv_obj_set_height(c, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_all(c, 24, LV_PART_MAIN);
    lv_obj_set_style_pad_row(c, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    return c;
}

typedef enum {
    A_FILTER,
    A_WANT,
    A_TOGGLE,
    A_SCAN,
    A_STOP,
    A_ALL,
    A_SPECTRUM,
    A_CELL,
    A_AGAIN,
    A_MAP,
    A_PICK,
    A_BAND,
    A_MEASURE,
    A_MORE,
    A_WIFI
} action_t;
#define ACT(a, v) ((void *)(uintptr_t)(((uintptr_t)(a) << 24) | (uintptr_t)(v)))
static void act_cb(lv_event_t *e);

static lv_obj_t *press(lv_obj_t *parent, uint32_t bg, int radius, action_t a, int v)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_style_bg_color(b, lv_color_hex(bg), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(b, radius, LV_PART_MAIN);
    lv_obj_add_event_cb(b, act_cb, LV_EVENT_CLICKED, ACT(a, v));
    return b;
}
static lv_obj_t *chip(lv_obj_t *parent, const char *label, action_t a, int v, bool active)
{
    return os_chip(parent, label, active, C_ACCENT, act_cb, ACT(a, v));
}
/* One of a row's buttons, as wide as the others. */
static void button(lv_obj_t *row, const char *label, action_t a, int v, bool main)
{
    lv_obj_t *b = press(row, main ? C_ACCENT : OS_C_BTN, 16, a, v);
    lv_obj_set_height(b, OS_ROW_MIN);
    lv_obj_set_style_pad_hor(b, 8, LV_PART_MAIN);
    lv_obj_set_width(b, 0);
    lv_obj_set_flex_grow(b, 1);
    lv_obj_t *l = text(b, label, &aether_font_26, main ? OS_C_DARK : OS_C_TEXT);
    lv_obj_set_width(l, lv_pct(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_center(l);
}
static lv_obj_t *buttons(lv_obj_t *parent)
{
    lv_obj_t *r = flex(parent, LV_FLEX_FLOW_ROW, OS_TOUCH_GAP);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    return r;
}
static void pair(lv_obj_t *parent, const char *k, const char *v, uint32_t colour)
{
    lv_obj_t *r = flex(parent, LV_FLEX_FLOW_ROW, 16);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    text(r, k, &aether_font_20, OS_C_DIM);
    lv_obj_t *l = text(r, v, &aether_font_26, colour);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
    lv_obj_set_flex_grow(l, 1);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
}
static void name_tag(lv_obj_t *parent, const char *name, uint32_t colour, bool filled)
{
    lv_obj_t *b = box(parent, filled ? colour : OS_C_CARD, 12);
    lv_obj_set_size(b, strlen(name) > 3 ? LV_SIZE_CONTENT : 60, 48);
    lv_obj_set_style_pad_hor(b, 8, LV_PART_MAIN);
    if (!filled) {
        lv_obj_set_style_border_width(b, 2, LV_PART_MAIN);
        lv_obj_set_style_border_color(b, lv_color_hex(colour), LV_PART_MAIN);
    }
    lv_obj_center(text(b, name, &aether_font_26, filled ? OS_C_DARK : colour));
}
static void tag(lv_obj_t *parent, int tech, bool filled)
{
    name_tag(parent, tech_name(tech), tech_colour(tech), filled);
}

/* ------------------------------------------------------------------- texts */

static int seconds(void)
{
    const int64_t d = (esp_timer_get_time() - s.since_us) / 1000000;
    return d < 0 ? 0 : (int)d;
}
static const char *error_text(void)
{
    switch (s.err) {
    case CL_WIFI_ON:
        return T(T_WIFI_ON);
    case CL_NO_RADIO:
        return T(T_NO_RADIO);
    case CL_NO_MEMORY:
        return T(T_NO_MEMORY);
    default:
        return T(T_RADIO_FAILED);
    }
}
static int percent(void)
{
    return s.steps ? s.step * 100 / s.steps : 0;
}
/* Whether the list shows it, and how many it does. */
static bool listed(const cl_cell_t *c)
{
    return !s_filter || s_filter == cl_tech(c);
}
static int listed_count(void)
{
    int n = 0;
    for (int i = 0; i < s.count; i++) {
        n += listed(&s.cells[i]);
    }
    return n;
}
static int operators(void)
{
    int n = 0;
    for (int i = 0; i < s.count; i++) {
        bool first = s.cells[i].info.plmn_count > 0 && listed(&s.cells[i]);
        for (int j = 0; j < i && first; j++) {
            const cl_info_t *a = &s.cells[i].info;
            const cl_info_t *b = &s.cells[j].info;
            first = !b->plmn_count || !listed(&s.cells[j]) || a->plmn[0].mcc != b->plmn[0].mcc || a->plmn[0].mnc != b->plmn[0].mnc;
        }
        n += first;
    }
    return n;
}
/* A search that has found nothing yet: the list shows its progress instead. */
static bool seeking(void)
{
    return s_view == V_LIST && s.job == CL_SCAN && !s.count;
}
/* ---- what to search ---- */

static const struct {
    unsigned want;
    const char *name, *where;
    uint8_t tech; /* whose colour it wears */
    uint8_t minutes; /* measured on V1 */
} KIND[] = {
    {CL_WANT_2G, "2G", "900 MHz", 2, 2},
    {CL_WANT_IOT, "IoT", "800 MHz", CL_IOT, 3},
    {CL_WANT_WIDE, "4G/5G", "1850–2700 MHz", 4, 5},
};
#define KINDS ((int)(sizeof KIND / sizeof KIND[0]))
#define WANT_FILE    "want"
#define WANT_VERSION 1

static unsigned can(void)
{
    return (s.has_2g ? CL_WANT_2G | CL_WANT_IOT : 0) | (s.has_4g ? CL_WANT_WIDE : 0);
}
/* More than one answer: with the co-processor alone there is nothing to ask. */
static bool choice(void)
{
    return s.has_2g;
}
/* The file has what is left out, so what another board receives besides is in. */
static void want_load(void)
{
    uint8_t b[2];
    s_want = can();
    if (os_appdata_read(WANT_FILE, b, sizeof b) == (int)sizeof b && b[0] == WANT_VERSION && s_want & ~(unsigned)b[1]) {
        s_want &= ~(unsigned)b[1];
    }
}
static void want_save(void)
{
    const uint8_t b[2] = {WANT_VERSION, (uint8_t)(~s_want & can())};
    if (s_want) {
        os_appdata_write(WANT_FILE, b, sizeof b);
    }
}
static int minutes(unsigned want)
{
    int n = 0;
    for (int i = 0; i < KINDS; i++) {
        n += want & KIND[i].want ? KIND[i].minutes : 0;
    }
    return n;
}
/* The switches are the list's screen before the first search. */
static bool asking(void)
{
    return s_view == V_LIST && choice() && !s.count && s.job != CL_SCAN;
}
/* The Wi-Fi stopped a search, and is in the way of the next one too. */
static bool wifi_stops(void)
{
    return s.err == CL_WIFI_ON && s_want & CL_WANT_WIDE;
}

/* What the task is at; the line under each screen's title. */
static void status_text(char *out, size_t cap)
{
    out[0] = '\0';
    if (s.err != CL_OK) {
        snprintf(out, cap, "%s", error_text());
    } else if (s.job == CL_SCAN) {
        snprintf(out, cap, T(s.naming ? T_NAMING : T_SEARCHING), percent());
    } else if (s.job == CL_SPECTRUM) {
        snprintf(out, cap, T(T_MEASURING), percent());
    } else if (s_view == V_CELL && s.job == CL_READ && s.cell == s_cell) {
        if (s.step) {
            snprintf(out, cap, T(T_READING), s.step + 1 > s.steps ? s.steps : s.step + 1, s.steps, seconds());
        } else {
            snprintf(out, cap, T(T_TUNING), seconds());
        }
    } else if (s.job == CL_READ && s.all) {
        snprintf(out, cap, T(T_READING_ALL), s.all_done + 1, s.all_count);
    } else if (s_view == V_LIST && listed_count()) {
        const int n = operators();
        if (n) {
            snprintf(out, cap, T(T_TOTALS), listed_count(), n);
        } else {
            snprintf(out, cap, T(T_COUNT_CELLS), listed_count());
        }
    }
}

/* -------------------------------------------------------------------- list */

/* Where an NB-IoT carrier is, against the operator's 4G. */
static int place_text(const cl_cell_t *c)
{
    switch (c->place) {
    case CL_NB_GUARD:
        return T_PLACE_GUARD;
    case CL_NB_ALONE:
        return T_PLACE_ALONE;
    default:
        return T_PLACE_IN;
    }
}
/* "de las 18:10", or "del 27/12/2026" on another day. */
static void fmt_seen(int64_t seen, char *out, size_t cap)
{
    char at[48];
    char now[48];
    os_time_stamp(seen, at, sizeof at);
    os_time_stamp(os_time_now(), now, sizeof now);
    char *clock = strchr(at, ':'); /* the date, a space and the time */
    while (clock && clock > at && *clock != ' ') {
        clock--;
    }
    if (!seen || !os_time_is_set() || !clock || clock == at) {
        snprintf(out, cap, "%s", T(T_EARLIER));
        return;
    }
    const bool today = !strncmp(at, now, (size_t)(clock - at) + 1);
    *clock = '\0';
    snprintf(out, cap, T(today ? T_OF_TIME : T_OF_DAY), today ? clock + 1 : at);
}
static void cell_row(lv_obj_t *list, int i)
{
    const cl_cell_t *c = &s.cells[i];
    const int tech = cl_tech(c);
    char line[160] = "";
    char t[64];
    lv_obj_t *row = press(list, OS_C_CARD, 16, A_CELL, i);
    lv_obj_set_width(row, lv_pct(100));
    lv_obj_set_height(row, LV_SIZE_CONTENT);
    lv_obj_set_style_min_height(row, OS_ROW_MIN, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(row, 20, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(row, 16, LV_PART_MAIN);
    lv_obj_set_style_pad_column(row, 20, LV_PART_MAIN);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    tag(row, tech, true);

    lv_obj_t *mid = flex(row, LV_FLEX_FLOW_COLUMN, 4);
    lv_obj_set_width(mid, 0);
    lv_obj_set_flex_grow(mid, 1);
    uint32_t centre;
    uint32_t width;
    const bool span = cl_cell_span(c, &centre, &width);
    os_fmt_num(t, sizeof t, (span ? centre : c->khz) / 1000.0, 0, 2);
    snprintf(line, sizeof line, "%s MHz", t);
    text(mid, line, &aether_font_26, OS_C_TEXT);
    line[0] = '\0';
    if (c->gsm) {
        snprintf(line, sizeof line, T(T_CHANNEL_N), cl_arfcn_900(c->khz));
        line[0] = (char)(line[0] == 'c' ? 'C' : line[0]);
        if (c->info.sib1) {
            snprintf(t, sizeof t, T(T_CELL_N), (unsigned)c->info.cell_id);
            add(line, sizeof line, t);
        }
    } else if (c->iot) {
        snprintf(line, sizeof line, "%u kHz · %s", (unsigned)width, T(place_text(c)));
    } else if (span) {
        os_fmt_num(t, sizeof t, width / 1000.0, 0, 2);
        const size_t n = strlen(t);
        snprintf(t + n, sizeof t - n, " MHz");
        add(line, sizeof line, t);
    }
    for (int k = 1; k < c->info.plmn_count; k++) {
        char name[32];
        fmt_operator(c, k, name, sizeof name);
        snprintf(t, sizeof t, T(T_WITH), name);
        add(line, sizeof line, t);
    }
    if (c->nr && c->info.sib1) {
        add(line, sizeof line, T(T_SA));
    }
    if (cl_tech(c) == 4 && c->info.plmn_count && c->info.plmn[0].five_g) {
        add(line, sizeof line, T(T_OFFERS_5G));
    }
    if (c->weak) {
        add(line, sizeof line, T(T_WEAK));
    }
    if (!line[0]) {
        snprintf(line, sizeof line, "PCI %u", c->pci);
    }
    wrap_text(mid, line, &aether_font_20, OS_C_DIM);
    if (c->old) {
        fmt_seen(c->seen, t, sizeof t);
        wrap_text(mid, t, &aether_font_20, OS_C_DIM);
    }

    os_fmt_unit(t, sizeof t, c->level, 0, "dB");
    os_signal_set_level(os_signal_create(row), level_bars(c->level), t);
}

/* What is not received here: what the 4G cells that were read announce of it,
 * once each. */
static int announced(lv_obj_t *list, int tech)
{
    int shown = 0;
    for (int i = 0; i < s.count; i++) {
        for (int k = 0; k < s.cells[i].info.nb_count && !s.cells[i].gsm; k++) {
            const cl_nb_t *x = &s.cells[i].info.nb[k];
            bool again = x->tech != tech;
            for (int j = 0; j < i && !again; j++) {
                for (int m = 0; m < s.cells[j].info.nb_count && !again && !s.cells[j].gsm; m++) {
                    const cl_nb_t *y = &s.cells[j].info.nb[m];
                    again = y->tech == tech && y->khz == x->khz && y->khz_top == x->khz_top;
                }
            }
            if (again) {
                continue;
            }
            char a[24];
            char b[24];
            char name[32];
            char line[64];
            char sub[128];
            lv_obj_t *row = card(list);
            lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
            lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
            lv_obj_set_style_pad_all(row, 20, LV_PART_MAIN);
            lv_obj_set_style_pad_column(row, 20, LV_PART_MAIN);
            tag(row, tech, false);
            lv_obj_t *mid = flex(row, LV_FLEX_FLOW_COLUMN, 4);
            lv_obj_set_width(mid, 0);
            lv_obj_set_flex_grow(mid, 1);
            os_fmt_num(a, sizeof a, x->khz / 1000.0, 0, 2);
            os_fmt_num(b, sizeof b, x->khz_top / 1000.0, 0, 2);
            if (x->khz == x->khz_top) {
                snprintf(line, sizeof line, "%s MHz", a);
            } else {
                snprintf(line, sizeof line, "%s–%s MHz", a, b);
            }
            wrap_text(mid, line, &aether_font_26, OS_C_TEXT);
            fmt_operator(&s.cells[i], 0, name, sizeof name);
            snprintf(sub, sizeof sub, T(T_BY), name);
            if (tech == 2) {
                snprintf(line, sizeof line, T(x->channels == 1 ? T_CHANNELS_ONE : T_CHANNELS), x->channels);
                add(sub, sizeof sub, line);
            }
            wrap_text(mid, sub, &aether_font_20, OS_C_DIM);
            shown++;
        }
    }
    return shown;
}

/* A switch for each kind this board receives; the whole row is what is tapped. */
static void build_want(lv_obj_t *list)
{
    lv_obj_t *l = wrap_text(list, T(s.scanned && !s.count ? T_NONE_FOUND : T_WANT), &aether_font_32, OS_C_TEXT);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    if (!s_wide) { /* sideways the three rows take the height there is */
        lv_obj_set_style_pad_top(l, 16, LV_PART_MAIN);
        l = wrap_text(list, T(T_ONLY_RX), &aether_font_20, OS_C_DIM);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
        lv_obj_set_style_pad_bottom(l, 16, LV_PART_MAIN);
    }
    /* Sideways the first two share a line. */
    lv_obj_t *line = s_wide ? flex(list, LV_FLEX_FLOW_ROW, OS_TOUCH_GAP) : list;
    for (int i = 0; i < KINDS; i++) {
        if (!(can() & KIND[i].want)) {
            continue;
        }
        char t[48];
        const bool shared = s_wide && KIND[i].want != CL_WANT_WIDE;
        lv_obj_t *row =
            press(shared ? line : list, OS_C_CARD, 16, A_TOGGLE, (int)KIND[i].want);
        lv_obj_set_width(row, shared ? 0 : lv_pct(100));
        lv_obj_set_flex_grow(row, shared ? 1 : 0);
        lv_obj_set_height(row, LV_SIZE_CONTENT);
        lv_obj_set_style_min_height(row, OS_ROW_MIN, LV_PART_MAIN);
        const int pad = s_sheet ? 12 : 20;
        lv_obj_set_style_pad_hor(row, pad, LV_PART_MAIN);
        lv_obj_set_style_pad_ver(row, 12, LV_PART_MAIN);
        lv_obj_set_style_pad_column(row, pad, LV_PART_MAIN);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        name_tag(row, KIND[i].name, tech_colour(KIND[i].tech), true);
        lv_obj_t *mid = flex(row, LV_FLEX_FLOW_COLUMN, 4);
        lv_obj_set_width(mid, 0);
        lv_obj_set_flex_grow(mid, 1);
        wrap_text(mid, KIND[i].where, &aether_font_26, OS_C_TEXT);
        snprintf(t, sizeof t, T(T_ABOUT_MIN), KIND[i].minutes);
        wrap_text(mid, t, &aether_font_20, OS_C_DIM);
        lv_obj_t *sw = lv_switch_create(row);
        lv_obj_set_size(sw, 64, 36);
        lv_obj_set_clickable(sw, false);
        lv_obj_set_style_bg_color(
            sw, lv_color_hex(C_ACCENT), (lv_style_selector_t)LV_PART_INDICATOR | (lv_style_selector_t)LV_STATE_CHECKED);
        if (s_want & KIND[i].want) {
            lv_obj_add_state(sw, LV_STATE_CHECKED);
        }
    }
}
/* How long it takes and what stops meanwhile, by the button. */
static void want_cost(lv_obj_t *parent)
{
    char t[64];
    lv_obj_t *c = flex(parent, LV_FLEX_FLOW_COLUMN, 4);
    if (s_wide) {
        lv_obj_set_width(c, 0);
        lv_obj_set_flex_grow(c, 1);
    } else {
        lv_obj_set_style_pad_bottom(c, 20, LV_PART_MAIN);
    }
    const lv_text_align_t side = s_wide ? LV_TEXT_ALIGN_LEFT : LV_TEXT_ALIGN_CENTER;
    const bool several = s_want & (s_want - 1);
    snprintf(t, sizeof t, T(several ? T_ABOUT_TOTAL : T_ABOUT_MIN), minutes(s_want));
    lv_obj_t *l = wrap_text(c, s_want ? t : T(T_WANT_NONE), &aether_font_26, s_nag ? OS_C_WARN : OS_C_TEXT);
    lv_obj_set_style_text_align(l, side, LV_PART_MAIN);
    if (s_want) {
        l = wrap_text(c, T(s_want & CL_WANT_WIDE ? T_PAUSES_ALL : T_PAUSES_MESH), &aether_font_20, OS_C_DIM);
        lv_obj_set_style_text_align(l, side, LV_PART_MAIN);
    }
}
static void want_foot(lv_obj_t *parent)
{
    if (!s_wide) {
        want_cost(parent);
    }
    lv_obj_t *r = buttons(parent);
    if (s_wide) {
        want_cost(r);
    }
    button(r, T(T_SEARCH), A_SCAN, 0, true);
}
static void sheet_gone(lv_event_t *e)
{
    (void)e;
    s_sheet = NULL;
}
static void sheet_fill(void)
{
    lv_obj_clean(s_sheet);
    build_want(s_sheet);
    want_foot(s_sheet);
}
static void sheet_open(void)
{
    s_sheet = os_modal_open(OS_MODAL_SHEET);
    lv_obj_add_event_cb(s_sheet, sheet_gone, LV_EVENT_DELETE, NULL);
    sheet_fill();
}
/* The chip over the list: what the next search looks for. */
static void want_chip(lv_obj_t *row)
{
    char t[64] = "";
    char all[112];
    for (int i = 0; i < KINDS; i++) {
        if (s_want & KIND[i].want) {
            const size_t n = strlen(t);
            snprintf(t + n, sizeof t - n, "%s%s", n ? ", " : "", KIND[i].name);
        }
    }
    const bool every = s_want == can();
    const char *what = every ? T(T_SEEKS_ALL) : t;
    snprintf(all, sizeof all, T(T_SEEKS), s_want ? what : "—");
    const size_t len = strlen(all);
    snprintf(all + len, sizeof all - len, " " LV_SYMBOL_DOWN);
    lv_obj_t *c = chip(row, all, A_WANT, 0, !every);
    if (s.job == CL_SCAN) {
        os_chip_disable(c);
    }
}

/* The search's progress in the middle of the list, until there is a first cell. */
static void build_seeking(lv_obj_t *list)
{
    lv_obj_set_height(list, lv_pct(100));
    lv_obj_set_flex_flow(list, s_wide ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(list, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(list, 32, LV_PART_MAIN);
    lv_obj_set_style_pad_column(list, 48, LV_PART_MAIN);
    s_ring = os_loading(list, OS_LOADING_LARGE, C_ACCENT);
    os_loading_set(s_ring, percent());
    lv_obj_t *words = flex(list, LV_FLEX_FLOW_COLUMN, 8);
    lv_obj_set_width(words, s_wide ? LV_SIZE_CONTENT : lv_pct(100));
    const lv_flex_align_t side = s_wide ? LV_FLEX_ALIGN_START : LV_FLEX_ALIGN_CENTER;
    lv_obj_set_flex_align(words, LV_FLEX_ALIGN_START, side, side);
    text(words, T(T_SEEKING), &aether_font_32, OS_C_TEXT);
    char t[48];
    snprintf(t, sizeof t, T(T_ABOUT_MIN), minutes(s_want));
    text(words, t, &aether_font_20, OS_C_DIM);
}

/* By operator, in the order they were found; those not read yet last. */
static void list_rows(lv_obj_t *list)
{
    bool done[CL_CELLS_MAX] = {false};
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < s.count; i++) {
            const cl_info_t *a = &s.cells[i].info;
            if (done[i] || (a->plmn_count > 0) != (pass == 0)) {
                continue;
            }
            bool head = false;
            for (int j = i; j < s.count; j++) {
                const cl_info_t *b = &s.cells[j].info;
                if (done[j] || (b->plmn_count > 0) != (pass == 0) ||
                    (pass == 0 && (a->plmn[0].mcc != b->plmn[0].mcc || a->plmn[0].mnc != b->plmn[0].mnc))) {
                    continue;
                }
                done[j] = true;
                if (!listed(&s.cells[j])) {
                    continue;
                }
                if (!head) {
                    char name[40];
                    fmt_operator(&s.cells[i], 0, name, sizeof name);
                    lv_obj_t *l = text(list, name, &aether_font_26, OS_C_TEXT);
                    lv_obj_set_style_pad_top(l, 8, LV_PART_MAIN);
                    head = true;
                }
                cell_row(list, j);
            }
        }
    }
}

static void build_list(lv_obj_t *list)
{
    if (seeking()) {
        build_seeking(list);
        return;
    }
    if (asking()) {
        build_want(list);
        return;
    }
    if (!s.count) {
        os_empty(list, T(s.scanned ? T_NONE_FOUND : T_EMPTY), T(T_EMPTY_SUB));
        return;
    }
    if (s_filter && !listed_count()) {
        if (s_filter > 3 || s_filter == CL_IOT || (s_filter == 2 && s.has_2g && s.job == CL_SCAN)) {
            /* ui-ok(empty): the title says why, and the filter is above it */
            os_empty(list, T(T_NONE_YET), NULL);
            return;
        }
        wrap_text(list, T(T_OLD_TECH), &aether_font_20, OS_C_DIM);
        if (!announced(list, s_filter)) {
            /* ui-ok(empty): the title says why, and the filter is above it */
            os_empty(list, T(T_NONE_HERE), NULL);
        }
        return;
    }
    list_rows(list);
}

/* -------------------------------------------------------------- one cell's */

static bool has_graph(void)
{
    return s.cell == s_cell && s.history_count > 1;
}
static void graph_points(void)
{
    /* The last minute, a level a second; at least 12 dB tall. */
    float lo = 99;
    float hi = -99;
    int n = 0;
    for (int i = 0; i < s.history_count; i++) {
        const float v = s.history[i];
        if (v > CL_LEVEL_NONE) {
            lo = v < lo ? v : lo;
            hi = v > hi ? v : hi;
        }
    }
    const float mid = (hi + lo) / 2;
    const float half = hi - lo > 12 ? (hi - lo) / 2 : 6;
    for (int i = 0; i < s.history_count; i++) {
        const float v = s.history[i] > CL_LEVEL_NONE ? s.history[i] : mid - half;
        const int x =
            (CL_HISTORY - s.history_count + i) * (s_graph_w - 4) / (CL_HISTORY - 1) + 2; /* whole pixels */
        s_points[n].x = (lv_value_precise_t)x;
        s_points[n++].y = (lv_value_precise_t)(s_graph_h - 4 -
                                               (int)((v - mid + half) / (2 * half) * (float)(s_graph_h - 8)));
    }
    if (n < 2) {
        s_points[0].x = s_points[1].x = 0;
        s_points[0].y = s_points[1].y = (lv_value_precise_t)(s_graph_h - 4);
        n = 2;
    }
    lv_line_set_points(s_graph, s_points, (uint32_t)n);
}
static void level_text(char *out, size_t cap)
{
    const cl_cell_t *c = &s.cells[s_cell];
    if (s.job == CL_WATCH && s.history_count && s.history[s.history_count - 1] <= CL_LEVEL_NONE) {
        snprintf(out, cap, "%s", T(T_NO_SIGNAL));
    } else {
        os_fmt_unit(out, cap, c->level, 0, "dB");
    }
}

static void neighbours_line(const cl_cell_t *c, lv_obj_t *parent)
{
    char line[96] = "";
    for (int tech = 5; tech >= CL_IOT; tech--) {
        int n = 0;
        for (int i = 0; i < c->info.nb_count; i++) {
            const cl_nb_t *x = &c->info.nb[i];
            if (x->tech == tech && !x->same) {
                n += tech == 2 ? x->channels : 1;
            }
        }
        if (n) {
            char a[32];
            char b[40];
            if (tech == 2) {
                snprintf(a, sizeof a, T(n == 1 ? T_CHANNELS_ONE : T_CHANNELS), n);
            } else {
                snprintf(a, sizeof a, T(n == 1 ? T_FREQS_ONE : T_FREQS), n);
            }
            snprintf(b, sizeof b, "%s: %s", tech_name(tech), a);
            pair(parent, line[0] ? "" : T(T_NEIGHBOURS), b, tech_colour(tech));
            line[0] = 1;
        }
    }
}

/* Its level now and, once there is some, its history. */
static void cell_signal(const cl_cell_t *c, lv_obj_t *cols, lv_obj_t *left)
{
    char v[96];
    lv_obj_t *head = flex(left, LV_FLEX_FLOW_ROW, 16);
    lv_obj_set_flex_align(head, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    text(head, T(T_SIGNAL), &aether_font_20, OS_C_DIM);
    level_text(v, sizeof v);
    s_level = text(head, v, &aether_font_26, OS_C_TEXT);
    lv_obj_update_layout(cols);
    s_graph_w = lv_obj_get_width(left) - 48;
    s_graph_h = 140;
    if (has_graph() && s_graph_w > 32) {
        lv_obj_t *frame = box(left, OS_C_WELL, 8);
        lv_obj_set_size(frame, s_graph_w, s_graph_h);
        s_graph = lv_line_create(frame);
        lv_obj_set_style_line_width(s_graph, 4, LV_PART_MAIN);
        lv_obj_set_style_line_color(s_graph, lv_color_hex(tech_colour(cl_tech(c))), LV_PART_MAIN);
        graph_points();
    }
    wrap_text(left, T(T_SIGNAL_SUB), &aether_font_20, OS_C_DIM);
}

/* A 2G cell's: its beacon, and the channels it uses, which are not together. */
static void cell_place_2g(const cl_cell_t *c, lv_obj_t *right)
{
    char v[256];
    char a[24];
    os_fmt_num(a, sizeof a, c->khz / 1000.0, 0, 2);
    snprintf(v, sizeof v, "%s MHz", a);
    pair(right, T(T_FREQ), v, OS_C_TEXT);
    snprintf(v, sizeof v, "%u MHz", CL_BAND[CL_BAND_2G].name);
    pair(right, T(T_BAND), v, OS_C_TEXT);
    snprintf(v, sizeof v, "%d", cl_arfcn_900(c->khz));
    pair(right, T(T_CHANNEL), v, OS_C_TEXT);
    if (c->own_count) {
        snprintf(v, sizeof v, T(c->own_count == 1 ? T_WIDTH_ONE : T_WIDTH_2G), c->own_count * CL_G_KHZ,
            c->own_count);
        pair(right, T(T_WIDTH), v, OS_C_TEXT);
        v[0] = '\0';
        for (int i = 0; i < c->own_count; i++) {
            const size_t n = strlen(v);
            snprintf(v + n, sizeof v - n, "%s%u", n ? ", " : "", c->own[i]);
        }
        pair(right, T(T_USES), v, OS_C_TEXT);
    }
}

/* The beacons it announces; those received here, first, open their cell. */
#define NEAR_SHOWN 9
static int heard_on(uint32_t khz)
{
    for (int i = 0; i < s.count; i++) {
        if (s.cells[i].gsm && s.cells[i].khz == khz) {
            return i;
        }
    }
    return -1;
}
static void cell_near(const cl_cell_t *c, lv_obj_t *list)
{
    char t[64];
    const uint32_t own = c->khz;
    int total = 0;
    int shown = 0;
    for (int i = 0; i < c->near_count; i++) {
        total += cl_arfcn_khz(c->near[i]) != own;
    }
    if (!total) {
        return;
    }
    lv_obj_t *k = card(list);
    snprintf(t, sizeof t, T(total == 1 ? T_NEAR_ONE : T_NEAR), total);
    wrap_text(k, t, &aether_font_20, OS_C_DIM);
    lv_obj_t *r = os_chips(k);
    for (int here = 1; here >= 0; here--) {
        for (int i = 0; i < c->near_count; i++) {
            const uint32_t khz = cl_arfcn_khz(c->near[i]);
            const int cell = heard_on(khz);
            if (khz == own || (cell >= 0) != here || (!here && !s_more && shown >= NEAR_SHOWN)) {
                continue;
            }
            if (here) {
                snprintf(t, sizeof t, T(T_HERE_N), c->near[i]);
                lv_obj_t *o = chip(r, t, A_CELL, cell, false);
                lv_obj_set_style_bg_color(o, lv_color_hex(tech_colour(2)), LV_PART_MAIN);
                lv_obj_set_style_text_color(lv_obj_get_child(o, 0), lv_color_hex(OS_C_DARK), LV_PART_MAIN);
            } else {
                lv_obj_t *o = box(r, OS_C_CARD, OS_CHIP_H / 2);
                lv_obj_set_size(o, LV_SIZE_CONTENT, OS_CHIP_H);
                lv_obj_set_style_border_width(o, 2, LV_PART_MAIN);
                lv_obj_set_style_border_color(o, lv_color_hex(OS_C_OFF), LV_PART_MAIN);
                lv_obj_set_style_pad_hor(o, 20, LV_PART_MAIN);
                snprintf(t, sizeof t, "%u", c->near[i]);
                lv_obj_center(text(o, t, &aether_font_26, OS_C_DIM));
            }
            shown++;
        }
    }
    if (shown < total) {
        snprintf(t, sizeof t, T(T_MORE), total - shown);
        chip(r, t, A_MORE, 0, false);
    }
}

/* An NB-IoT cell's: things answer it on another frequency. */
static void cell_place_iot(const cl_cell_t *c, lv_obj_t *right)
{
    char v[96];
    char a[24];
    os_fmt_num(a, sizeof a, c->khz / 1000.0, 0, 2);
    snprintf(v, sizeof v, "%s MHz", a);
    pair(right, T(T_FREQ), v, OS_C_TEXT);
    if (c->info.up_khz) {
        os_fmt_num(a, sizeof a, c->info.up_khz / 1000.0, 0, 2);
        snprintf(v, sizeof v, "%s MHz", a);
        pair(right, T(T_UPLINK), v, OS_C_TEXT);
    }
    if (c->info.band) {
        snprintf(v, sizeof v, "%u", c->info.band);
        pair(right, T(T_BAND), v, OS_C_TEXT);
    }
    pair(right, T(T_WIDTH), "180 kHz", OS_C_TEXT);
    snprintf(v, sizeof v, "%s", T(place_text(c)));
    v[0] = (char)(v[0] >= 'a' && v[0] <= 'z' ? v[0] - 'a' + 'A' : v[0]); /* it is written to follow a dot */
    pair(right, T(T_PLACE), v, OS_C_TEXT);
}

/* Its carrier: where it is and how wide. */
static void cell_place(const cl_cell_t *c, lv_obj_t *right)
{
    char v[96];
    char a[24];
    char b[24];
    uint32_t centre;
    uint32_t width;
    if (c->gsm) {
        cell_place_2g(c, right);
        return;
    }
    if (c->iot) {
        cell_place_iot(c, right);
        return;
    }
    const bool span = cl_cell_span(c, &centre, &width);
    os_fmt_num(a, sizeof a, (span ? centre : c->khz) / 1000.0, 0, 2);
    snprintf(v, sizeof v, "%s MHz", a);
    pair(right, T(T_FREQ), v, OS_C_TEXT);
    if (band_of(c)) {
        snprintf(v, sizeof v, c->nr ? "n%d" : "%d", band_of(c));
        pair(right, T(T_BAND), v, OS_C_TEXT);
    }
    if (span) {
        os_fmt_num(a, sizeof a, width / 1000.0, 0, 2);
        snprintf(v, sizeof v, "%s MHz", a);
        pair(right, T(T_WIDTH), v, OS_C_TEXT);
        os_fmt_num(a, sizeof a, (centre - width / 2.0) / 1000.0, 0, 2);
        os_fmt_num(b, sizeof b, (centre + width / 2.0) / 1000.0, 0, 2);
        snprintf(v, sizeof v, "%s–%s", a, b);
        pair(right, T(T_RANGE), v, OS_C_TEXT);
    }
}

/* Whose it is: networks, area and number. */
static void cell_identity(const cl_cell_t *c, lv_obj_t *right)
{
    const cl_info_t *o = &c->info;
    char v[96];
    char a[24];
    for (int i = 0; i < o->plmn_count; i++) {
        char name[32];
        cl_network(o->plmn[i].mcc, o->plmn[i].mnc, o->plmn[i].mnc_digits, a, sizeof a);
        fmt_operator(c, i, name, sizeof name);
        snprintf(v, sizeof v, strcmp(a, name) ? "%s (%s)" : "%s", a, name);
        pair(right, i ? "" : T(T_NETWORK), v, OS_C_TEXT);
    }
    if (o->has_tac) {
        snprintf(v, sizeof v, "%lu", (unsigned long)o->tac);
        pair(right, T(c->gsm ? T_AREA_2G : T_AREA), v, OS_C_TEXT);
    }
    if (o->sib1) {
        if (c->nr || c->gsm) {
            snprintf(v, sizeof v, "%llu", (unsigned long long)o->cell_id);
        } else {
            /* The base station and its sector. */
            snprintf(
                v, sizeof v, "%lu-%lu", (unsigned long)(o->cell_id >> 8), (unsigned long)(o->cell_id & 255));
        }
        pair(right, T(T_CELL), v, OS_C_TEXT);
    }
}
static void build_cell(lv_obj_t *list)
{
    const cl_cell_t *c = &s.cells[s_cell];
    const cl_info_t *o = &c->info;
    char v[96];
    const bool reading = s.job == CL_READ && s.cell == s_cell;
    if ((s.job == CL_SCAN || (s.job == CL_READ && s.all)) && !c->complete) {
        wrap_text(list, T(T_WAITING), &aether_font_20, OS_C_DIM);
    }
    if (c->weak && !reading) {
        lv_obj_t *w = card(list);
        text(w, T(T_TOO_WEAK), &aether_font_26, OS_C_WARN);
        wrap_text(w, T(T_TOO_WEAK_SUB), &aether_font_20, OS_C_DIM);
    } else if (c->unread) {
        wrap_text(card(list), T(T_UNREADABLE), &aether_font_20, OS_C_DIM);
    }
    lv_obj_t *cols = flex(list, s_wide ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN, OS_TOUCH_GAP);
    lv_obj_t *left = card(cols);
    lv_obj_t *right = card(cols);
    if (s_wide) {
        lv_obj_set_flex_grow(left, 2);
        lv_obj_set_flex_grow(right, 3);
        lv_obj_set_width(left, 0);
        lv_obj_set_width(right, 0);
    }

    cell_signal(c, cols, left);

    cell_place(c, right);
    cell_identity(c, right);
    snprintf(v, sizeof v, "%u", c->pci);
    pair(right, T(c->gsm ? T_BSIC : T_PCI), v, OS_C_TEXT);
    if (o->sib1 && c->nr) {
        pair(right, T(T_MODE), T(T_SA), OS_C_TEXT);
    }
    if (cl_tech(c) == 4 && o->sibs & 1u << 2) {
        pair(right, T(T_FIVE_G), T(o->plmn[0].five_g ? T_YES : T_NO), OS_C_TEXT);
    }
    if (o->sib1 && !c->nr) {
        pair(right, T(T_ACCESS), T(o->barred ? T_BARRED : T_OPEN), o->barred ? OS_C_WARN : OS_C_TEXT);
    }
    if (o->has_power) {
        snprintf(v, sizeof v, "%d dBm", o->ref_power);
        pair(right, T(T_POWER), v, OS_C_TEXT);
    }
    if (!c->nr && c->ports) {
        snprintf(v, sizeof v, "%u", c->ports);
        pair(right, T(T_ANTENNAS), v, OS_C_TEXT);
    }
    if (o->levels) {
        snprintf(v, sizeof v, "%u", o->levels);
        pair(right, T(T_LEVELS), v, OS_C_TEXT);
    }
    if (c->gsm) {
        cell_near(c, list);
    } else {
        neighbours_line(c, right);
    }
}

/* --------------------------------------------------------------------- map */

#define NODES_MAX 12

/* The cell received here on a neighbour's frequency, or -1. */
static int received(const cl_nb_t *x)
{
    for (int i = 0; i < s.count; i++) {
        const cl_cell_t *c = &s.cells[i];
        if (x->tech != cl_tech(c)) {
            continue;
        }
        if (c->gsm && c->khz >= x->khz && c->khz <= x->khz_top) {
            return i;
        }
        const uint32_t d = c->khz > x->khz ? c->khz - x->khz : x->khz - c->khz;
        if (d < (c->iot ? 50 : 101)) { /* NB-IoT carriers can be 100 kHz apart */
            return i;
        }
    }
    return -1;
}
/* The cell's neighbours in the order they go round: by generation, and those
 * received here before the others. */
static int map_nodes(const cl_cell_t *c, uint8_t *order)
{
    int n = 0;
    for (int tech = 5; tech >= CL_IOT; tech--) {
        for (int here = 1; here >= 0; here--) {
            for (int i = 0; i < c->info.nb_count && n < NODES_MAX; i++) {
                const cl_nb_t *x = &c->info.nb[i];
                if (x->tech == tech && (x->same || received(x) >= 0) == here) {
                    order[n++] = (uint8_t)i;
                }
            }
        }
    }
    return n;
}
static void node_text(const cl_cell_t *c, const cl_nb_t *x, char *out, size_t cap)
{
    char a[24];
    char b[24];
    if (x->same) {
        char list[64] = "";
        for (int i = 0; i < x->pci_count; i++) {
            const size_t n = strlen(list);
            snprintf(list + n, sizeof list - n, "%s%u", n ? ", " : "", x->pci[i]);
        }
        snprintf(out, cap, T(T_SAME_FREQ), x->pci_count, list);
        return;
    }
    os_fmt_num(a, sizeof a, x->khz / 1000.0, 0, 2);
    if (x->khz != x->khz_top) {
        os_fmt_num(b, sizeof b, x->khz_top / 1000.0, 0, 2);
        snprintf(out, cap, "%s · %s–%s MHz", tech_name(x->tech), a, b);
    } else {
        snprintf(out, cap, "%s · %s MHz", tech_name(x->tech), a);
    }
    if (c->gsm && cl_arfcn_900(x->khz) >= 0) {
        snprintf(b, sizeof b, T(T_CHANNEL_N), cl_arfcn_900(x->khz));
        add(out, cap, b);
    } else if (x->tech == 2) {
        snprintf(b, sizeof b, T(x->channels == 1 ? T_CHANNELS_ONE : T_CHANNELS), x->channels);
        add(out, cap, b);
    } else if (x->band) {
        snprintf(b, sizeof b, "%s %s%u", T(T_BAND), x->tech == 5 ? "n" : "", x->band);
        add(out, cap, b);
    }
    const int r = received(x);
    if (r >= 0) {
        char name[32];
        fmt_operator(&s.cells[r], 0, name, sizeof name);
        if (s.cells[r].info.plmn_count) {
            add(out, cap, name);
        }
    }
    add(out, cap, T(r >= 0 ? T_RECEIVED : T_ANNOUNCED));
}

#define ROUND 180 /* steps the ellipse is measured in */

static void build_map(lv_obj_t *page, int w)
{
    const cl_cell_t *c = &s.cells[s_cell];
    static lv_point_precise_t ray[NODES_MAX][2];
    uint8_t order[NODES_MAX];
    const int n = map_nodes(c, order);
    char t[192];
    char a[24];
    if (!n) {
        wrap_text(card(page), T(T_MAP_EMPTY), &aether_font_26, OS_C_TEXT);
        return;
    }
    lv_obj_t *row = flex(page, s_wide ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN, OS_TOUCH_GAP);
    lv_obj_set_flex_grow(row, 1);
    lv_obj_t *area = box(row, OS_C_BG, 0);
    lv_obj_t *side = flex(row, LV_FLEX_FLOW_COLUMN, OS_TOUCH_GAP);
    lv_obj_update_layout(page);
    int h = lv_obj_get_height(row);
    if (s_wide) {
        lv_obj_set_width(side, 0);
        lv_obj_set_flex_grow(side, 1);
        w = w * 3 / 5;
    } else {
        h = h - 220 < w + 160 ? h - 220 : w + 160;
    }
    lv_obj_set_size(area, w, h);
    lv_obj_set_style_bg_opa(area, LV_OPA_TRANSP, LV_PART_MAIN);
    /* Round an ellipse as large as fits, the same way along it apart. */
    const int size = 88;
    const int cx = w / 2;
    const int cy = h / 2;
    const int rx = (w - size) / 2 - 2;
    const int ry = (h - size) / 2 - 2;
    int px[NODES_MAX];
    int py[NODES_MAX];
    float at[ROUND + 1];
    at[0] = 0;
    for (int i = 0; i < ROUND; i++) {
        const float ang = 6.2831853f * ((float)i + 0.5f) / ROUND;
        at[i + 1] = at[i] + sqrtf((float)(rx * rx) * cosf(ang) * cosf(ang) +
                                  (float)(ry * ry) * sinf(ang) * sinf(ang));
    }
    for (int i = 0, k = 0; i < n; i++) {
        while (k < ROUND && at[k + 1] <= at[ROUND] * (float)i / (float)n) {
            k++;
        }
        const float ang = 6.2831853f * (float)k / ROUND;
        px[i] = cx + (int)((float)rx * sinf(ang));
        py[i] = cy - (int)((float)ry * cosf(ang));
        ray[i][0].x = (lv_value_precise_t)cx;
        ray[i][0].y = (lv_value_precise_t)cy;
        ray[i][1].x = (lv_value_precise_t)px[i];
        ray[i][1].y = (lv_value_precise_t)py[i];
        lv_obj_t *l = lv_line_create(area);
        lv_obj_set_style_line_width(l, 2, LV_PART_MAIN);
        lv_obj_set_style_line_color(l, lv_color_hex(OS_C_OFF), LV_PART_MAIN);
        lv_line_set_points(l, ray[i], 2);
    }
    for (int i = 0; i < n; i++) {
        const cl_nb_t *x = &c->info.nb[order[i]];
        const bool here = x->same || received(x) >= 0;
        const uint32_t colour = tech_colour(x->tech);
        lv_obj_t *b = press(area, here ? colour : OS_C_CARD, size / 2, A_PICK, i);
        lv_obj_set_size(b, size, size);
        lv_obj_set_pos(b, px[i] - size / 2, py[i] - size / 2);
        lv_obj_set_style_pad_all(b, 0, LV_PART_MAIN);
        lv_obj_set_style_border_width(b, s_pick == i ? 6 : 3, LV_PART_MAIN);
        lv_obj_set_style_border_color(b, lv_color_hex(s_pick == i ? OS_C_TEXT : colour), LV_PART_MAIN);
        lv_obj_set_flex_flow(b, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(b, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(b, 0, LV_PART_MAIN);
        text(b, tech_name(x->tech), &aether_font_26, here ? OS_C_DARK : colour);
        if (x->same) {
            snprintf(a, sizeof a, "×%u", x->pci_count);
        } else if (cl_by_lora(c)) {
            os_fmt_num(a, sizeof a, x->khz / 1000.0, 0, 2);
        } else if (x->tech == 2) {
            snprintf(a, sizeof a, "%u", x->band);
        } else {
            snprintf(a, sizeof a, "%s%u", x->tech == 5 ? "n" : "B", x->band);
        }
        text(b, a, &aether_font_20, here ? OS_C_DARK : OS_C_TEXT);
    }
    lv_obj_t *me = box(area, tech_colour(cl_tech(c)), 20);
    os_fmt_num(a, sizeof a, c->khz / 1000.0, 0, 2);
    lv_obj_set_size(me, 176, 100);
    lv_obj_set_pos(me, cx - 88, cy - 50);
    lv_obj_set_flex_flow(me, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(me, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    fmt_operator(c, 0, t, 32);
    lv_obj_t *l = text(me, t, &aether_font_26, OS_C_DARK);
    lv_obj_set_width(l, 164);
    os_label_scroll(l);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    text(me, a, &aether_font_20, OS_C_DARK);

    if (s_pick >= 0 && s_pick < n) {
        node_text(c, &c->info.nb[order[s_pick]], t, sizeof t);
        wrap_text(card(side), t, &aether_font_26, OS_C_TEXT);
    }
    wrap_text(side, T(T_MAP_SUB), &aether_font_20, OS_C_DIM);
}

/* ---------------------------------------------------------------- spectrum */

static void spectrum_info(lv_obj_t *row, bool any)
{
    char t[160];
    char a[24];
    char b[24];
    if (s_pick < 0 || s_pick >= s.count) {
        lv_obj_t *l = text(row, T(any ? T_SPEC_SUB : T_SPEC_NONE), &aether_font_20, OS_C_DIM);
        lv_obj_set_flex_grow(l, 1);
        lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
        return;
    }
    const cl_cell_t *c = &s.cells[s_pick];
    uint32_t centre;
    uint32_t width;
    tag(row, cl_tech(c), true);
    lv_obj_t *mid = flex(row, LV_FLEX_FLOW_COLUMN, 4);
    lv_obj_set_width(mid, 0);
    lv_obj_set_flex_grow(mid, 1);
    fmt_operator(c, 0, t, sizeof t);
    text(mid, t, &aether_font_26, OS_C_TEXT);
    if (!cl_by_lora(c) && cl_cell_span(c, &centre, &width)) {
        os_fmt_num(a, sizeof a, (centre - width / 2.0) / 1000.0, 0, 2);
        os_fmt_num(b, sizeof b, (centre + width / 2.0) / 1000.0, 0, 2);
        snprintf(t, sizeof t, "%s–%s MHz", a, b);
    } else {
        os_fmt_num(a, sizeof a, c->khz / 1000.0, 0, 2);
        snprintf(t, sizeof t, "%s MHz", a);
    }
    text(mid, t, &aether_font_20, OS_C_DIM);
    lv_obj_t *open = chip(row, T(T_OPEN_CELL), A_CELL, s_pick, false);
    lv_obj_set_style_min_height(open, OS_TOUCH_FLOOR, LV_PART_MAIN);
}
static void footer(lv_obj_t *page);

/* The band's cells and trace, in a frame already laid out; true if any cell. */
static bool draw_spectrum(lv_obj_t *frame, int w, int tall)
{
    const cl_band_t *band = &CL_BAND[s_band];
    const int span = (int)(band->hi_khz - band->lo_khz);
    const int n = span / cl_band_step(s_band);
    const int base = tall - 48;
    char t[16];
    float lo = 999;
    float hi = -999;
    for (int i = 0; i < n; i++) {
        lo = s.spec[s_band][i] < lo ? s.spec[s_band][i] : lo;
        hi = s.spec[s_band][i] > hi ? s.spec[s_band][i] : hi;
    }
    hi = hi < lo + 15 ? lo + 15 : hi;
    int shown = 0;
    for (int i = 0; i < s.count; i++) {
        const cl_cell_t *c = &s.cells[i];
        uint32_t centre;
        uint32_t width;
        if (!cl_cell_span(c, &centre, &width)) {
            /* The least each can be: the signals it was found by. */
            centre = c->khz;
            width = c->nr ? 3600 : 1400;
        }
        if (centre < band->lo_khz || centre > band->hi_khz) {
            continue;
        }
        int from = ((int)(centre - width / 2) - (int)band->lo_khz) * w / span;
        int to = ((int)(centre + width / 2) - (int)band->lo_khz) * w / span;
        from = from < 0 ? 0 : from;
        to = to > w ? w : to;
        lv_obj_t *k = press(frame, tech_colour(cl_tech(c)), 6, A_PICK, i);
        lv_obj_set_style_bg_opa(k, s_pick == i ? LV_OPA_60 : LV_OPA_30, LV_PART_MAIN);
        const int broad = to - from < 8 ? 8 : to - from;
        lv_obj_set_pos(k, (from + to - broad) / 2, 16);
        lv_obj_set_size(k, broad, base - 16);
        lv_obj_set_style_pad_all(k, 0, LV_PART_MAIN);
        lv_obj_set_ext_click_area(k, 12);
        shown++;
    }
    if (s_band == CL_BAND_2G && s_pick >= 0 && s_pick < s.count) {
        /* Its other channels: apart, each a line of its own. */
        const cl_cell_t *c = &s.cells[s_pick];
        for (int i = 0; i < c->own_count; i++) {
            const uint32_t khz = cl_arfcn_khz(c->own[i]);
            if (khz >= band->lo_khz && khz <= band->hi_khz && khz != c->khz) {
                lv_obj_t *k = box(frame, tech_colour(2), 2);
                lv_obj_set_pos(k, (int)(khz - band->lo_khz) * w / span - 2, 16);
                lv_obj_set_size(k, 4, base - 16);
            }
        }
    }
    for (int i = 0; i < n; i++) {
        /* The LR2021's point is a channel's middle, not a stretch's start.
         * NOLINTNEXTLINE(clang-analyzer-core.DivideZero): the narrowest band has 120 points */
        const int x = s_band >= CL_BAND_2G ? i * w / n : i * (w - 4) / (n - 1) + 2; /* whole pixels */
        s_points[i].x = (lv_value_precise_t)x;
        s_points[i].y =
            (lv_value_precise_t)(base - 4 - (int)((s.spec[s_band][i] - lo) / (hi - lo) * (float)(base - 40)));
    }
    lv_obj_t *l = lv_line_create(frame);
    lv_obj_set_style_line_width(l, 3, LV_PART_MAIN);
    lv_obj_set_style_line_color(l, lv_color_hex(OS_C_TEXT), LV_PART_MAIN);
    lv_line_set_points(l, s_points, (uint32_t)n);
    const int step = span > 60000 ? 20000 : 10000;
    for (int khz = ((int)band->lo_khz + step - 1) / step * step; khz <= (int)band->hi_khz; khz += step) {
        snprintf(t, sizeof t, "%d", khz / 1000);
        lv_obj_t *m = text(frame, t, &aether_font_20, OS_C_DIM);
        const int x = (khz - (int)band->lo_khz) * w / span - 32;
        lv_obj_set_width(m, 64);
        lv_obj_set_style_text_align(m, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
        lv_obj_set_pos(m, LV_CLAMP(0, x, w - 64), tall - 36);
    }
    return shown > 0;
}

static void build_spectrum(lv_obj_t *page, int w)
{
    lv_obj_t *frame = s.spec_ok[s_band] ? box(page, OS_C_CARD, 12) : card(page);
    if (!s.spec_ok[s_band]) {
        wrap_text(frame, T(T_NOT_MEASURED), &aether_font_26, OS_C_TEXT);
    } else if (s_wide) {
        lv_obj_set_width(frame, w);
        lv_obj_set_flex_grow(frame, 1);
    } else {
        lv_obj_set_size(frame, w, 520);
    }
    lv_obj_t *info = NULL;
    if (s.spec_ok[s_band]) {
        info = flex(page, LV_FLEX_FLOW_ROW, OS_TOUCH_GAP);
        lv_obj_set_flex_align(info, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_min_height(info, OS_ROW_MIN, LV_PART_MAIN);
    }
    if (!s_wide || !info) {
        lv_obj_t *gap = box(page, OS_C_BG, 0);
        lv_obj_set_style_bg_opa(gap, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_flex_grow(gap, 1);
        footer(page);
    }
    if (!info) {
        return;
    }
    lv_obj_update_layout(page);
    spectrum_info(info, draw_spectrum(frame, w, lv_obj_get_height(frame)));
    if (s_wide) {
        /* The button beside it: the height is the trace's. */
        lv_obj_t *side = box(info, OS_C_BG, 0);
        lv_obj_set_size(side, 300, OS_ROW_MIN);
        footer(side);
    }
}

/* ------------------------------------------------------------------ render */

/* Everything a screen's layout depends on: when it changes, it is rebuilt. */
static uint32_t signature(void)
{
    uint32_t h = 2166136261u;
#define MIX(v) h = (h ^ (uint32_t)(v)) * 16777619u
    MIX(s.job);
    MIX(s.err);
    MIX(s.count);
    MIX(s.scanned);
    MIX(s_view == V_CELL && s.job == CL_READ && s.cell == s_cell);
    MIX(s_view == V_CELL && has_graph());
    for (int i = 0; i < s.count; i++) {
        const cl_cell_t *c = &s.cells[i];
        MIX(c->khz);
        MIX(c->nrb);
        MIX(c->weak | c->unread << 1 | c->complete << 2 | c->info.sib1 << 3);
        MIX(c->info.sibs);
        MIX(c->info.nb_count);
        MIX(c->own_count << 8 | c->near_count);
        MIX(c->info.up_khz);
        MIX(c->old);
    }
    for (int i = 0; i < CL_BANDS; i++) {
        MIX(s.spec_ok[i]);
    }
    return h;
#undef MIX
}

static bool busy(void)
{
    return s.job == CL_SCAN || s.job == CL_SPECTRUM || (s.job == CL_READ && s.all);
}
static void footer(lv_obj_t *page)
{
    if (asking() && !wifi_stops()) {
        want_foot(page);
        return;
    }
    lv_obj_t *r = buttons(page);
    switch (s_view) {
    case V_LIST:
        if (busy()) {
            button(r, T(T_STOP), A_STOP, 0, false);
        } else if (wifi_stops()) {
            button(r, T(T_WIFI_TURN_OFF), A_WIFI, 0, true);
        } else {
            button(r, T(T_SEARCH), A_SCAN, 0, true);
        }
        if (s.count) {
            if (!busy() && !wifi_stops()) {
                button(r, T(T_READ_ALL), A_ALL, 0, false);
            }
            button(r, T(T_SPECTRUM), A_SPECTRUM, 0, false);
        }
        break;
    case V_CELL:
        if (s.err == CL_WIFI_ON && !cl_by_lora(&s.cells[s_cell])) {
            button(r, T(T_WIFI_TURN_OFF), A_WIFI, 0, true);
        } else if (!busy()) {
            button(r, T(T_AGAIN), A_AGAIN, 0, s.cells[s_cell].weak);
        }
        if (s.cells[s_cell].info.nb_count) {
            button(r, T(T_MAP), A_MAP, 0, !s.cells[s_cell].weak);
        }
        break;
    case V_SPECTRUM:
        if (busy()) {
            button(r, T(T_STOP), A_STOP, 0, false);
        } else if (s.err == CL_WIFI_ON && s_band < CL_BAND_2G) {
            button(r, T(T_WIFI_TURN_OFF), A_WIFI, 0, true);
        } else {
            button(r, T(s.spec_ok[s_band] ? T_MEASURE : T_MEASURE_FIRST), A_MEASURE, 0, !s.spec_ok[s_band]);
        }
        break;
    default:
        break;
    }
}

/* The technologies, each with how many cells: 0 is all of them. */
static const uint8_t GEN[] = {0, CL_IOT, 2, 3, 4, 5};
#define GENS ((int)(sizeof GEN / sizeof GEN[0]))

static void request_render(void);
static void filter_cb(int group, int index, void *user_data)
{
    (void)group;
    (void)user_data;
    s_filter = GEN[index];
    s_fresh = true;
    request_render();
}

static void filter_open(void)
{
    const char *names[GENS] = {T(T_ALL), "IoT", "2G", "3G", "4G", "5G"};
    int counts[GENS] = {s.count};
    os_choice_group_t g = {.names = names, .counts = counts, .count = GENS};
    for (int k = 1; k < GENS; k++) {
        for (int i = 0; i < s.count; i++) {
            counts[k] += cl_tech(&s.cells[i]) == GEN[k];
        }
        g.chosen = s_filter == GEN[k] ? k : g.chosen;
    }
    os_choice_open(OS_CHOICE_FILTER, &g, 1, C_ACCENT, NULL, filter_cb, NULL);
}

static void head(lv_obj_t *page)
{
    char t[64];
    if (s_view == V_LIST || s_view == V_SPECTRUM) {
        const bool list = s_view == V_LIST;
        lv_obj_t *r = os_chips(page);
        lv_obj_set_style_pad_ver(r, 4, LV_PART_MAIN);
        if (list) {
            os_chip_filter(r, s_filter ? tech_name(s_filter) : NULL, C_ACCENT, act_cb, ACT(A_FILTER, 0));
            if (choice()) {
                want_chip(r);
            }
            lv_obj_set_hidden(r, !s.count);
        }
        static const uint8_t BY_MHZ[CL_BANDS] = {CL_BAND_IOT, CL_BAND_2G, 0, 1, 2, 3};
        for (int i = 0; i < CL_BANDS && !list; i++) {
            const int band = BY_MHZ[i];
            if (band >= CL_BAND_2G ? s.has_2g : s.has_4g) {
                snprintf(t, sizeof t, "%u", CL_BAND[band].name);
                chip(r, t, A_BAND, band, s_band == band);
            }
        }
        return;
    }
    const cl_cell_t *c = &s.cells[s_cell];
    lv_obj_t *r = flex(page, LV_FLEX_FLOW_ROW, 16);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    tag(r, cl_tech(c), true);
    fmt_operator(c, 0, t, sizeof t);
    lv_obj_t *l = text(r, t, &aether_font_32, OS_C_TEXT);
    lv_obj_set_flex_grow(l, 1);
    os_label_scroll(l);
}
static void status(lv_obj_t *page)
{
    if (seeking()) {
        return; /* the list says it */
    }
    char t[256];
    status_text(t, sizeof t);
    s_status = wrap_text(page, t, &aether_font_20, s.err != CL_OK ? OS_C_WARN : OS_C_DIM);
    lv_obj_set_hidden(s_status, !t[0]);
}

static void render(void)
{
    s_pending = false;
    if (!s_root) {
        return;
    }
    if ((s_view == V_CELL || s_view == V_MAP) && s_cell >= s.count) {
        s_view = V_LIST;
        s_fresh = true;
    }
    s_signature = signature();
    s_status = s_graph = s_level = s_ring = NULL;
    lv_obj_set_scrollable(s_root, false);
    lv_obj_update_layout(s_root);
    const int w = lv_obj_get_width(s_root);
    const int h = lv_obj_get_height(s_root);
    const bool list = s_view == V_LIST || s_view == V_CELL;
    s_wide = w > h;
    if (s_fresh || !list || !s_scroll || w != s_shown_w) {
        lv_obj_clean(s_root);
        s_head = s_scroll = s_body = s_foot = NULL;
        lv_obj_t *page = flex(s_root, LV_FLEX_FLOW_COLUMN, 12);
        lv_obj_set_height(page, lv_pct(100));
        lv_obj_set_style_pad_hor(page, 32, LV_PART_MAIN);
        lv_obj_set_style_pad_top(page, 8, LV_PART_MAIN);
        lv_obj_set_style_pad_bottom(page, 20, LV_PART_MAIN);
        s_fresh = false;
        s_shown_w = w;
        s_head = flex(page, LV_FLEX_FLOW_COLUMN, 12);
        if (!list) {
            head(s_head);
            status(s_head);
            lv_obj_update_layout(page);
            const int inner = lv_obj_get_width(s_head);
            if (s_view == V_MAP) {
                build_map(page, inner);
            } else {
                build_spectrum(page, inner);
            }
            return;
        }
        s_scroll = flex(page, LV_FLEX_FLOW_COLUMN, 0);
        lv_obj_set_clickable(s_scroll, true);
        lv_obj_set_scrollable(s_scroll, true);
        lv_obj_set_scroll_dir(s_scroll, LV_DIR_VER);
        lv_obj_set_flex_grow(s_scroll, 1);
        s_foot = flex(page, LV_FLEX_FLOW_COLUMN, 0);
    }
    lv_obj_clean(s_head);
    lv_obj_clean(s_foot);
    head(s_head);
    status(s_head);
    lv_obj_t *old = s_body;
    s_body = flex(s_scroll, LV_FLEX_FLOW_COLUMN, OS_TOUCH_GAP);
    if (s_view == V_LIST) {
        build_list(s_body);
    } else {
        build_cell(s_body);
    }
    if (old) {
        lv_obj_delete(old);
    }
    footer(s_foot);
    if (s_sheet) {
        sheet_fill();
    }
}

static void render_async(void *arg)
{
    (void)arg;
    render();
}
static void request_render(void)
{
    if (!s_pending) {
        s_pending = true;
        lv_async_call(render_async, NULL);
    }
}

static void tick_cb(lv_timer_t *t)
{
    (void)t;
    const uint32_t gen = cl_air_gen();
    const bool news = gen != s_gen_seen;
    if (news) {
        s_gen_seen = gen;
        cl_air_copy(&s);
    }
    /* An open cell reads itself, once whatever was running has ended. */
    if (s_view == V_CELL && !s_asked && s.job == CL_IDLE && s_cell < s.count &&
        (s.err == CL_OK || cl_by_lora(&s.cells[s_cell]))) { /* another radio's than what failed */
        s_asked = true;
        cl_air_open(s_cell, false);
        return;
    }
    if (news && signature() != s_signature) {
        request_render();
        return;
    }
    if (!s_pending) {
        os_loading_set(s_ring, percent());
    }
    if (s_status && !s_pending) {
        char l[256];
        status_text(l, sizeof l);
        lv_label_set_text(s_status, l);
        lv_obj_set_hidden(s_status, !l[0]);
        if (s_graph && news && s_view == V_CELL) {
            graph_points();
            level_text(l, sizeof l);
            lv_label_set_text(s_level, l);
        }
    }
}

/* ----------------------------------------------------------------- actions */

static void act_cb(lv_event_t *e)
{
    const uintptr_t c = (uintptr_t)lv_event_get_user_data(e);
    const int v = (int)(c & 0xffffff);
    switch ((action_t)(c >> 24)) {
    case A_FILTER:
        filter_open();
        return;
    case A_WANT:
        s_nag = false;
        sheet_open();
        return;
    case A_TOGGLE:
        s_want ^= (unsigned)v;
        s_nag = false;
        want_save();
        break;
    case A_SCAN:
        if (!s_want) {
            s_nag = true;
            if (s.count && !s_sheet) {
                sheet_open();
            }
            break;
        }
        if (s_sheet) {
            os_modal_close();
        }
        cl_air_scan(s_want);
        break;
    case A_STOP:
        cl_air_idle();
        break;
    case A_ALL:
        cl_air_read_all();
        break;
    case A_SPECTRUM:
        s_view = V_SPECTRUM;
        s_fresh = true;
        s_pick = -1;
        break;
    case A_CELL:
        s_view = V_CELL;
        s_cell = v;
        s_fresh = true;
        s_pick = -1;
        s_asked = s_more = false;
        break;
    case A_WIFI:
        os_rf_wifi_off();
        s_asked = true;
        cl_air_resume();
        break;
    case A_MORE:
        s_more = true;
        s_fresh = true;
        break;
    case A_AGAIN:
        s_asked = true;
        cl_air_open(s_cell, true);
        break;
    case A_MAP:
        s_view = V_MAP;
        s_fresh = true;
        s_pick = -1;
        break;
    case A_PICK:
        s_pick = v;
        break;
    case A_BAND:
        s_band = v;
        s_pick = -1;
        break;
    case A_MEASURE:
        s_pick = -1;
        cl_air_spectrum(s_band);
        break;
    }
    cl_air_copy(&s);
    request_render();
}

/* --------------------------------------------------------------- lifecycle */

static void on_resize(lv_event_t *e)
{
    (void)e;
    request_render();
}
static void on_create(lv_obj_t *root)
{
    s_root = root;
    s_pending = false;
    s_view = V_LIST;
    s_filter = s_cell = s_band = 0;
    s_pick = -1;
    s_asked = s_more = s_nag = false;
    s_fresh = true;
    os_power_wake_lock(); /* a search takes minutes, and so does watching a signal */
    cl_air_start();
    s_gen_seen = cl_air_gen();
    cl_air_copy(&s);
    want_load();
    s_band = s.has_4g ? 0 : CL_BAND_2G;
    for (int i = CL_BANDS - 1; i >= 0; i--) {
        if (s.spec_ok[i] && i != 1) {
            s_band = i;
        }
    }
    render();
    lv_obj_add_event_cb(root, on_resize, LV_EVENT_SIZE_CHANGED, NULL);
    s_tick = lv_timer_create(tick_cb, 250, NULL);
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
    if (s_sheet) {
        os_modal_close();
    }
    cl_air_stop();
    os_power_wake_unlock();
    s_root = s_scroll = NULL;
}
static bool on_back(void)
{
    if (s_sheet) {
        os_modal_close();
        return true;
    }
    if (s_view == V_LIST) {
        return false;
    }
    if (s_view == V_MAP) {
        s_view = V_CELL;
    } else {
        s_view = V_LIST;
        /* A search or a round of readings goes on; one cell's ends with its screen. */
        if (s.job == CL_WATCH || (s.job == CL_READ && !s.all)) {
            cl_air_idle();
        }
    }
    s_pick = -1;
    s_fresh = true;
    request_render();
    return true;
}

/* Its name, icon and colour are in apps/cells/manifest.json. */
static const aether_app_t APP = {
    .api = AETHER_API,
    .on_create = on_create,
    .on_destroy = on_destroy,
    .on_back = on_back,
};
AETHER_APP(APP) // NOLINT(bugprone-casting-through-void): the SDK's entry macro; C has no reinterpret_cast
