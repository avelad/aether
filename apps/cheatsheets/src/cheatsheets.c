/*
 * Cheat sheets: twelve reference sheets for radio, hardware and the field
 * (docs/apps/CHEATSHEETS.md). An external app, built from apps/cheatsheets/
 * and loaded from the microSD (docs/apps/EXTERNAL-APPS.md).
 *
 * cs_logic.c is the arithmetic (resistor colour code, Wi-Fi channel plans,
 * PMR446 frequencies); cs_data.h the tables that need no translation; this
 * file is the screen. Every control tap changes the state and asks for a
 * redraw from an lv_async_call: the widgets that were tapped are deleted by
 * the redraw, which is not allowed from inside their own event.
 *
 * Only the favourites are kept, in /sdcard/appdata/cheatsheets/fav
 * (os_appdata.h).
 */
#include <stdio.h>
#include <string.h>

#include "aether/app.h"
#include "aether_font.h"
#include "aether_icons.h"
#include "cs_logic.h"
#include "lvgl.h"
#include "os_appdata.h"
#include "os_i18n.h"
#include "os_metrics.h"

#include "cheatsheets_i18n_T.inc"

#include "cs_data.h"

static const char *T(int id)
{
    const char *s = T_STR[os_i18n_lang()][id];
    return s ? s : T_STR[OS_LANG_EN][id];
}

#define ARRAY_LEN(a) ((int)(sizeof(a) / sizeof((a)[0])))

#define C_CARD   0x161b22
#define C_BTN    0x26303b
#define C_TEXT   0xe6edf3
#define C_DIM    0x9da7b3
#define C_ACCENT 0xf5c542
#define C_DARK   0x1b1300
#define C_WARN   0xff8a65
#define C_BAD    0xff7c8a

#define FAV_FILE "fav"
#define ROW_H    56
#define BODY_GAP 12 /* between the children of a sheet's scroller */

/* ------------------------------------------------------------------ sheets */

enum {
    SC_NATO, SC_MORSE, SC_Q, SC_ASCII, SC_RES, SC_BFT, SC_PMR, SC_HTTP, SC_ISM, SC_WIFI, SC_HAM, SC_AVI,
    SC_COUNT,
};

enum { CAT_RADIO, CAT_HW, CAT_FIELD };

typedef struct {
    int name;
    uint8_t cat;
    const char *glyph;
    uint32_t colour;
} sheet_t;

static const sheet_t SHEETS[SC_COUNT] = {
    [SC_NATO] = {T_N_NATO, CAT_RADIO, "A", 0xf5c542},
    [SC_MORSE] = {T_N_MORSE, CAT_RADIO, "\xE2\x80\x93\xC2\xB7", 0x7ee69f},
    [SC_Q] = {T_N_Q, CAT_RADIO, "Q", 0x7cc0ff},
    [SC_ASCII] = {T_N_ASCII, CAT_HW, "#", 0xff9d6c},
    [SC_RES] = {T_N_RES, CAT_HW, "\xCE\xA9", 0xd6a3ff},
    [SC_BFT] = {T_N_BFT, CAT_FIELD, "Bf", 0x7ee0f0},
    [SC_PMR] = {T_N_PMR, CAT_RADIO, "CH", 0xffd37c},
    [SC_HTTP] = {T_N_HTTP, CAT_HW, "404", 0xff7c8a},
    [SC_ISM] = {T_N_ISM, CAT_RADIO, "ISM", 0x9ad06b},
    [SC_WIFI] = {T_N_WIFI, CAT_RADIO, "Wi", 0x6cc4ff},
    [SC_HAM] = {T_N_HAM, CAT_RADIO, "73", 0xe0a3ff},
    [SC_AVI] = {T_N_AVI, CAT_RADIO, "121", 0xff8a65},
};

static const int CAT_NAME[3] = {T_RADIO, T_HW, T_FIELD};

static const int Q_ID[][2] = {
    {0, T_Q_QRA}, {1, T_Q_QRG}, {2, T_Q_QRL}, {3, T_Q_QRM}, {4, T_Q_QRN}, {5, T_Q_QRO}, {6, T_Q_QRP},
    {7, T_Q_QRQ}, {8, T_Q_QRS}, {9, T_Q_QRT}, {10, T_Q_QRU}, {11, T_Q_QRV}, {12, T_Q_QRX}, {13, T_Q_QRZ},
    {14, T_Q_QSA}, {15, T_Q_QSB}, {16, T_Q_QSL}, {17, T_Q_QSO}, {18, T_Q_QSY}, {19, T_Q_QTH}, {20, T_Q_QTR},
    {21, T_Q_QNH}, {22, T_Q_QNE}, {23, T_Q_QFE}, {24, T_Q_QDM}, {25, T_Q_QDR}, {26, T_Q_QTE}, {27, T_Q_QFU},
};
static const char *const Q_CODE[] = {
    "QRA", "QRG", "QRL", "QRM", "QRN", "QRO", "QRP", "QRQ", "QRS", "QRT", "QRU", "QRV", "QRX", "QRZ",
    "QSA", "QSB", "QSL", "QSO", "QSY", "QTH", "QTR", "QNH", "QNE", "QFE", "QDM", "QDR", "QTE", "QFU",
};

static const int BFT_T[13] = {
    T_BFT0, T_BFT1, T_BFT2, T_BFT3, T_BFT4, T_BFT5, T_BFT6, T_BFT7, T_BFT8, T_BFT9, T_BFT10, T_BFT11, T_BFT12,
};

static const int COL_T[CS_COLOURS] = {
    T_C_BLACK, T_C_BROWN, T_C_RED, T_C_ORANGE, T_C_YELLOW, T_C_GREEN,
    T_C_BLUE, T_C_VIOLET, T_C_GREY, T_C_WHITE, T_C_GOLD, T_C_SILVER,
};

static const int HTTP_T[5] = {T_HTTP1, T_HTTP2, T_HTTP3, T_HTTP4, T_HTTP5};

static const int MORSE_PRO_T[ARRAY_LEN(MORSE_PRO)] = {
    T_M_VE, T_M_ERR, T_M_K, T_M_AS, T_M_SK, T_M_CT, T_M_AR, T_M_SOS,
};

static int sheet_count(int s)
{
    switch (s) {
    case SC_NATO: return 36;
    case SC_MORSE:
        return ARRAY_LEN(MORSE_LETTERS) + ARRAY_LEN(MORSE_DIGITS) + ARRAY_LEN(MORSE_PUNCT) + ARRAY_LEN(MORSE_PRO);
    case SC_Q: return ARRAY_LEN(Q_CODE);
    case SC_ASCII: return 128;
    case SC_RES: return CS_COLOURS;
    case SC_BFT: return 13;
    case SC_PMR: return 16;
    case SC_HTTP: return ARRAY_LEN(HTTP);
    case SC_ISM: return 4;
    case SC_WIFI: return 3;
    case SC_HAM: return ARRAY_LEN(HAM);
    default: return 10; /* SC_AVI: 5 squawk codes, 3 frequencies, 2 calls */
    }
}

/* ------------------------------------------------------------------- state */

typedef enum {
    A_OPEN, A_BACK, A_FAV, A_FILTER, A_TAB, A_NB, A_BAND, A_COL, A_KEY, A_UNIT, A_TOL,
    A_WBAND, A_WWIDTH, A_WREG, A_ISM, A_HAM, A_PMR,
} action_t;

#define ACT(a, v) ((void *)(uintptr_t)(((uintptr_t)(a) << 16) | ((uintptr_t)(v) & 0xffff)))

typedef enum { TAB_CALC, TAB_INV, TAB_TABLE } res_tab_t;

static lv_obj_t *s_root;
static bool s_pending;
static bool s_wide;
static int s_pw; /* the page's content width in pixels */

static bool s_in_sheet;
static int s_sheet;
static int s_filter; /* 0 all, 1 favourites, 2..4 the categories */
static uint16_t s_fav;

/* Resistors: the bands are shared by the calculator and the reverse tab. */
static int s_tab = TAB_CALC;
static int s_nb = 4;
static int s_nb_seen;
static int8_t s_bands[CS_BANDS_MAX];
static int s_sel;
static char s_inv[12];
static int s_unit = 1; /* 0 ohm, 1 k, 2 M, 3 G */
static int s_tolc = -1;

/* Wi-Fi, ISM, amateur bands and PMR446. */
static int s_wband = CS_B24;
static int s_wwidth = 20;
static int s_weu = 1;
static int s_ism_eu = 1;
static int s_ham_r2;
static int s_pmr_d;

static cs_wifi_ch_t s_wch[CS_WIFI_MAX];

static int s_zebra;

/* The pinned column headings: a copy of the sheet's heading row over the
 * scroller, shown while its table is on screen and the row itself has scrolled
 * away. A table is a run of the scroller's children, from its heading to the
 * child that ends it. The tables of one sheet share their columns, so one copy
 * serves them all. */
#define TABLES_MAX 4
typedef struct {
    int first; /* child index, then its y once laid out */
    int end;
} table_t;
static table_t s_tables[TABLES_MAX];
static int s_ntables;
static bool s_table_open;
static lv_obj_t *s_holder;
static lv_obj_t *s_pin;
static int s_pin_h;

/* --------------------------------------------------------------- favourites */

static void fav_load(void)
{
    uint8_t buf[3];
    s_fav = 0;
    if (os_appdata_read(FAV_FILE, buf, sizeof buf) == 3 && buf[0] == 1) {
        s_fav = (uint16_t)(buf[1] | (buf[2] << 8));
    }
}

static void fav_save(void)
{
    const uint8_t buf[3] = {1, (uint8_t)(s_fav & 0xff), (uint8_t)(s_fav >> 8)};
    os_appdata_write(FAV_FILE, buf, sizeof buf);
}

/* ------------------------------------------------------------------ helpers */

/* The decimal mark follows the language: a point in English, a comma in the
 * others (all five use one). */
static void dec(char *s)
{
    if (os_i18n_lang() == OS_LANG_EN) {
        return;
    }
    for (; *s; s++) {
        if (*s == '.') {
            *s = ',';
        }
    }
}

static void morse_text(const char *code, char *out, size_t len)
{
    size_t o = 0;
    for (; *code && o + 4 < len; code++) {
        const char *g = *code == '.' ? "\xC2\xB7" : "\xE2\x80\x93";
        while (*g) {
            out[o++] = *g++;
        }
    }
    out[o] = '\0';
}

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

/* A transparent container that lays its children out and takes no touches. */
static lv_obj_t *flex(lv_obj_t *parent, lv_flex_flow_t flow, int gap)
{
    lv_obj_t *o = box(parent, 0, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_clickable(o, false);
    lv_obj_set_width(o, lv_pct(100));
    lv_obj_set_height(o, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(o, flow);
    lv_obj_set_style_pad_row(o, gap, LV_PART_MAIN);
    lv_obj_set_style_pad_column(o, gap, LV_PART_MAIN);
    return o;
}

static lv_obj_t *wrap_text(lv_obj_t *parent, const char *s, const lv_font_t *font, uint32_t colour)
{
    lv_obj_t *l = text(parent, s, font, colour);
    lv_obj_set_width(l, lv_pct(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    return l;
}

static void act_cb(lv_event_t *e);

static lv_obj_t *button(lv_obj_t *parent, uintptr_t code_a, int code_v, uint32_t bg)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_style_bg_color(b, lv_color_hex(bg), LV_PART_MAIN);
    lv_obj_set_style_radius(b, 16, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(b, act_cb, LV_EVENT_CLICKED, ACT(code_a, code_v));
    return b;
}

/* A pill: the choice of a segmented control. Disabled ones are dimmed and
 * take no touch. */
static lv_obj_t *chip(lv_obj_t *parent, const char *label, action_t a, int v, bool active, bool enabled)
{
    lv_obj_t *c = button(parent, a, v, active ? C_ACCENT : C_BTN);
    lv_obj_set_style_radius(c, OS_CHIP_H / 2, LV_PART_MAIN);
    lv_obj_set_style_min_height(c, OS_CHIP_H, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(c, 24, LV_PART_MAIN);
    lv_obj_set_ext_click_area(c, OS_CHIP_EXT);
    const uint32_t idle = enabled ? C_TEXT : C_DIM;
    lv_obj_center(text(c, label, &aether_font_26, active ? C_DARK : idle));
    if (!enabled) {
        lv_obj_set_style_bg_opa(c, LV_OPA_40, LV_PART_MAIN);
        lv_obj_set_clickable(c, false);
    }
    return c;
}

static lv_obj_t *chips(lv_obj_t *parent)
{
    return flex(parent, LV_FLEX_FLOW_ROW_WRAP, 12);
}

/* A scrolling column. */
static lv_obj_t *scroller(lv_obj_t *parent)
{
    lv_obj_t *o = flex(parent, LV_FLEX_FLOW_COLUMN, BODY_GAP);
    lv_obj_set_clickable(o, true);
    lv_obj_set_scrollable(o, true);
    lv_obj_set_scroll_dir(o, LV_DIR_VER);
    lv_obj_set_flex_grow(o, 1);
    lv_obj_set_height(o, lv_pct(100));
    return o;
}

/* ------------------------------------------------------------------- tables */

static lv_obj_t *trow(lv_obj_t *parent, bool shaded)
{
    lv_obj_t *r = box(parent, C_CARD, 12);
    lv_obj_set_clickable(r, false);
    lv_obj_set_style_bg_opa(r, shaded ? LV_OPA_COVER : LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_width(r, lv_pct(100));
    lv_obj_set_height(r, LV_SIZE_CONTENT);
    lv_obj_set_style_min_height(r, ROW_H, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(r, 16, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(r, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_column(r, 12, LV_PART_MAIN);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    return r;
}

static lv_obj_t *drow(lv_obj_t *parent)
{
    return trow(parent, (s_zebra++ & 1) != 0);
}

static lv_obj_t *cell(lv_obj_t *row, const char *s, int pct, const lv_font_t *font, uint32_t colour)
{
    lv_obj_t *l = text(row, s, font, colour);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    if (pct > 0) {
        lv_obj_set_width(l, lv_pct(pct));
    } else {
        lv_obj_set_flex_grow(l, 1);
    }
    return l;
}

/* A cell for a number written with a decimal point. */
static lv_obj_t *cell_dec(lv_obj_t *row, const char *s, int pct, const lv_font_t *font, uint32_t colour)
{
    char buf[64];
    snprintf(buf, sizeof buf, "%s", s);
    dec(buf);
    return cell(row, buf, pct, font, colour);
}

static lv_obj_t *head_row(lv_obj_t *parent, const char *a, int pa, const char *b, int pb, const char *c, int pc,
                          const char *d)
{
    lv_obj_t *r = trow(parent, false);
    lv_obj_set_style_min_height(r, 40, LV_PART_MAIN);
    cell(r, a, pa, &aether_font_16, C_DIM);
    if (b) {
        cell(r, b, pb, &aether_font_16, C_DIM);
    }
    if (c) {
        cell(r, c, pc, &aether_font_16, C_DIM);
    }
    if (d) {
        cell(r, d, 0, &aether_font_16, C_DIM);
    }
    return r;
}

/* The next child of the scroller is not part of the table: its heading stops
 * being pinned there. */
static void table_end(lv_obj_t *parent)
{
    if (s_table_open) {
        s_tables[s_ntables - 1].end = (int)lv_obj_get_child_count(parent);
        s_table_open = false;
    }
}

/* The column headings that start a table, a direct child of the scroller. */
static void head(lv_obj_t *parent, const char *a, int pa, const char *b, int pb, const char *c, int pc,
                 const char *d)
{
    table_end(parent);
    if (s_ntables < TABLES_MAX) {
        s_tables[s_ntables++].first = (int)lv_obj_get_child_count(parent);
        s_table_open = true;
    }
    head_row(parent, a, pa, b, pb, c, pc, d);
    if (!s_pin) {
        /* Its own colour, as the page's depends on the panel and the app
         * cannot read it. */
        s_pin = head_row(s_holder, a, pa, b, pb, c, pc, d);
        lv_obj_set_style_bg_color(s_pin, lv_color_hex(C_BTN), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(s_pin, LV_OPA_COVER, LV_PART_MAIN);
    }
    s_zebra = 0;
}

static void pin_scroll_cb(lv_event_t *e)
{
    const int y = (int)lv_obj_get_scroll_y(lv_event_get_target_obj(e));
    for (int i = 0; i < s_ntables; i++) {
        if (y > s_tables[i].first && y < s_tables[i].end) {
            /* The end of the table pushes the headings out. */
            const int room = s_tables[i].end - y - s_pin_h;
            lv_obj_set_pos(s_pin, 0, room < 0 ? room : 0);
            lv_obj_set_hidden(s_pin, false);
            return;
        }
    }
    lv_obj_set_hidden(s_pin, true);
}

/* Once the sheet is built: turns the tables' child indexes into positions. */
static void pin_start(lv_obj_t *body)
{
    if (!s_pin) {
        return;
    }
    table_end(body);
    lv_obj_update_layout(s_holder);
    s_pin_h = lv_obj_get_height(s_pin);
    const int n = (int)lv_obj_get_child_count(body);
    int y = 0;
    int start = 0;
    int stop = 0;
    for (int i = 0; i <= n && stop < s_ntables; i++) {
        if (start < s_ntables && s_tables[start].first == i) {
            s_tables[start++].first = y;
        }
        if (s_tables[stop].end == i) {
            s_tables[stop++].end = y;
        }
        if (i < n) {
            y += lv_obj_get_height(lv_obj_get_child(body, i)) + BODY_GAP;
        }
    }
    lv_obj_set_hidden(s_pin, true);
    lv_obj_add_event_cb(body, pin_scroll_cb, LV_EVENT_SCROLL, NULL);
}

static void group(lv_obj_t *parent, const char *s)
{
    lv_obj_t *l = text(parent, s, &aether_font_20, C_DIM);
    lv_obj_set_style_pad_top(l, 16, LV_PART_MAIN);
    lv_obj_set_style_pad_left(l, 16, LV_PART_MAIN);
    s_zebra = 0;
}

static void note(lv_obj_t *parent, const char *s)
{
    lv_obj_t *l = wrap_text(parent, s, &aether_font_20, C_DIM);
    lv_obj_set_style_pad_all(l, 16, LV_PART_MAIN);
}

static void sheet_nato(lv_obj_t *p)
{
    head(p, T(T_H_LETTER), 18, T(T_H_WORD), 36, NULL, 0, T(T_H_CODE));
    for (int i = 0; i < 36; i++) {
        if (i == 0) {
            group(p, T(T_G_LETTERS));
        } else if (i == 26) {
            group(p, T(T_G_DIGITS));
        }
        const cs_morse_t *m = i < 26 ? &MORSE_LETTERS[i] : &MORSE_DIGITS[i - 26];
        /* The digits are listed 1 to 9 then 0, as the ICAO table does with zero first. */
        const char *word = NATO_WORDS[i];
        const char *sign = m->sign;
        const char *code = m->code;
        char morse[40];
        char sbuf[2] = {0, 0};
        if (i >= 26) {
            const int digit = i - 26; /* 0 .. 9 */
            sbuf[0] = (char)('0' + digit);
            sign = sbuf;
            code = digit == 0 ? MORSE_DIGITS[9].code : MORSE_DIGITS[digit - 1].code;
        }
        morse_text(code, morse, sizeof morse);
        lv_obj_t *r = drow(p);
        cell(r, sign, 18, &aether_font_26, C_ACCENT);
        cell(r, word, 36, &aether_font_26, C_TEXT);
        cell(r, morse, 0, &aether_font_26, C_DIM);
    }
}

static void morse_rows(lv_obj_t *p, const cs_morse_t *list, int n)
{
    for (int i = 0; i < n; i++) {
        char morse[40];
        morse_text(list[i].code, morse, sizeof morse);
        lv_obj_t *r = drow(p);
        cell(r, list[i].sign, 16, &aether_font_26, C_ACCENT);
        cell(r, morse, 0, &aether_font_26, C_TEXT);
    }
}

static void sheet_morse(lv_obj_t *p)
{
    group(p, T(T_G_LETTERS));
    morse_rows(p, MORSE_LETTERS, ARRAY_LEN(MORSE_LETTERS));
    group(p, T(T_G_DIGITS));
    morse_rows(p, MORSE_DIGITS, ARRAY_LEN(MORSE_DIGITS));
    group(p, T(T_G_PUNCT));
    morse_rows(p, MORSE_PUNCT, ARRAY_LEN(MORSE_PUNCT));
    group(p, T(T_G_PROSIGNS));
    for (int i = 0; i < ARRAY_LEN(MORSE_PRO); i++) {
        char morse[40];
        morse_text(MORSE_PRO[i].code, morse, sizeof morse);
        lv_obj_t *r = drow(p);
        cell(r, MORSE_PRO[i].sign, 16, &aether_font_26, C_ACCENT);
        cell(r, morse, 38, &aether_font_26, C_TEXT);
        cell(r, T(MORSE_PRO_T[i]), 0, &aether_font_20, C_DIM);
    }
}

static void sheet_q(lv_obj_t *p)
{
    head(p, T(T_H_CODE), 20, T(T_H_NAME), 0, NULL, 0, NULL);
    for (int i = 0; i < ARRAY_LEN(Q_CODE); i++) {
        lv_obj_t *r = drow(p);
        cell(r, Q_CODE[i], 20, &aether_font_26, C_ACCENT);
        cell(r, T(Q_ID[i][1]), 0, &aether_font_20, C_TEXT);
    }
}

static void sheet_ascii(lv_obj_t *p)
{
    head(p, "Dec", 14, "Hex", 14, "Bin", 38, T(T_H_CHAR));
    for (int i = 0; i < 128; i++) {
        char dec_s[8];
        char hex[8];
        char bin[12];
        char ch[4];
        snprintf(dec_s, sizeof dec_s, "%d", i);
        snprintf(hex, sizeof hex, "%02X", i);
        for (int b = 0; b < 8; b++) {
            bin[b + (b >= 4)] = (char)('0' + ((i >> (7 - b)) & 1));
        }
        bin[4] = ' ';
        bin[9] = '\0';
        if (i <= 32) {
            snprintf(ch, sizeof ch, "%s", ASCII_CTRL[i]);
        } else if (i == 127) {
            snprintf(ch, sizeof ch, "DEL");
        } else {
            ch[0] = (char)i;
            ch[1] = '\0';
        }
        lv_obj_t *r = drow(p);
        cell(r, dec_s, 14, &aether_font_20, C_TEXT);
        cell(r, hex, 14, &aether_font_20, C_DIM);
        cell(r, bin, 38, &aether_font_20, C_DIM);
        cell(r, ch, 0, &aether_font_26, i <= 32 || i == 127 ? C_DIM : C_ACCENT);
    }
}

static void sheet_bft(lv_obj_t *p)
{
    head(p, T(T_H_FORCE), 14, "kn", 18, "km/h", 20, T(T_H_NAME));
    for (int i = 0; i < 13; i++) {
        char f[4];
        snprintf(f, sizeof f, "%d", i);
        lv_obj_t *r = drow(p);
        cell(r, f, 14, &aether_font_26, C_ACCENT);
        cell(r, BFT_KN[i], 18, &aether_font_20, C_TEXT);
        cell(r, BFT_KMH[i], 20, &aether_font_20, C_TEXT);
        cell(r, T(BFT_T[i]), 0, &aether_font_20, C_DIM);
    }
}

static void sheet_http(lv_obj_t *p)
{
    int cls = 0;
    for (int i = 0; i < ARRAY_LEN(HTTP); i++) {
        if (HTTP[i].code / 100 != cls) {
            cls = HTTP[i].code / 100;
            char h[64];
            snprintf(h, sizeof h, "%dxx \xC2\xB7 %s", cls, T(HTTP_T[cls - 1]));
            group(p, h);
        }
        char c[8];
        snprintf(c, sizeof c, "%d", HTTP[i].code);
        lv_obj_t *r = drow(p);
        cell(r, c, 18, &aether_font_26, C_ACCENT);
        cell(r, HTTP[i].name, 0, &aether_font_20, C_TEXT);
    }
}

static void sheet_pmr(lv_obj_t *p)
{
    lv_obj_t *c = chips(p);
    chip(c, T(T_P_FM), A_PMR, 0, !s_pmr_d, true);
    chip(c, T(T_P_DPMR), A_PMR, 1, s_pmr_d, true);
    note(p, T(T_P_NOTE));
    head(p, T(T_H_CH), 24, T(T_H_FREQ), 0, NULL, 0, NULL);
    const int n = s_pmr_d ? 32 : 16;
    for (int i = 1; i <= n; i++) {
        char ch[8];
        char f[16];
        snprintf(ch, sizeof ch, "%d", i);
        cs_fmt_mhz(s_pmr_d ? cs_dpmr_hz(i) : cs_pmr_hz(i), f, sizeof f);
        lv_obj_t *r = drow(p);
        cell(r, ch, 24, &aether_font_26, C_ACCENT);
        cell_dec(r, f, 0, &aether_font_26, C_TEXT);
    }
}

static void sheet_ism(lv_obj_t *p)
{
    lv_obj_t *c = chips(p);
    chip(c, T(T_EU), A_ISM, 1, s_ism_eu, true);
    chip(c, T(T_US), A_ISM, 0, !s_ism_eu, true);
    const cs_ism_t *list = s_ism_eu ? ISM_EU : ISM_US;
    const int n = s_ism_eu ? ARRAY_LEN(ISM_EU) : ARRAY_LEN(ISM_US);
    int band = -1;
    for (int i = 0; i < n; i++) {
        if (list[i].band != band) {
            band = list[i].band;
            char h[24];
            snprintf(h, sizeof h, "%s", ISM_BAND[band]);
            dec(h);
            table_end(p);
            group(p, h);
            head(p, T(T_H_RANGE), 44, T(T_H_POWER), 22, NULL, 0, T(T_H_DUTY));
        }
        lv_obj_t *r = drow(p);
        if (!list[i].range) {
            const char *msg = T(T_I_NA);
            if (band == 2) {
                msg = T(T_I_VARIES);
            } else if (band == 0) {
                msg = T(T_I_NOTISM);
            }
            cell(r, msg, 0, &aether_font_20, C_DIM);
            continue;
        }
        cell_dec(r, list[i].range, 44, &aether_font_20, C_TEXT);
        cell_dec(r, list[i].power, 22, &aether_font_26, C_ACCENT);
        cell_dec(r, list[i].duty, 0, &aether_font_20, C_TEXT);
    }
    table_end(p);
    note(p, T(T_I_NOTE));
}

static void sheet_ham(lv_obj_t *p)
{
    lv_obj_t *c = chips(p);
    chip(c, T(T_HAM_R1), A_HAM, 0, !s_ham_r2, true);
    chip(c, T(T_HAM_R2), A_HAM, 1, s_ham_r2, true);
    head(p, T(T_H_BAND), 20, T(T_H_RANGE), 46, NULL, 0, NULL);
    static const char *const TAG[3] = {"HF", "VHF", "UHF"};
    for (int i = 0; i < ARRAY_LEN(HAM); i++) {
        lv_obj_t *r = drow(p);
        cell(r, HAM[i].band, 20, &aether_font_26, C_ACCENT);
        cell_dec(r, s_ham_r2 ? HAM[i].r2 : HAM[i].r1, 46, &aether_font_26, C_TEXT);
        cell(r, TAG[HAM[i].tag], 0, &aether_font_20, C_DIM);
    }
    table_end(p);
    note(p, T(T_HAM_NOTE));
}

static void sheet_avi(lv_obj_t *p)
{
    static const struct {
        const char *code;
        int what;
        uint32_t colour;
    } SQ[] = {
        {"7500", T_A_7500, C_BAD}, {"7600", T_A_7600, C_WARN}, {"7700", T_A_7700, C_BAD},
        {"7000", T_A_7000, C_DIM}, {"1200", T_A_1200, C_DIM},
    };
    group(p, T(T_A_SQ));
    for (int i = 0; i < ARRAY_LEN(SQ); i++) {
        lv_obj_t *r = drow(p);
        cell(r, SQ[i].code, 24, &aether_font_32, SQ[i].colour == C_DIM ? C_TEXT : SQ[i].colour);
        cell(r, T(SQ[i].what), 0, &aether_font_20, C_TEXT);
    }
    group(p, T(T_A_FR));
    static const struct {
        const char *f;
        int what;
    } FR[] = {{"121.5 MHz", T_A_121}, {"243.0 MHz", T_A_243}, {"406 MHz", T_A_406}};
    for (int i = 0; i < ARRAY_LEN(FR); i++) {
        lv_obj_t *r = drow(p);
        cell_dec(r, FR[i].f, 34, &aether_font_26, C_ACCENT);
        cell(r, T(FR[i].what), 0, &aether_font_20, C_TEXT);
    }
    group(p, T(T_A_CALLS));
    lv_obj_t *r = drow(p);
    cell(r, "MAYDAY", 34, &aether_font_26, C_BAD);
    cell(r, T(T_A_MAYDAY), 0, &aether_font_20, C_TEXT);
    r = drow(p);
    cell(r, "PAN-PAN", 34, &aether_font_26, C_WARN);
    cell(r, T(T_A_PANPAN), 0, &aether_font_20, C_TEXT);
}

/* ---------------------------------------------------------------- Wi-Fi */

static const char *const BAND_NAME[3] = {"2.4 GHz", "5 GHz", "6 GHz"};

static void wifi_domain(int *lo, int *hi)
{
    if (s_wband == CS_B24) {
        *lo = 2402;
        *hi = 2483;
    } else if (s_wband == CS_B5) {
        *lo = 5170;
        *hi = s_weu ? 5725 : 5835;
    } else {
        *lo = s_weu ? 5945 : 5925;
        *hi = s_weu ? 6425 : 7125;
    }
}

static void wifi_diagram(lv_obj_t *parent, int n)
{
    int d_lo;
    int d_hi;
    wifi_domain(&d_lo, &d_hi);
    const int w = s_pw; /* the diagram spans the page in both orientations */
    const bool stairs = s_wband == CS_B24 && s_wwidth == 20;
    const int bar_h = stairs ? 24 : 48;
    const int pitch = stairs ? 28 : 56;
    const int sets = s_wwidth == 320 ? 2 : 1;
    const int rows = stairs ? n : sets;

    lv_obj_t *d = box(parent, C_CARD, 16);
    lv_obj_set_clickable(d, false);
    lv_obj_set_size(d, lv_pct(100), rows * pitch + 16 + (stairs ? 0 : 28));

    for (int i = 0; i < n; i++) {
        const cs_wifi_ch_t *c = &s_wch[i];
        const int x0 = 8 + (c->f_lo - d_lo) * (w - 16) / (d_hi - d_lo);
        const int x1 = 8 + (c->f_hi - d_lo) * (w - 16) / (d_hi - d_lo);
        int bw = x1 - x0 - 2;
        if (bw < 2) {
            bw = 2;
        }
        const int set_row = c->set == 2 ? 1 : 0;
        const int row = stairs ? i : set_row;
        uint32_t bg = (i & 1) ? 0x1f6feb : 0x388bfd;
        uint32_t fg = 0xffffff;
        if (stairs) {
            const bool main_ch = c->ch == 1 || c->ch == 6 || c->ch == 11;
            bg = main_ch ? C_ACCENT : 0x3b4757;
            fg = main_ch ? C_DARK : C_TEXT;
        } else if (c->dfs) {
            bg = 0xd9822b;
        }
        lv_obj_t *bar = box(d, bg, 6);
        lv_obj_set_clickable(bar, false);
        lv_obj_set_size(bar, bw, bar_h);
        lv_obj_set_pos(bar, x0, 8 + row * pitch);
        if (stairs || bw >= 40) {
            char t[8];
            snprintf(t, sizeof t, "%d", c->ch);
            lv_obj_center(text(bar, t, &aether_font_16, fg));
        }
    }
    if (!stairs) {
        char a[8];
        char b[8];
        snprintf(a, sizeof a, "%d", d_lo);
        snprintf(b, sizeof b, "%d", d_hi);
        lv_obj_t *la = text(d, a, &aether_font_16, C_DIM);
        lv_obj_align(la, LV_ALIGN_BOTTOM_LEFT, 8, -6);
        lv_obj_t *lb = text(d, b, &aether_font_16, C_DIM);
        lv_obj_align(lb, LV_ALIGN_BOTTOM_RIGHT, -8, -6);
    }
}

static void sheet_wifi(lv_obj_t *p)
{
    const bool eu = s_weu != 0;
    char buf[96];

    lv_obj_t *c = chips(p);
    for (int b = 0; b < 3; b++) {
        snprintf(buf, sizeof buf, "%s", BAND_NAME[b]);
        dec(buf);
        chip(c, buf, A_WBAND, b, s_wband == b, true);
    }
    snprintf(buf, sizeof buf, "%s (MHz)", T(T_W_WIDTH));
    text(p, buf, &aether_font_20, C_DIM);
    c = chips(p);
    static const int WIDTH[5] = {20, 40, 80, 160, 320};
    for (int i = 0; i < 5; i++) {
        char w[8];
        snprintf(w, sizeof w, "%d", WIDTH[i]);
        chip(c, w, A_WWIDTH, WIDTH[i], s_wwidth == WIDTH[i], cs_wifi_width_ok((cs_band_t)s_wband, WIDTH[i]));
    }
    c = chips(p);
    chip(c, T(T_EU), A_WREG, 1, eu, true);
    chip(c, T(T_US), A_WREG, 0, !eu, true);

    const int n = cs_wifi_channels((cs_band_t)s_wband, s_wwidth, eu, s_wch, CS_WIFI_MAX);
    snprintf(buf, sizeof buf, T(T_W_COUNT), n, s_wwidth);
    text(p, buf, &aether_font_20, C_DIM);

    wifi_diagram(p, n);

    if (s_wband == CS_B24 && s_wwidth == 20) {
        note(p, T(T_W_NONOV));
    }

    head(p, T(T_W_CTR), 32, T(T_W_COV), 20, T(T_H_RANGE), 30, "");
    for (int i = 0; i < n; i++) {
        const cs_wifi_ch_t *ch = &s_wch[i];
        char a[20];
        char b[20];
        char f[20];
        if (ch->set) {
            snprintf(a, sizeof a, "%d \xC2\xB7 320-%d", ch->ch, ch->set);
        } else {
            snprintf(a, sizeof a, "%d", ch->ch);
        }
        if (ch->lo == ch->hi) {
            snprintf(b, sizeof b, "\xE2\x80\x93");
        } else {
            snprintf(b, sizeof b, "%d\xE2\x80\x93%d", ch->lo, ch->hi);
        }
        snprintf(f, sizeof f, "%d\xE2\x80\x93%d", ch->f_lo, ch->f_hi);
        lv_obj_t *r = drow(p);
        cell(r, a, 32, &aether_font_26, C_ACCENT);
        cell(r, b, 20, &aether_font_20, C_TEXT);
        cell(r, f, 30, &aether_font_20, C_TEXT);
        if (ch->dfs) {
            cell(r, "DFS", 0, &aether_font_16, C_WARN);
        }
    }
    table_end(p);
    if (s_wband == CS_B24) {
        note(p, T(T_W_N24));
    } else if (s_wband == CS_B5) {
        note(p, T(T_W_N5));
        note(p, T(T_W_DFS));
    } else {
        note(p, T(T_W_N6));
    }
}

/* ------------------------------------------------------------- resistors */

static void res_init(void)
{
    static const int8_t D4[4] = {CS_YELLOW, CS_VIOLET, CS_RED, CS_GOLD};
    static const int8_t D5[5] = {CS_YELLOW, CS_VIOLET, CS_BLACK, CS_BROWN, CS_BROWN};
    memset(s_bands, 0, sizeof s_bands);
    if (s_nb == 4) {
        memcpy(s_bands, D4, sizeof D4);
    } else {
        memcpy(s_bands, D5, sizeof D5);
        s_bands[5] = CS_BROWN;
    }
    s_sel = 0;
    s_nb_seen = s_nb;
    s_tolc = -1;
}

static int tol_pos(void)
{
    return s_nb == 4 ? 3 : 4;
}

static uint32_t ink(uint32_t hex)
{
    const uint32_t r = (hex >> 16) & 0xff;
    const uint32_t g = (hex >> 8) & 0xff;
    const uint32_t b = hex & 0xff;
    return (r * 299 + g * 587 + b * 114) / 1000 > 150 ? 0x101418 : 0xffffff;
}

static void fmt_tol(int tol, char *out, size_t len)
{
    if (tol % 100 == 0) {
        snprintf(out, len, "%d", tol / 100);
    } else if (tol % 10 == 0) {
        snprintf(out, len, "%d.%d", tol / 100, (tol % 100) / 10);
    } else {
        snprintf(out, len, "%d.%02d", tol / 100, tol % 100);
    }
    dec(out);
}

static const char *const UNIT[4] = {"\xCE\xA9", "k\xCE\xA9", "M\xCE\xA9", "G\xCE\xA9"};

static void role_text(int pos, char *out, size_t len)
{
    switch (cs_res_role(s_nb, pos)) {
    case CS_ROLE_DIGIT: snprintf(out, len, T(T_R_DIGIT), pos + 1); break;
    case CS_ROLE_MULT: snprintf(out, len, "%s", T(T_R_MULT)); break;
    case CS_ROLE_TOL: snprintf(out, len, "%s", T(T_R_TOL)); break;
    default: snprintf(out, len, "%s", T(T_R_TCR)); break;
    }
}

/* The resistor drawn from its bands; a tap on a band selects it. */
static void res_draw(lv_obj_t *parent, int width, bool selectable)
{
    const int height = 120;
    lv_obj_t *d = box(parent, 0, 0);
    lv_obj_set_style_bg_opa(d, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_clickable(d, false);
    lv_obj_set_size(d, width, height);

    const int lead = width / 8;
    lv_obj_t *wire = box(d, 0xb8bcc2, 3);
    lv_obj_set_clickable(wire, false);
    lv_obj_set_size(wire, width, 8);
    lv_obj_set_pos(wire, 0, height / 2 - 4);

    const int bw_total = width - 2 * lead;
    lv_obj_t *body = box(d, 0xd8c8a0, 36);
    lv_obj_set_clickable(body, false);
    lv_obj_set_size(body, bw_total, 96);
    lv_obj_set_pos(body, lead, (height - 96) / 2);

    const int bar = bw_total / 14;
    const int left = s_nb == 4 ? 3 : 4;
    for (int i = 0; i < s_nb; i++) {
        int x;
        if (i < left) {
            x = bw_total / 8 + i * bar * 17 / 10;
        } else {
            x = bw_total - bw_total / 8 - bar - (s_nb - 1 - i) * bar * 17 / 10;
        }
        lv_obj_t *b = box(body, RES_HEX[s_bands[i]], 4);
        lv_obj_set_size(b, bar, 96);
        lv_obj_set_pos(b, x, 0);
        if (selectable) {
            lv_obj_add_event_cb(b, act_cb, LV_EVENT_CLICKED, ACT(A_BAND, i));
            lv_obj_set_ext_click_area(b, 10);
            if (i == s_sel) {
                lv_obj_set_style_border_width(b, 4, LV_PART_MAIN);
                lv_obj_set_style_border_color(b, lv_color_hex(0xffffff), LV_PART_MAIN);
            }
        } else {
            lv_obj_set_clickable(b, false);
        }
    }
}

static void res_value(lv_obj_t *parent)
{
    cs_res_t r;
    lv_obj_t *card = box(parent, C_CARD, 16);
    lv_obj_set_clickable(card, false);
    lv_obj_set_width(card, lv_pct(100));
    lv_obj_set_height(card, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_all(card, 16, LV_PART_MAIN);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(card, 4, LV_PART_MAIN);
    if (!cs_res_decode(s_bands, s_nb, &r)) {
        text(card, "\xE2\x80\x93", &aether_font_32, C_DIM);
        return;
    }
    const int pre = cs_res_prefix(r.mant, r.exp);
    char v[32];
    char buf[96];
    char t[16];
    cs_fmt_scaled(r.mant, r.exp, pre * 3, v, sizeof v);
    dec(v);
    snprintf(buf, sizeof buf, "%s %s", v, UNIT[pre]);
    text(card, buf, &aether_font_32, C_ACCENT);

    fmt_tol(r.tol, t, sizeof t);
    if (r.ppm > 0) {
        snprintf(buf, sizeof buf, "\xC2\xB1%s %%  \xC2\xB7  %d ppm/K", t, r.ppm);
    } else {
        snprintf(buf, sizeof buf, "\xC2\xB1%s %%", t);
    }
    text(card, buf, &aether_font_20, C_TEXT);

    char lo[32];
    char hi[32];
    cs_res_range(r.mant, r.exp, r.tol, pre * 3, lo, hi, sizeof lo);
    dec(lo);
    dec(hi);
    snprintf(buf, sizeof buf, T(T_R_RANGE), lo, hi, UNIT[pre]);
    wrap_text(card, buf, &aether_font_20, C_DIM);

    const int series = cs_res_series(r.mant);
    if (series == 24) {
        wrap_text(card, T(T_R_E24), &aether_font_20, C_DIM);
    } else if (series == 96) {
        wrap_text(card, T(T_R_E96), &aether_font_20, C_DIM);
    } else {
        const int use = r.tol >= 500 ? 24 : 96;
        uint32_t nm;
        int ne;
        cs_res_nearest(r.mant, r.exp, use, &nm, &ne);
        const int np = cs_res_prefix(nm, ne);
        char nv[32];
        cs_fmt_scaled(nm, ne, np * 3, nv, sizeof nv);
        dec(nv);
        char nt[48];
        snprintf(nt, sizeof nt, "%s %s", nv, UNIT[np]);
        snprintf(buf, sizeof buf, T(use == 24 ? T_R_NEAR24 : T_R_NEAR96), nt);
        wrap_text(card, buf, &aether_font_20, C_DIM);
    }
}

static void res_nb_chips(lv_obj_t *parent)
{
    lv_obj_t *c = chips(parent);
    for (int n = 4; n <= 6; n++) {
        char b[24];
        snprintf(b, sizeof b, T(T_R_BANDS), n);
        chip(c, b, A_NB, n, s_nb == n, true);
    }
}

static void res_palette(lv_obj_t *parent, int width)
{
    char cap[64];
    char role[40];
    role_text(s_sel, role, sizeof role);
    snprintf(cap, sizeof cap, T(T_R_BAND), s_sel + 1, role);
    text(parent, cap, &aether_font_20, C_DIM);
    lv_obj_t *grid = flex(parent, LV_FLEX_FLOW_ROW_WRAP, 8);
    const int cols = 4;
    const int sw = (width - 8 * (cols - 1)) / cols;
    for (int c = 0; c < CS_COLOURS; c++) {
        const bool ok = cs_res_allowed(s_nb, s_sel, c);
        lv_obj_t *b = button(grid, A_COL, c, RES_HEX[c]);
        lv_obj_set_size(b, sw, OS_TOUCH_FLOOR);
        lv_obj_set_style_pad_all(b, 4, LV_PART_MAIN);
        lv_obj_t *l = text(b, T(COL_T[c]), &aether_font_20, ink(RES_HEX[c]));
        lv_obj_center(l);
        if (c == s_bands[s_sel]) {
            lv_obj_set_style_border_width(b, 4, LV_PART_MAIN);
            lv_obj_set_style_border_color(b, lv_color_hex(0xffffff), LV_PART_MAIN);
        }
        if (!ok) {
            lv_obj_set_style_bg_opa(b, LV_OPA_20, LV_PART_MAIN);
            lv_obj_set_style_text_opa(l, LV_OPA_40, LV_PART_MAIN);
            lv_obj_set_clickable(b, false);
        }
    }
}

static void res_calc(lv_obj_t *p)
{
    const int cw = s_wide ? (s_pw - OS_TOUCH_GAP) / 2 : s_pw;
    if (s_wide) {
        /* Content height: the sheet's scroller scrolls both columns together. */
        lv_obj_t *row = flex(p, LV_FLEX_FLOW_ROW, OS_TOUCH_GAP);
        lv_obj_t *l = flex(row, LV_FLEX_FLOW_COLUMN, 12);
        lv_obj_set_width(l, cw);
        res_nb_chips(l);
        res_draw(l, cw, true);
        res_value(l);
        lv_obj_t *r = flex(row, LV_FLEX_FLOW_COLUMN, 12);
        lv_obj_set_width(r, cw);
        res_palette(r, cw);
    } else {
        res_nb_chips(p);
        res_draw(p, cw, true);
        res_value(p);
        res_palette(p, cw);
    }
}

/* The reverse tab: the text typed becomes the bands. 0 nothing typed, 1 exact,
 * 2 rounded, 3 out of range, 4 not a value. */
static int inv_apply(void)
{
    if (s_inv[0] == '\0') {
        return 0;
    }
    uint32_t mant;
    int exp;
    if (!cs_res_parse(s_inv, s_unit * 3, &mant, &exp)) {
        return 4;
    }
    int8_t b[CS_BANDS_MAX];
    const cs_enc_t e = cs_res_encode(mant, exp, s_nb, b);
    if (e == CS_ENC_RANGE) {
        return 3;
    }
    const int mult = s_nb == 4 ? 2 : 3;
    for (int i = 0; i <= mult; i++) {
        s_bands[i] = b[i];
    }
    s_bands[tol_pos()] = (int8_t)s_tolc;
    return e == CS_ENC_ROUNDED ? 2 : 1;
}

static void res_keypad(lv_obj_t *p, int width)
{
    char shown[24];
    snprintf(shown, sizeof shown, "%s", s_inv);
    dec(shown);
    lv_obj_t *disp = box(p, C_CARD, 16);
    lv_obj_set_clickable(disp, false);
    lv_obj_set_size(disp, lv_pct(100), 80);
    lv_obj_t *t = text(disp, shown[0] ? shown : T(T_R_ENTER), &aether_font_32, shown[0] ? C_TEXT : C_DIM);
    lv_obj_align(t, LV_ALIGN_LEFT_MID, 16, 0);
    lv_obj_t *u = text(disp, UNIT[s_unit], &aether_font_32, C_ACCENT);
    lv_obj_align(u, LV_ALIGN_RIGHT_MID, -16, 0);

    lv_obj_t *c = chips(p);
    for (int i = 0; i < 4; i++) {
        chip(c, UNIT[i], A_UNIT, i, s_unit == i, true);
    }

    static const char KEYS[12] = {'1', '2', '3', 8, '4', '5', '6', '.', '7', '8', '9', '0'};
    lv_obj_t *grid = flex(p, LV_FLEX_FLOW_ROW_WRAP, 8);
    const int cols = 4;
    const int kw = (width - 8 * (cols - 1)) / cols;
    for (int i = 0; i < 12; i++) {
        lv_obj_t *b = button(grid, A_KEY, KEYS[i], C_BTN);
        lv_obj_set_size(b, kw, s_wide ? 72 : OS_TOUCH_FLOOR);
        char k[2] = {KEYS[i], 0};
        if (KEYS[i] == 8) {
            lv_obj_center(text(b, LV_SYMBOL_BACKSPACE, &aether_font_26, C_TEXT));
        } else {
            if (KEYS[i] == '.') {
                dec(k);
            }
            lv_obj_center(text(b, k, &aether_font_32, C_TEXT));
        }
    }
}

static void res_inv(lv_obj_t *p)
{
    const int cw = s_wide ? (s_pw - OS_TOUCH_GAP) / 2 : s_pw;
    const int status = inv_apply();

    lv_obj_t *left = p;
    lv_obj_t *right = p;
    if (s_wide) {
        /* Content height: the sheet's scroller scrolls both columns together. */
        lv_obj_t *row = flex(p, LV_FLEX_FLOW_ROW, OS_TOUCH_GAP);
        left = flex(row, LV_FLEX_FLOW_COLUMN, 12);
        lv_obj_set_width(left, cw);
        right = flex(row, LV_FLEX_FLOW_COLUMN, 12);
        lv_obj_set_width(right, cw);
    }
    res_nb_chips(right);
    if (!s_wide) {
        res_draw(right, cw, false);
    }

    /* The tolerance colours this band position allows. */
    text(right, T(T_R_TOL), &aether_font_20, C_DIM);
    lv_obj_t *tc = chips(right);
    for (int c = 0; c < CS_COLOURS; c++) {
        if (cs_res_allowed(s_nb, tol_pos(), c) && cs_res_tol_of(c) > 0) {
            char t[24];
            char tv[16];
            fmt_tol(cs_res_tol_of(c), tv, sizeof tv);
            snprintf(t, sizeof t, "\xC2\xB1%s %%", tv);
            chip(tc, t, A_TOL, c, s_tolc == c, true);
        }
    }
    if (s_wide) {
        res_draw(right, cw, false);
    }
    if (status == 1 || status == 2) {
        res_value(right);
        if (status == 2) {
            cs_res_t r;
            char v[32];
            char buf[96];
            if (cs_res_decode(s_bands, s_nb, &r)) {
                const int pre = cs_res_prefix(r.mant, r.exp);
                cs_fmt_scaled(r.mant, r.exp, pre * 3, v, sizeof v);
                dec(v);
                char vt[48];
                snprintf(vt, sizeof vt, "%s %s", v, UNIT[pre]);
                snprintf(buf, sizeof buf, T(T_R_ROUND), vt);
                wrap_text(right, buf, &aether_font_20, C_WARN);
            }
        }
    } else if (status == 3) {
        wrap_text(right, T(T_R_NOCOL), &aether_font_20, C_BAD);
    } else if (status == 4) {
        wrap_text(right, T(T_R_BADVAL), &aether_font_20, C_BAD);
    }
    res_keypad(left, cw);
}

static void res_table(lv_obj_t *p)
{
    head(p, T(T_H_COLOUR), 32, T(T_H_DIGIT), 12, T(T_R_MULT), 26, T(T_R_TOL));
    for (int c = 0; c < CS_COLOURS; c++) {
        lv_obj_t *r = drow(p);
        lv_obj_t *name = flex(r, LV_FLEX_FLOW_ROW, 10);
        lv_obj_set_width(name, lv_pct(32));
        lv_obj_set_flex_align(name, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_t *sw = box(name, RES_HEX[c], 8);
        lv_obj_set_clickable(sw, false);
        lv_obj_set_size(sw, 28, 28);
        lv_obj_set_style_border_width(sw, 2, LV_PART_MAIN);
        lv_obj_set_style_border_color(sw, lv_color_hex(0x586471), LV_PART_MAIN);
        lv_obj_t *l = text(name, T(COL_T[c]), &aether_font_20, C_TEXT);
        lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
        lv_obj_set_flex_grow(l, 1);

        char d[4] = "\xE2\x80\x93";
        if (c <= CS_WHITE) {
            snprintf(d, sizeof d, "%d", c);
        }
        cell(r, d, 12, &aether_font_26, C_ACCENT);
        cell_dec(r, RES_MULT[c], 26, &aether_font_20, C_TEXT);
        const int tol = cs_res_tol_of(c);
        if (tol > 0) {
            char tv[16];
            char tt[24];
            fmt_tol(tol, tv, sizeof tv);
            snprintf(tt, sizeof tt, "\xC2\xB1%s %%", tv);
            cell(r, tt, 0, &aether_font_20, C_TEXT);
        } else {
            cell(r, "\xE2\x80\x93", 0, &aether_font_20, C_DIM);
        }
    }
    table_end(p);
    group(p, T(T_R_TCR_G));
    for (int c = 0; c < CS_COLOURS; c++) {
        const int ppm = cs_res_ppm_of(c);
        if (ppm <= 0) {
            continue;
        }
        lv_obj_t *r = drow(p);
        lv_obj_t *name = flex(r, LV_FLEX_FLOW_ROW, 10);
        lv_obj_set_width(name, lv_pct(50));
        lv_obj_set_flex_align(name, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_t *sw = box(name, RES_HEX[c], 8);
        lv_obj_set_clickable(sw, false);
        lv_obj_set_size(sw, 28, 28);
        lv_obj_set_style_border_width(sw, 2, LV_PART_MAIN);
        lv_obj_set_style_border_color(sw, lv_color_hex(0x586471), LV_PART_MAIN);
        text(name, T(COL_T[c]), &aether_font_20, C_TEXT);
        char pp[24];
        snprintf(pp, sizeof pp, "%d ppm/K", ppm);
        cell(r, pp, 0, &aether_font_20, C_TEXT);
    }
}

static void sheet_res(lv_obj_t *p)
{
    if (s_tab == TAB_CALC) {
        res_calc(p);
    } else if (s_tab == TAB_INV) {
        res_inv(p);
    } else {
        res_table(p);
    }
}

/* ------------------------------------------------------------------ screens */

static void request_render(void);

static void build_sheet(lv_obj_t *page)
{
    lv_obj_t *bar = flex(page, LV_FLEX_FLOW_ROW, 12);
    lv_obj_set_height(bar, OS_TOUCH_FLOOR);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *back = button(bar, A_BACK, 0, C_BTN);
    lv_obj_set_size(back, OS_TOUCH_FLOOR, OS_TOUCH_FLOOR);
    lv_obj_center(text(back, AETHER_SYM_BACK, &aether_icons_28, C_TEXT));
    lv_obj_t *title = text(bar, T(SHEETS[s_sheet].name), &aether_font_26, C_TEXT);
    lv_obj_set_flex_grow(title, 1);
    lv_label_set_long_mode(title, LV_LABEL_LONG_WRAP);
    const bool fav = (s_fav >> s_sheet) & 1;
    lv_obj_t *star = button(bar, A_FAV, 0, C_BTN);
    lv_obj_set_size(star, OS_TOUCH_FLOOR, OS_TOUCH_FLOOR);
    lv_obj_center(text(star, AETHER_SYM_STAR, &aether_icons_28, fav ? C_ACCENT : C_DIM));

    if (s_sheet == SC_RES) {
        lv_obj_t *tabs = chips(page);
        chip(tabs, T(T_R_CALC), A_TAB, TAB_CALC, s_tab == TAB_CALC, true);
        chip(tabs, T(T_R_INV), A_TAB, TAB_INV, s_tab == TAB_INV, true);
        chip(tabs, T(T_R_TABLE), A_TAB, TAB_TABLE, s_tab == TAB_TABLE, true);
    }

    s_holder = box(page, 0, 0);
    lv_obj_set_style_bg_opa(s_holder, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_clickable(s_holder, false);
    lv_obj_set_width(s_holder, lv_pct(100));
    lv_obj_set_flex_grow(s_holder, 1);
    lv_obj_t *body = scroller(s_holder);
    s_pin = NULL;
    s_ntables = 0;
    s_table_open = false;
    s_zebra = 0;
    switch (s_sheet) {
    case SC_NATO: sheet_nato(body); break;
    case SC_MORSE: sheet_morse(body); break;
    case SC_Q: sheet_q(body); break;
    case SC_ASCII: sheet_ascii(body); break;
    case SC_RES: sheet_res(body); break;
    case SC_BFT: sheet_bft(body); break;
    case SC_PMR: sheet_pmr(body); break;
    case SC_HTTP: sheet_http(body); break;
    case SC_ISM: sheet_ism(body); break;
    case SC_WIFI: sheet_wifi(body); break;
    case SC_HAM: sheet_ham(body); break;
    default: sheet_avi(body); break;
    }
    pin_start(body);
}

static bool in_filter(int s)
{
    switch (s_filter) {
    case 0: return true;
    case 1: return (s_fav >> s) & 1;
    default: return SHEETS[s].cat == s_filter - 2;
    }
}

static void build_list(lv_obj_t *page)
{
    lv_obj_t *title = text(page, T(T_TITLE), &aether_font_32, C_TEXT);
    (void)title;
    lv_obj_t *c = chips(page);
    static const int NAME[5] = {T_ALL, T_FAV, T_RADIO, T_HW, T_FIELD};
    for (int i = 0; i < 5; i++) {
        chip(c, T(NAME[i]), A_FILTER, i, s_filter == i, true);
    }
    lv_obj_t *list = scroller(page);
    int shown = 0;
    for (int s = 0; s < SC_COUNT; s++) {
        if (!in_filter(s)) {
            continue;
        }
        shown++;
        lv_obj_t *row = button(list, A_OPEN, s, C_CARD);
        lv_obj_set_width(row, lv_pct(100));
        lv_obj_set_height(row, LV_SIZE_CONTENT);
        lv_obj_set_style_min_height(row, OS_ROW_MIN, LV_PART_MAIN);
        lv_obj_set_style_pad_all(row, 12, LV_PART_MAIN);
        lv_obj_set_style_pad_column(row, 16, LV_PART_MAIN);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

        lv_obj_t *tile = box(row, SHEETS[s].colour, 16);
        lv_obj_set_clickable(tile, false);
        lv_obj_set_size(tile, 72, 72);
        lv_obj_center(text(tile, SHEETS[s].glyph, &aether_font_26, C_DARK));

        lv_obj_t *col = flex(row, LV_FLEX_FLOW_COLUMN, 2);
        lv_obj_set_width(col, 0);
        lv_obj_set_flex_grow(col, 1);
        wrap_text(col, T(SHEETS[s].name), &aether_font_26, C_TEXT);
        char sub[64];
        snprintf(sub, sizeof sub, T(T_ENTRIES), sheet_count(s), T(CAT_NAME[SHEETS[s].cat]));
        wrap_text(col, sub, &aether_font_20, C_DIM);

        if ((s_fav >> s) & 1) {
            text(row, AETHER_SYM_STAR, &aether_icons_28, C_ACCENT);
        } else {
            text(row, AETHER_SYM_CHEVRON, &aether_icons_28, C_DIM);
        }
    }
    if (shown == 0) {
        wrap_text(list, T(T_NOFAV), &aether_font_20, C_DIM);
    }
}

static void render(void)
{
    s_pending = false;
    if (!s_root) {
        return;
    }
    if (s_nb != s_nb_seen) {
        res_init();
    }
    if (!cs_wifi_width_ok((cs_band_t)s_wband, s_wwidth)) {
        s_wwidth = 20;
    }
    if (s_tolc < 0 || !cs_res_allowed(s_nb, tol_pos(), s_tolc)) {
        s_tolc = s_nb == 4 ? CS_GOLD : CS_BROWN;
    }

    lv_obj_clean(s_root);
    lv_obj_set_scrollable(s_root, false);
    lv_obj_update_layout(s_root);
    const int w = lv_obj_get_width(s_root);
    const int h = lv_obj_get_height(s_root);
    s_wide = w > h;
    const int pad = s_wide ? 16 : 24;
    s_pw = w - 2 * pad;

    lv_obj_t *page = box(s_root, 0, 0);
    lv_obj_set_style_bg_opa(page, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_clickable(page, false);
    lv_obj_set_size(page, lv_pct(100), lv_pct(100));
    lv_obj_set_style_pad_all(page, pad, LV_PART_MAIN);
    lv_obj_set_style_pad_row(page, 12, LV_PART_MAIN);
    lv_obj_set_flex_flow(page, LV_FLEX_FLOW_COLUMN);
    lv_obj_update_layout(page);
    s_pw = lv_obj_get_width(page) - 2 * pad;
    if (s_in_sheet) {
        build_sheet(page);
    } else {
        build_list(page);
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

/* ------------------------------------------------------------------ actions */

static void key_press(int k)
{
    const size_t n = strlen(s_inv);
    if (k == 8) {
        if (n) {
            s_inv[n - 1] = '\0';
        }
    } else if (n + 1 < sizeof s_inv) {
        if (k == '.' && strchr(s_inv, '.')) {
            return;
        }
        s_inv[n] = (char)k;
        s_inv[n + 1] = '\0';
    }
}

static void do_action(int a, int v)
{
    switch ((action_t)a) {
    case A_OPEN:
        s_sheet = v;
        s_in_sheet = true;
        break;
    case A_BACK:
        s_in_sheet = false;
        break;
    case A_FAV:
        s_fav ^= (uint16_t)(1u << s_sheet);
        fav_save();
        break;
    case A_FILTER: s_filter = v; break;
    case A_TAB: s_tab = v; break;
    case A_NB: s_nb = v; break;
    case A_BAND: s_sel = v; break;
    case A_COL:
        s_bands[s_sel] = (int8_t)v;
        if (s_sel + 1 < s_nb) {
            s_sel++;
        }
        break;
    case A_KEY: key_press(v); break;
    case A_UNIT: s_unit = v; break;
    case A_TOL: s_tolc = v; break;
    case A_WBAND: s_wband = v; break;
    case A_WWIDTH: s_wwidth = v; break;
    case A_WREG: s_weu = v; break;
    case A_ISM: s_ism_eu = v; break;
    case A_HAM: s_ham_r2 = v; break;
    case A_PMR: s_pmr_d = v; break;
    }
    request_render();
}

static void act_cb(lv_event_t *e)
{
    const uintptr_t c = (uintptr_t)lv_event_get_user_data(e);
    do_action((int)(c >> 16), (int)(c & 0xffff));
}

/* ---------------------------------------------------------------- lifecycle */

static void on_resize(lv_event_t *e)
{
    (void)e;
    request_render();
}

static void on_create(lv_obj_t *root)
{
    s_root = root;
    s_pending = false;
    s_in_sheet = false;
    s_nb = 4;
    res_init();
    s_inv[0] = '\0';
    fav_load();
    render();
    lv_obj_add_event_cb(root, on_resize, LV_EVENT_SIZE_CHANGED, NULL);
}

static void on_destroy(void)
{
    if (s_pending) {
        lv_async_call_cancel(render_async, NULL);
        s_pending = false;
    }
    s_root = NULL;
}

static bool on_back(void)
{
    if (!s_in_sheet) {
        return false;
    }
    s_in_sheet = false;
    request_render();
    return true;
}

/* Its name, icon and colour are in apps/cheatsheets/manifest.json. */
static const aether_app_t APP = {
    .api = AETHER_API,
    .on_create = on_create,
    .on_destroy = on_destroy,
    .on_back = on_back,
};
AETHER_APP(APP)
