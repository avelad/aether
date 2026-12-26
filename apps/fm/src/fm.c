/*
 * FM radio — the stations around you, on the LR2021 (docs/apps/FM.md). An
 * external app: built from apps/fm/ and loaded from the microSD.
 *
 * The firmware is the radio (os_fm.h): it tunes, plays, reads RDS and searches.
 * This file is the two screens, the player and the stations, both drawn from
 * os_fm_status() in one timer; fm_store.c is what stays on the card.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "aether/app.h"
#include "aether_font.h"
#include "aether_icons.h"
#include "fm_store.h"
#include "lvgl.h"
#include "os_core.h"
#include "os_fm.h"
#include "os_haptic.h"
#include "os_i18n.h"
#include "os_input.h"
#include "os_metrics.h"
#include "os_modal.h"
#include "os_svc.h"
#include "os_time.h"

#include "fm_i18n_T.inc"

static const char *T(int id)
{
    const char *s = T_STR[os_i18n_lang()][id];
    return s ? s : T_STR[OS_LANG_EN][id];
}

#define ID "fm"

#define C_NONE  0x000000 /* shows what is behind */
#define C_BG    0x0a0d11
#define C_CARD  0x101821
#define C_EDGE  0x1c2733
#define C_WELL  0x0b1118
#define C_BTN   0x16202b
#define C_BLUE  0x186def
#define C_SEL   0x12306a
#define C_STOP  0x24405f
#define C_MARK  0x4c8dff
#define C_RED   0xff453a
#define C_GREEN 0x31d35a
#define C_AMBER 0xffb020
#define C_DIM   0x8a94a0
#define C_FAINT 0x3a4552
#define C_TEXT  0xe6edf3

#define GAP        12
#define PAD        16
#define DIAL_STEP  6   /* px for 0.1 MHz */
#define DIAL_LABEL 28
#define DIAL_N     12  /* MHz labels, more than fit */
#define TUNE_MS    250 /* the radio follows once the arrows rest */
#define TICK_MS    200

typedef enum {
    V_PLAYER,
    V_STATIONS,
} view_t;

/* What a button does; the frequency or direction goes beside it. */
typedef enum {
    A_STEP,
    A_JUMP,
    A_POWER,
    A_LIST,
    A_SAVE,
    A_PLAY,
    A_STAR,
    A_SEARCH,
    A_CLOSE,
    A_STORE,
    A_NOTICE,
} act_t;

static lv_obj_t *s_root;
static lv_timer_t *s_tick;
static view_t s_view;
static bool s_wide;
static bool s_on;        /* the person wants sound */
static bool s_scanning;
static bool s_claimed;
static bool s_words_new; /* a name learnt while listening, to be written */
static uint32_t s_tune_at; /* when the last arrow was pressed; 0 = the radio is there */
static os_fm_status_t s_st;

/* A picture the app draws pixel by pixel. */
typedef struct {
    lv_obj_t *obj;
    uint16_t *px;
    int w, h;
    lv_image_dsc_t dsc;
} pic_t;

/* The player. Rebuilt together, forgotten together. */
static struct {
    lv_obj_t *freq, *name, *rds, *chip, *chip_l, *text;
    pic_t dial;
    lv_obj_t *mhz[DIAL_N];
    lv_obj_t *card, *dot, *title, *level, *unit, *bar, *hint;
    lv_obj_t *grid;
    lv_obj_t *power, *power_i, *power_l;
    bool failed; /* the card is the "unavailable" one */
    int tiles;   /* what the grid was built for */
} s_p;

/* The stations. */
static struct {
    pic_t graph;
    lv_obj_t *at, *count, *list;
    int found, named;
} s_l;

static lv_obj_t *s_field; /* the name being typed */
static uint32_t s_save_hz;

static void render(void);

/* ----------------------------------------------------------------- strings */

static void freq_text(char *out, size_t n, uint32_t hz)
{
    const unsigned d = (unsigned)((hz + 50000) / 100000);
    snprintf(out, n, "%u%c%u", d / 10, os_i18n_lang() == OS_LANG_EN ? '.' : ',', d % 10);
}

static const char *pty_text(int pty)
{
    return pty >= 1 && pty <= 31 ? T(T_PTY_01 + pty - 1) : "";
}

/* The name to show for `hz`: the person's, the one it is sending, or the one
 * it sent when it was found. */
static const char *name_of(uint32_t hz)
{
    const fm_station_t *f = fm_fav(hz);
    if (f && f->name[0]) {
        return f->name;
    }
    if (s_st.freq_hz == hz && s_st.name[0]) {
        return s_st.name;
    }
    f = fm_found(hz);
    return f ? f->name : "";
}

/* ----------------------------------------------------------------- widgets */

static lv_obj_t *plain(lv_obj_t *parent)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(o, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(o, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(o, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(o, false);
    lv_obj_set_clickable(o, false);
    return o;
}

static lv_obj_t *col(lv_obj_t *parent, int gap)
{
    lv_obj_t *o = plain(parent);
    lv_obj_set_size(o, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(o, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(o, gap, LV_PART_MAIN);
    return o;
}

static lv_obj_t *row(lv_obj_t *parent, int gap)
{
    lv_obj_t *o = plain(parent);
    lv_obj_set_size(o, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(o, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(o, gap, LV_PART_MAIN);
    lv_obj_set_flex_align(o, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    return o;
}

static lv_obj_t *card(lv_obj_t *parent, int pad, int gap)
{
    lv_obj_t *o = col(parent, gap);
    lv_obj_set_style_bg_color(o, lv_color_hex(C_CARD), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(o, 2, LV_PART_MAIN);
    lv_obj_set_style_border_color(o, lv_color_hex(C_EDGE), LV_PART_MAIN);
    lv_obj_set_style_radius(o, 28, LV_PART_MAIN);
    lv_obj_set_style_pad_all(o, pad, LV_PART_MAIN);
    return o;
}

static lv_obj_t *text(lv_obj_t *parent, const char *txt, const lv_font_t *font, uint32_t color)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_font(l, font, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, lv_color_hex(color), LV_PART_MAIN);
    return l;
}

static lv_obj_t *para(lv_obj_t *parent, const char *txt, const lv_font_t *font, uint32_t color)
{
    lv_obj_t *l = text(parent, txt, font, color);
    lv_obj_set_width(l, LV_PCT(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    return l;
}

/* One line that takes what room is left and is cut with dots. */
static lv_obj_t *line(lv_obj_t *parent, const char *txt, const lv_font_t *font, uint32_t color)
{
    lv_obj_t *l = text(parent, txt, font, color);
    lv_obj_set_width(l, LV_PCT(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    return l;
}

static void set_text(lv_obj_t *l, const char *txt)
{
    if (l && strcmp(lv_label_get_text(l), txt) != 0) {
        lv_label_set_text(l, txt);
    }
}

static void set_color(lv_obj_t *l, uint32_t color)
{
    if (l) {
        lv_obj_set_style_text_color(l, lv_color_hex(color), LV_PART_MAIN);
    }
}

static void act_cb(lv_event_t *ev);

static lv_obj_t *button(lv_obj_t *parent, uint32_t color, int radius, act_t act, uint32_t arg)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_style_bg_color(b, lv_color_hex(color), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(b, color == C_NONE ? LV_OPA_TRANSP : LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(b, radius, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_set_style_border_width(b, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(b, 0, LV_PART_MAIN);
    lv_obj_set_user_data(b, (void *)(uintptr_t)arg);
    lv_obj_add_event_cb(
        b, act_cb, act == A_STEP ? LV_EVENT_SHORT_CLICKED : LV_EVENT_CLICKED, (void *)(uintptr_t)act);
    if (act == A_STEP) { /* held down, it runs along the band */
        lv_obj_add_event_cb(b, act_cb, LV_EVENT_LONG_PRESSED_REPEAT, (void *)(uintptr_t)act);
    }
    return b;
}

static lv_obj_t *icon_button(lv_obj_t *parent, const char *glyph, const lv_font_t *font, int w, int h,
    uint32_t color, act_t act, uint32_t arg)
{
    lv_obj_t *b = button(parent, color, h > w ? w / 2 : h / 2, act, arg);
    lv_obj_set_size(b, w, h);
    lv_obj_center(text(b, glyph, font, C_TEXT));
    return b;
}

static lv_obj_t *wide_button(
    lv_obj_t *parent, const char *txt, int h, uint32_t color, act_t act, uint32_t arg)
{
    lv_obj_t *b = button(parent, color, h / 2, act, arg);
    lv_obj_set_size(b, LV_PCT(100), h);
    lv_obj_center(text(b, txt, &aether_font_26, C_TEXT));
    return b;
}

/* ---------------------------------------------------------------- pictures */

static uint16_t rgb(uint32_t c)
{
    return (uint16_t)((c >> 8 & 0xF800) | (c >> 5 & 0x07E0) | (c >> 3 & 0x1F));
}

static void pic_free(pic_t *p)
{
    free(p->px);
    memset(p, 0, sizeof *p);
}

static bool pic_make(pic_t *p, lv_obj_t *parent, int w, int h)
{
    pic_free(p);
    p->px = malloc((size_t)w * (size_t)h * 2);
    if (!p->px) {
        return false;
    }
    p->w = w;
    p->h = h;
    p->dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    p->dsc.header.cf = LV_COLOR_FORMAT_RGB565;
    p->dsc.header.w = (uint16_t)w;
    p->dsc.header.h = (uint16_t)h;
    p->dsc.header.stride = (uint16_t)(w * 2);
    p->dsc.data_size = (uint32_t)w * (uint32_t)h * 2;
    p->dsc.data = (const uint8_t *)p->px;
    memset(p->px, 0, p->dsc.data_size);
    p->obj = lv_image_create(parent);
    lv_image_set_src(p->obj, &p->dsc);
    return true;
}

static void fill(pic_t *p, int x, int y, int w, int h, uint32_t color)
{
    const uint16_t c = rgb(color);
    for (int j = y < 0 ? 0 : y; j < y + h && j < p->h; j++) {
        for (int i = x < 0 ? 0 : x; i < x + w && i < p->w; i++) {
            p->px[j * p->w + i] = c;
        }
    }
}

static void disc(pic_t *p, int cx, int cy, int r, uint32_t color)
{
    for (int y = -r; y <= r; y++) {
        int half = 0;
        while ((half + 1) * (half + 1) + y * y <= r * r + r / 2) {
            half++;
        }
        fill(p, cx - half, cy + y, 2 * half + 1, 1, color);
    }
}

static int step_of(uint32_t hz)
{
    return (int)((hz - OS_FM_MIN_HZ) / OS_FM_STEP_HZ);
}

/* The band slides under the needle. */
static void dial_draw(void)
{
    pic_t *p = &s_p.dial;
    if (!p->px) {
        return;
    }
    const int here = step_of(g_fm.hz);
    const int mid = p->w / 2;
    fill(p, 0, 0, p->w, p->h, C_WELL);
    int label = 0;
    for (int i = 0; i < OS_FM_STEPS; i++) {
        const int x = mid + (i - here) * DIAL_STEP;
        if (x < -40 || x > p->w + 40) {
            continue;
        }
        const int tenth = (i + 875) % 10; /* the band starts at 87.5 */
        int h = 24;
        uint32_t color = C_FAINT;
        if (tenth == 0) {
            h = 56;
            color = C_DIM;
            if (label < DIAL_N && s_p.mhz[label]) {
                char s[8];
                snprintf(s, sizeof s, "%d", (i + 875) / 10);
                set_text(s_p.mhz[label], s);
                lv_obj_set_pos(s_p.mhz[label], x - 30, 0);
                lv_obj_set_hidden(s_p.mhz[label], x < 24 || x > p->w - 24);
                label++;
            }
        } else if (tenth == 5) {
            h = 40;
        }
        fill(p, x - 1, p->h - h, 2, h, color);
    }
    while (label < DIAL_N) {
        lv_obj_set_hidden(s_p.mhz[label++], true);
    }
    for (int i = 0; i < g_fm.favs_n + g_fm.found_n; i++) {
        const uint32_t hz = i < g_fm.favs_n ? g_fm.favs[i].hz : g_fm.found[i - g_fm.favs_n].hz;
        disc(p, mid + (step_of(hz) - here) * DIAL_STEP, 16, 6, C_MARK);
    }
    fill(p, mid - 2, 4, 4, p->h - 4, C_RED);
    lv_obj_invalidate(p->obj);
}

/* The last search, a bar a step; `at` is where a running one has got to. */
static void graph_draw(int at)
{
    pic_t *p = &s_l.graph;
    if (!p->px) {
        return;
    }
    fill(p, 0, 0, p->w, p->h, C_CARD);
    for (int i = 0; i < OS_FM_STEPS; i++) {
        if (g_fm.levels[i] == -127) {
            continue;
        }
        const uint32_t hz = OS_FM_MIN_HZ + (uint32_t)i * OS_FM_STEP_HZ;
        const bool station = fm_found(hz) || fm_found(hz - OS_FM_STEP_HZ) || fm_found(hz + OS_FM_STEP_HZ);
        /* 5 dB and less is noise; 35 is as good as it gets. */
        const int h = 6 + (LV_CLAMP(5, g_fm.levels[i], 35) - 5) * (p->h - 14) / 30;
        const int x = i * p->w / OS_FM_STEPS;
        fill(p, x, p->h - h, (i + 1) * p->w / OS_FM_STEPS - x - 1, h, station ? C_MARK : C_FAINT);
    }
    if (at >= 0 && at < OS_FM_STEPS) {
        fill(p, at * p->w / OS_FM_STEPS, 0, 3, p->h, C_RED);
    }
    lv_obj_invalidate(p->obj);
}

/* ------------------------------------------------------------------- radio */

static void claim(bool on)
{
    if (on && !s_claimed) {
        os_chip_claim(OS_CHIP_LORA, ID, false); /* first, so a background holder is already yielding */
    } else if (!on && s_claimed) {
        os_chip_release(OS_CHIP_LORA, ID);
    }
    s_claimed = on;
}

static void radio_play(void)
{
    s_tune_at = 0;
    s_on = true;
    claim(true);
    os_fm_play(g_fm.hz);
}

static void radio_stop(void)
{
    s_tune_at = 0;
    s_on = false;
    os_fm_stop();
    claim(false);
}

static void words_save(void)
{
    if (s_words_new) {
        s_words_new = false;
        fm_store_save_search();
    }
}

/* What the station says stays with it for the next time. */
static void words_keep(void)
{
    fm_station_t *f = fm_found(s_st.freq_hz);
    if (!f || !s_st.name[0]) {
        return;
    }
    char name[FM_NAME_BYTES];
    fm_copy(name, s_st.name, sizeof name);
    if (strcmp(name, f->name) != 0 || (s_st.pty >= 0 && s_st.pty != f->pty)) {
        memcpy(f->name, name, sizeof name);
        f->pty = s_st.pty >= 0 ? s_st.pty : f->pty;
        s_words_new = true;
    }
}

/* ------------------------------------------------------------------ player */

static void arrow(lv_obj_t *parent, const char *glyph, int dir)
{
    lv_obj_t *b =
        icon_button(parent, glyph, &aether_icons_40, OS_ROW_MIN, OS_ROW_MIN, C_BTN, A_STEP, (uint32_t)dir);
    lv_obj_set_style_radius(b, 28, LV_PART_MAIN);
}

static void build_tuner(lv_obj_t *parent, int width)
{
    lv_obj_t *c = card(parent, PAD, 8);
    lv_obj_t *r = row(c, 8);
    arrow(r, AETHER_SYM_CHEVRON_LEFT, -1);
    lv_obj_t *mid = col(r, 0);
    lv_obj_set_flex_grow(mid, 1);
    lv_obj_set_height(mid, 104);
    lv_obj_t *f = row(mid, 8);
    lv_obj_set_flex_align(f, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER);
    s_p.freq = text(f, "", &aether_display_64, C_TEXT);
    lv_obj_t *unit = text(f, "MHz", &aether_font_26, C_DIM);
    lv_obj_set_style_pad_bottom(unit, 8, LV_PART_MAIN);
    lv_obj_t *n = row(mid, 8);
    lv_obj_set_flex_align(n, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    s_p.name = text(n, "", &aether_font_26, C_TEXT);
    lv_label_set_long_mode(s_p.name, LV_LABEL_LONG_DOT);
    lv_obj_set_style_max_width(s_p.name, width - 2 * PAD - 2 * OS_ROW_MIN - 80, LV_PART_MAIN);
    s_p.rds = text(n, "RDS", &aether_font_20, C_DIM);
    arrow(r, AETHER_SYM_CHEVRON, 1);

    lv_obj_t *w = row(c, 12);
    lv_obj_set_height(w, 40);
    lv_obj_set_flex_align(w, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    s_p.chip = plain(w);
    lv_obj_set_size(s_p.chip, LV_SIZE_CONTENT, 36);
    lv_obj_set_style_radius(s_p.chip, 18, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_p.chip, 2, LV_PART_MAIN);
    lv_obj_set_style_border_color(s_p.chip, lv_color_hex(0x2b4a7a), LV_PART_MAIN);
    lv_obj_set_style_pad_hor(s_p.chip, 14, LV_PART_MAIN);
    s_p.chip_l = text(s_p.chip, "", &aether_font_20, 0x9cc0ff);
    lv_obj_center(s_p.chip_l);
    s_p.text = text(w, "", &aether_font_26, 0xb8c2cc);
    lv_obj_set_flex_grow(s_p.text, 1);
    lv_label_set_long_mode(s_p.text, LV_LABEL_LONG_SCROLL_CIRCULAR);

    const int inner = width - 2 * PAD - 4;
    pic_make(&s_p.dial, c, inner, s_wide ? 60 : 136);
    lv_obj_t *names = plain(c);
    lv_obj_set_size(names, inner, DIAL_LABEL);
    for (int i = 0; i < DIAL_N; i++) {
        s_p.mhz[i] = text(names, "", &aether_font_20, C_DIM);
        lv_obj_set_width(s_p.mhz[i], 60);
        lv_obj_set_style_text_align(s_p.mhz[i], LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    }
}

/* How it is received, or why it is not. */
static void fill_signal(void)
{
    lv_obj_t *c = s_p.card;
    lv_obj_clean(c);
    s_p.dot = s_p.title = s_p.level = s_p.unit = s_p.bar = s_p.hint = NULL;
    if (s_p.failed) {
        lv_obj_t *r = row(c, 12);
        text(r, AETHER_SYM_WARNING, &aether_icons_40, C_AMBER);
        lv_obj_t *t = line(r, T(T_FAIL_TITLE), &aether_font_32, C_TEXT);
        lv_obj_set_flex_grow(t, 1);
        para(c, T(T_FAIL_BODY), &aether_font_26, C_DIM);
        wide_button(c, T(T_RETRY), s_wide ? OS_ROW_MIN : OS_TOUCH_COMFY, C_BLUE, A_POWER, 1);
        return;
    }
    lv_obj_t *r = row(c, 12);
    s_p.dot = plain(r);
    lv_obj_set_size(s_p.dot, 20, 20);
    lv_obj_set_style_radius(s_p.dot, 10, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_p.dot, LV_OPA_COVER, LV_PART_MAIN);
    s_p.title = line(r, "", &aether_font_32, C_TEXT);
    lv_obj_set_flex_grow(s_p.title, 1);
    s_p.level = text(r, "", &aether_font_26, C_TEXT);
    s_p.unit = text(r, "dB", &aether_font_20, C_DIM);
    s_p.bar = lv_bar_create(c);
    lv_obj_set_size(s_p.bar, LV_PCT(100), 12);
    lv_bar_set_range(s_p.bar, 0, 100);
    lv_obj_set_style_radius(s_p.bar, 6, LV_PART_MAIN);
    lv_obj_set_style_radius(s_p.bar, 6, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s_p.bar, lv_color_hex(0x232d38), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_p.bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_anim_duration(s_p.bar, 0, LV_PART_MAIN);
    s_p.hint = para(c, "", &aether_font_20, C_DIM);
}

static lv_obj_t *tile(lv_obj_t *row_, uint32_t color, act_t act, uint32_t arg)
{
    lv_obj_t *b = button(row_, color, 28, act, arg);
    lv_obj_set_flex_grow(b, 1);
    lv_obj_set_height(b, 104);
    lv_obj_set_style_pad_hor(b, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(b, 2, LV_PART_MAIN);
    lv_obj_set_flex_align(b, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    return b;
}

static lv_obj_t *centred(lv_obj_t *parent, const char *txt, const lv_font_t *font, uint32_t color)
{
    lv_obj_t *l = line(parent, txt, font, color);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    return l;
}

/* The next of three in a row, on a new row when that one is full. */
static lv_obj_t *next_row(lv_obj_t **r, int i)
{
    if (i % 3 == 0) {
        *r = row(s_p.grid, OS_TOUCH_GAP);
    }
    return *r;
}

/* Changes when the grid has to be built again. */
static int tiles_key(void)
{
    const fm_station_t *f = fm_fav(g_fm.hz);
    return g_fm.favs_n * 100 + (f ? (int)(f - g_fm.favs) + 1 : 0);
}

static void fill_grid(void)
{
    s_p.tiles = tiles_key();
    lv_obj_clean(s_p.grid);
    lv_obj_t *r = NULL;
    int n = 0;
    lv_obj_t *b = tile(next_row(&r, n++), C_BTN, A_LIST, 0);
    text(b, AETHER_SYM_SORT, &aether_icons_40, C_TEXT);
    centred(b, T(T_STATIONS), &aether_font_20, C_TEXT);
    if (!fm_fav(g_fm.hz)) {
        b = tile(next_row(&r, n++), C_BTN, A_SAVE, 0);
        text(b, AETHER_SYM_ADD, &aether_icons_40, C_TEXT);
        centred(b, T(T_SAVE), &aether_font_20, C_TEXT);
    }
    for (int i = 0; i < g_fm.favs_n; i++) {
        const fm_station_t *f = &g_fm.favs[i];
        const bool sel = f->hz == g_fm.hz;
        b = tile(next_row(&r, n++), sel ? C_SEL : C_BTN, A_PLAY, f->hz);
        char s[12];
        freq_text(s, sizeof s, f->hz);
        centred(b, f->name[0] ? f->name : T(T_NO_NAME), &aether_font_26, C_TEXT);
        centred(b, s, &aether_font_20, sel ? 0xb7cdf5 : C_DIM);
        if (sel) {
            lv_obj_scroll_to_view(b, LV_ANIM_OFF);
        }
    }
    while (n % 3) { /* keeps the last row's tiles as wide as the others */
        lv_obj_t *gap = plain(next_row(&r, n++));
        lv_obj_set_flex_grow(gap, 1);
        lv_obj_set_height(gap, 104);
    }
}

static void build_transport(lv_obj_t *parent)
{
    lv_obj_t *r = row(parent, OS_TOUCH_GAP);
    const bool any = g_fm.favs_n + g_fm.found_n > 0;
    lv_obj_t *b =
        icon_button(r, LV_SYMBOL_PREV, &aether_font_32, OS_TOUCH_COMFY, 128, C_BTN, A_JUMP, (uint32_t)-1);
    set_color(lv_obj_get_child(b, 0), any ? C_TEXT : C_FAINT);
    s_p.power = button(r, C_BLUE, 64, A_POWER, 0);
    lv_obj_set_height(s_p.power, 128);
    lv_obj_set_flex_grow(s_p.power, 1);
    lv_obj_set_flex_flow(s_p.power, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(s_p.power, 16, LV_PART_MAIN);
    lv_obj_set_flex_align(s_p.power, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    s_p.power_i = text(s_p.power, "", &aether_font_32, C_TEXT);
    s_p.power_l = text(s_p.power, "", &aether_font_32, C_TEXT);
    b = icon_button(r, LV_SYMBOL_NEXT, &aether_font_32, OS_TOUCH_COMFY, 128, C_BTN, A_JUMP, 1);
    set_color(lv_obj_get_child(b, 0), any ? C_TEXT : C_FAINT);
}

/* The text says something the name does not. */
static bool text_adds(const char *name)
{
    return s_st.text[0] && !strstr(name, s_st.text) && !strstr(s_st.name, s_st.text);
}

static void paint_words(void)
{
    char s[16];
    freq_text(s, sizeof s, g_fm.hz);
    set_text(s_p.freq, s);
    const char *name = name_of(g_fm.hz);
    set_text(s_p.name, name[0] ? name : T(T_NO_NAME));
    set_color(s_p.name, name[0] ? C_TEXT : C_DIM);
    const bool here = s_st.freq_hz == g_fm.hz && s_on;
    lv_obj_set_hidden(s_p.rds, !(here && s_st.name[0] && name == s_st.name));

    int pty = here ? s_st.pty : -1;
    const fm_station_t *f = fm_found(g_fm.hz);
    if (pty < 0 && f) {
        pty = f->pty;
    }
    set_text(s_p.chip_l, pty_text(pty));
    lv_obj_set_hidden(s_p.chip, !pty_text(pty)[0]);
    const bool words = here && text_adds(name);
    set_text(s_p.text, words ? s_st.text : "");
    lv_obj_set_hidden(s_p.text, !words);
}

typedef struct {
    int title, hint;
    uint32_t color;
} say_t;

static say_t say_signal(void)
{
    if (!s_on) {
        return (say_t){T_STOPPED, T_STOPPED_SUB, C_DIM};
    }
    if (s_tune_at || s_st.state != OS_FM_PLAYING || s_st.pilot_db == -127) {
        return (say_t){T_TUNING, -1, C_DIM};
    }
    say_t y = {T_NONE, T_NONE_SUB, C_DIM};
    if (s_st.signal == OS_FM_SIGNAL_GOOD) {
        y = (say_t){T_GOOD, T_GOOD_SUB, C_GREEN};
    } else if (s_st.signal == OS_FM_SIGNAL_WEAK) {
        y = (say_t){T_WEAK, T_WEAK_SUB, C_AMBER};
    }
    if (!s_st.sound) {
        y.hint = T_SPEAKER;
    } else if (s_st.antenna == OS_FM_ANT_INTERNAL && s_st.signal != OS_FM_SIGNAL_GOOD) {
        y.hint = T_ANT;
    }
    return y;
}

static void paint_signal(void)
{
    const bool failed = s_on && s_st.state == OS_FM_FAILED && !s_tune_at;
    if (failed != s_p.failed) {
        s_p.failed = failed;
        fill_signal();
    }
    if (failed) {
        return;
    }
    const say_t y = say_signal();
    const bool live = y.title != T_STOPPED && y.title != T_TUNING;
    set_text(s_p.title, T(y.title));
    lv_obj_set_style_bg_color(s_p.dot, lv_color_hex(y.color), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_p.bar, lv_color_hex(y.color), LV_PART_INDICATOR);
    set_text(s_p.hint, y.hint < 0 ? "" : T(y.hint));
    char s[16] = "";
    int part = 0;
    if (live) {
        snprintf(s, sizeof s, "%d", s_st.pilot_db > 0 ? s_st.pilot_db : 0);
        part = s_st.pilot_db * 100 / 40;
        part = part < 4 ? 4 : part;
    }
    set_text(s_p.level, s);
    lv_obj_set_hidden(s_p.unit, !live);
    lv_bar_set_value(s_p.bar, part > 100 ? 100 : part, LV_ANIM_OFF);
}

static void paint_player(void)
{
    paint_words();
    paint_signal();
    if (s_p.tiles != tiles_key()) {
        fill_grid();
    }
    set_text(s_p.power_i, s_on ? LV_SYMBOL_STOP : LV_SYMBOL_PLAY);
    set_text(s_p.power_l, T(s_on ? T_STOP : T_LISTEN));
    lv_obj_set_style_bg_color(s_p.power, lv_color_hex(s_on ? C_STOP : C_BLUE), LV_PART_MAIN);
}

/* Two columns sideways, one below the other upright. */
static void halves(lv_obj_t **a, lv_obj_t **b, int *width)
{
    const int w = (int)lv_obj_get_width(s_root) - 2 * PAD;
    if (!s_wide) {
        *a = *b = s_root;
        lv_obj_set_flex_flow(s_root, LV_FLEX_FLOW_COLUMN);
        *width = w;
        return;
    }
    lv_obj_set_flex_flow(s_root, LV_FLEX_FLOW_ROW);
    *width = (w - PAD) * 53 / 100;
    *a = col(s_root, GAP);
    lv_obj_set_size(*a, *width, LV_PCT(100));
    *b = col(s_root, GAP);
    lv_obj_set_size(*b, 1, LV_PCT(100));
    lv_obj_set_flex_grow(*b, 1);
}

static void build_player(void)
{
    lv_obj_t *a;
    lv_obj_t *b;
    int width;
    halves(&a, &b, &width);
    build_tuner(a, width);
    s_p.card = card(a, 20, 10);
    s_p.failed = false;
    fill_signal();
    if (s_wide) {
        lv_obj_set_flex_grow(s_p.card, 1);
    }
    s_p.grid = col(b, OS_TOUCH_GAP);
    lv_obj_set_flex_grow(s_p.grid, 1);
    lv_obj_set_scrollable(s_p.grid, true);
    lv_obj_set_scroll_dir(s_p.grid, LV_DIR_VER);
    fill_grid();
    build_transport(b);
    dial_draw();
    paint_player();
}

/* ---------------------------------------------------------------- stations */

/* One to three bars: the same three words as the player's signal. */
static void bars(lv_obj_t *parent, int pilot_db)
{
    int n = 1;
    if (pilot_db >= 20) {
        n = 3;
    } else if (pilot_db >= 15) {
        n = 2;
    }
    lv_obj_t *b = plain(parent);
    lv_obj_set_size(b, 32, 32);
    for (int i = 0; i < 3; i++) {
        lv_obj_t *o = plain(b);
        const int h = 10 + 9 * i;
        uint32_t color = C_EDGE;
        if (i < n) {
            color = n == 1 ? C_AMBER : C_MARK;
        }
        lv_obj_set_size(o, 8, h);
        lv_obj_set_pos(o, 12 * i, 32 - h);
        lv_obj_set_style_radius(o, 2, LV_PART_MAIN);
        lv_obj_set_style_bg_color(o, lv_color_hex(color), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(o, LV_OPA_COVER, LV_PART_MAIN);
    }
}

static void station_row(uint32_t hz)
{
    const fm_station_t *seen = fm_found(hz);
    const fm_station_t *fav = fm_fav(hz);
    const bool sel = !s_scanning && hz == g_fm.hz;
    lv_obj_t *r = button(s_l.list, sel ? C_SEL : C_NONE, sel ? 20 : 0, A_PLAY, hz);
    lv_obj_set_size(r, LV_PCT(100), OS_ROW_MIN);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_left(r, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_column(r, 12, LV_PART_MAIN);
    char s[16];
    freq_text(s, sizeof s, hz);
    lv_obj_set_width(text(r, s, &aether_font_32, C_TEXT), 100);
    lv_obj_t *c = col(r, 2);
    lv_obj_set_flex_grow(c, 1);
    const char *name = name_of(hz);
    line(c, name[0] ? name : T(T_NO_NAME), &aether_font_26, name[0] ? C_TEXT : C_DIM);
    int pty = fav ? fav->pty : -1;
    if (seen && seen->pty > 0) {
        pty = seen->pty;
    }
    if (pty_text(pty)[0]) {
        line(c, pty_text(pty), &aether_font_20, C_DIM);
    }
    if (seen) {
        bars(r, seen->pilot_db);
        snprintf(s, sizeof s, "%d", seen->pilot_db);
        lv_obj_t *l = text(r, s, &aether_font_20, C_DIM);
        lv_obj_set_width(l, 48);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
    }
    lv_obj_t *star = button(r, sel ? C_SEL : C_NONE, 20, A_STAR, hz);
    lv_obj_set_size(star, OS_TOUCH_FLOOR, OS_ROW_MIN);
    lv_obj_center(text(star, AETHER_SYM_STAR, &aether_icons_40, fav ? C_AMBER : 0x5a6673));
}

static void rule(void)
{
    lv_obj_t *o = plain(s_l.list);
    lv_obj_set_size(o, LV_PCT(100), 2);
    lv_obj_set_style_bg_color(o, lv_color_hex(C_EDGE), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, LV_PART_MAIN);
}

static void fill_empty(void)
{
    lv_obj_t *c = col(s_l.list, 12);
    lv_obj_set_flex_align(c, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_ver(c, s_wide ? 24 : 96, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(c, 24, LV_PART_MAIN);
    text(c, AETHER_SYM_SUBGHZ, &aether_icons_40, 0x5a6673);
    lv_obj_t *t = para(c, T(T_EMPTY_TITLE), &aether_font_32, C_TEXT);
    lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    t = para(c, T(s_st.antenna == OS_FM_ANT_INTERNAL ? T_ANT : T_EMPTY_BODY), &aether_font_26, C_DIM);
    lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
}

static void fill_list(void)
{
    const int32_t y = lv_obj_get_scroll_y(s_l.list);
    lv_obj_clean(s_l.list);
    s_l.found = g_fm.found_n;
    if (!s_scanning && g_fm.favs_n) {
        text(s_l.list, T(T_FAVS), &aether_font_20, C_DIM);
        for (int i = 0; i < g_fm.favs_n; i++) {
            station_row(g_fm.favs[i].hz);
            rule();
        }
    }
    bool head = s_scanning;
    for (int i = 0; i < g_fm.found_n; i++) {
        if (!s_scanning && fm_fav(g_fm.found[i].hz)) {
            continue;
        }
        if (!head) {
            head = true;
            lv_obj_t *l = text(s_l.list, T(T_FOUND), &aether_font_20, C_DIM);
            lv_obj_set_style_pad_top(l, 12, LV_PART_MAIN);
        }
        station_row(g_fm.found[i].hz);
        rule();
    }
    if (!s_scanning && !g_fm.found_n && g_fm.when != -1) {
        fill_empty();
    }
    lv_obj_update_layout(s_l.list);
    lv_obj_scroll_to_y(s_l.list, y, LV_ANIM_OFF);
}

static void build_graph(lv_obj_t *parent, int width)
{
    lv_obj_t *c = card(parent, PAD, 6);
    const int inner = width - 2 * PAD - 4;
    pic_make(&s_l.graph, c, inner, s_wide ? 96 : 120);
    lv_obj_t *names = plain(c);
    lv_obj_set_size(names, inner, 24);
    for (int mhz = 88; mhz <= 108; mhz += 4) {
        char s[8];
        snprintf(s, sizeof s, "%d", mhz);
        lv_obj_t *l = text(names, s, &aether_font_20, C_DIM);
        lv_obj_set_width(l, 60);
        lv_obj_set_style_text_align(l, mhz == 108 ? LV_TEXT_ALIGN_RIGHT : LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
        const int x = (mhz * 10 - 875) * inner / OS_FM_STEPS - 30;
        lv_obj_set_pos(l, LV_CLAMP(0, x, inner - 60), 0);
        if (mhz == 88) {
            lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_LEFT, LV_PART_MAIN);
        }
    }
    graph_draw(s_scanning ? s_st.scan_step : -1);
}

static void build_stations(void)
{
    lv_obj_t *a;
    lv_obj_t *b;
    int width;
    halves(&a, &b, &width);
    lv_obj_t *h = row(a, 12);
    lv_obj_t *t = line(h, T(s_scanning ? T_SCANNING : T_STATIONS), &aether_font_32, C_TEXT);
    lv_obj_set_flex_grow(t, 1);
    lv_obj_t *go = button(h, s_scanning ? C_BTN : C_BLUE, OS_ROW_MIN / 2, A_SEARCH, 0);
    lv_obj_set_size(go, LV_SIZE_CONTENT, OS_ROW_MIN);
    lv_obj_set_style_pad_hor(go, 36, LV_PART_MAIN);
    lv_obj_set_flex_flow(go, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(go, 12, LV_PART_MAIN);
    lv_obj_set_flex_align(go, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    if (!s_scanning) {
        text(go, AETHER_SYM_SEARCH, &aether_icons_40, C_TEXT);
    }
    text(go, T(s_scanning ? T_CANCEL : T_SEARCH), &aether_font_26, C_TEXT);

    if (s_scanning || g_fm.when != -1) {
        build_graph(a, width);
    }
    if (s_scanning) {
        lv_obj_t *r = row(a, 12);
        s_l.at = line(r, "", &aether_font_26, C_TEXT);
        lv_obj_set_flex_grow(s_l.at, 1);
        s_l.count = text(r, "", &aether_font_20, C_DIM);
        para(a, T(T_SCAN_NOTE), &aether_font_20, C_DIM);
    } else if (g_fm.when > 0) {
        char when[48];
        char s[256];
        os_time_stamp(g_fm.when, when, sizeof when);
        snprintf(s, sizeof s, T(T_SEARCHED), when);
        para(a, s, &aether_font_20, C_DIM);
    }
    s_l.list = col(b, 0);
    lv_obj_set_flex_grow(s_l.list, 1);
    lv_obj_set_scrollable(s_l.list, true);
    lv_obj_set_scroll_dir(s_l.list, LV_DIR_VER);
    fill_list();
}

/* ------------------------------------------------------------------ search */

static void found_read(void)
{
    g_fm.found_n = 0;
    for (int i = 0; i < s_st.found && i < OS_FM_FOUND_MAX; i++) {
        os_fm_station_t o = {.size = sizeof o};
        if (!os_fm_found(i, &o)) {
            break;
        }
        fm_station_t *f = &g_fm.found[g_fm.found_n++];
        *f = (fm_station_t){.hz = o.freq_hz, .pty = o.pty, .pilot_db = o.pilot_db};
        fm_copy(f->name, o.name, sizeof f->name);
    }
    os_fm_levels(g_fm.levels, OS_FM_STEPS);
}

static void search_start(void)
{
    s_tune_at = 0;
    claim(true);
    s_scanning = os_fm_scan();
    if (s_scanning) {
        s_l.named = 0;
        g_fm.found_n = 0;
        memset(g_fm.levels, -127, sizeof g_fm.levels);
    }
}

/* Over, and the sound comes back. One cut short before the end of the band
 * leaves the search before it as it was, if there was one. */
static void search_end(void)
{
    os_fm_status(&s_st);
    found_read();
    s_scanning = false;
    if (s_st.scan_step == OS_FM_STEPS || !fm_store_load_search()) {
        g_fm.when = os_time_is_set() ? os_time_now() : 0;
        fm_store_save_search();
    }
    if (s_on) {
        radio_play();
    } else {
        radio_stop();
    }
}

static void tick_search(void)
{
    if (s_st.state != OS_FM_SCANNING) {
        const bool failed = s_st.state == OS_FM_FAILED;
        if (failed) { /* keep the last good search; the player says why */
            fm_store_load_search();
            s_scanning = false;
            s_on = true;
            s_view = V_PLAYER;
        } else {
            search_end();
        }
        render();
        return;
    }
    char s[64];
    if (s_st.scan_step < OS_FM_STEPS) {
        char f[12];
        freq_text(f, sizeof f, s_st.freq_hz);
        snprintf(s, sizeof s, "%s MHz", f);
    } else {
        snprintf(
            s, sizeof s, T(T_NAMES), s_st.named + 1 > s_st.found ? s_st.found : s_st.named + 1, s_st.found);
    }
    set_text(s_l.at, s);
    snprintf(s, sizeof s, T(T_N_FOUND), s_st.found);
    set_text(s_l.count, s);
    const bool more = s_st.found != g_fm.found_n || s_st.named != s_l.named;
    found_read();
    s_l.named = s_st.named;
    graph_draw(s_st.scan_step);
    if (more) {
        fill_list();
    }
}

/* ----------------------------------------------------------------- dialogs */

static void field_gone(lv_event_t *ev)
{
    (void)ev;
    s_field = NULL;
}

static void field_cb(lv_event_t *ev);

static void two_buttons(lv_obj_t *c, const char *no, const char *yes, act_t act, uint32_t arg)
{
    lv_obj_t *r = row(c, OS_TOUCH_GAP);
    lv_obj_t *b = wide_button(r, no, OS_ROW_MIN, 0x2a323c, A_CLOSE, 0);
    lv_obj_set_flex_grow(b, 1);
    b = wide_button(r, yes, OS_ROW_MIN, C_BLUE, act, arg);
    lv_obj_set_flex_grow(b, 1);
}

static void open_save(uint32_t hz)
{
    lv_obj_t *c = os_modal_open(OS_MODAL_CENTRE);
    lv_obj_set_style_pad_row(c, 16, LV_PART_MAIN);
    char s[96];
    if (g_fm.favs_n == FM_FAVS_MAX) {
        snprintf(s, sizeof s, T(T_SAVE_FULL), FM_FAVS_MAX);
        para(c, s, &aether_font_26, C_TEXT);
        wide_button(c, T(T_NOTICE_OK), OS_ROW_MIN, C_BLUE, A_CLOSE, 0);
        return;
    }
    char f[12];
    freq_text(f, sizeof f, hz);
    snprintf(s, sizeof s, T(T_SAVE_AT), f);
    para(c, s, &aether_font_32, C_TEXT);
    char name[FM_NAME_BYTES];
    fm_copy(name, name_of(hz), sizeof name);
    para(c, T(name[0] ? T_SAVE_RDS : T_SAVE_OWN), &aether_font_20, C_DIM);
    s_field = lv_textarea_create(c);
    lv_textarea_set_one_line(s_field, true);
    lv_textarea_set_max_length(s_field, 20);
    lv_obj_set_width(s_field, LV_PCT(100));
    lv_obj_set_style_text_font(s_field, &aether_font_26, LV_PART_MAIN);
    lv_obj_set_height(s_field, OS_ROW_MIN);
    lv_obj_set_style_pad_hor(s_field, 20, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(s_field, 26, LV_PART_MAIN);
    lv_obj_set_style_radius(s_field, 12, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_field, 3, LV_PART_MAIN);
    lv_obj_set_style_border_color(s_field, lv_color_hex(C_BLUE), LV_PART_MAIN);
    lv_textarea_set_text(s_field, name);
    os_input_bind(s_field);
    os_input_set_autocap(s_field, true);
    lv_obj_add_event_cb(s_field, field_cb, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(s_field, field_gone, LV_EVENT_DELETE, NULL);
    s_save_hz = hz;
    two_buttons(c, T(T_CANCEL), T(T_SAVE), A_STORE, 0);
}

static void close_modal(void)
{
    os_input_hide();
    if (os_modal_is_open()) {
        os_modal_close();
    }
}

static void store_field(void)
{
    if (!s_field) {
        return;
    }
    char name[FM_NAME_BYTES];
    const char *t = lv_textarea_get_text(s_field);
    while (*t == ' ') {
        t++;
    }
    fm_copy(name, t, sizeof name);
    const fm_station_t *f = fm_found(s_save_hz);
    int16_t pty = f ? f->pty : -1;
    if (s_st.freq_hz == s_save_hz && s_st.pty >= 0) {
        pty = s_st.pty;
    }
    fm_fav_put(s_save_hz, name, pty);
    close_modal();
    render();
}

static void store_async(void *arg)
{
    (void)arg;
    store_field();
}

/* The keyboard's OK: not from inside its own event, which deletes the field. */
static void field_cb(lv_event_t *ev)
{
    (void)ev;
    lv_async_call(store_async, NULL);
}

static void open_notice(void)
{
    lv_obj_t *c = os_modal_open(OS_MODAL_CENTRE);
    lv_obj_set_style_pad_row(c, 16, LV_PART_MAIN);
    para(c, T(T_NOTICE_TITLE), &aether_font_32, C_TEXT);
    const lv_font_t *font = s_wide ? &aether_font_20 : &aether_font_26;
    para(c, T(T_NOTICE_BODY), font, C_TEXT);
    para(c, T(s_st.antenna == OS_FM_ANT_FIXED ? T_NOTICE_ANT_FIXED : T_NOTICE_ANT), font, C_TEXT);
    wide_button(c, T(T_NOTICE_OK), s_wide ? OS_ROW_MIN : OS_TOUCH_COMFY, C_BLUE, A_NOTICE, 0);
}

/* ----------------------------------------------------------------- actions */

static void tune_to(uint32_t hz)
{
    g_fm.hz = hz;
    dial_draw();
}

static void act_step(int dir)
{
    if (dir < 0) {
        tune_to(g_fm.hz <= OS_FM_MIN_HZ ? OS_FM_MAX_HZ : g_fm.hz - OS_FM_STEP_HZ);
    } else {
        tune_to(g_fm.hz >= OS_FM_MAX_HZ ? OS_FM_MIN_HZ : g_fm.hz + OS_FM_STEP_HZ);
    }
    s_tune_at = s_on ? (lv_tick_get() | 1) : 0;
    paint_player();
}

/* The next station known that way, round the ends of the band. */
static void act_jump(int dir)
{
    uint32_t best = 0;
    uint32_t end = 0;
    for (int i = 0; i < g_fm.favs_n + g_fm.found_n; i++) {
        const uint32_t hz = i < g_fm.favs_n ? g_fm.favs[i].hz : g_fm.found[i - g_fm.favs_n].hz;
        if (dir > 0) {
            best = hz > g_fm.hz && (!best || hz < best) ? hz : best;
            end = !end || hz < end ? hz : end;
        } else {
            best = hz < g_fm.hz && hz > best ? hz : best;
            end = hz > end ? hz : end;
        }
    }
    if (!best) {
        best = end;
    }
    if (best) {
        tune_to(best);
        radio_play();
        paint_player();
    }
}

static void act_star(uint32_t hz)
{
    if (fm_fav(hz)) {
        fm_fav_remove(hz);
        fill_list();
    } else {
        open_save(hz);
    }
}

static void act_search(void)
{
    if (s_scanning) {
        os_fm_stop();
        search_end();
    } else {
        words_save();
        search_start();
    }
    render();
}

static void act_notice(void)
{
    g_fm.notice_seen = true;
    fm_store_save_state();
    close_modal();
    s_view = V_STATIONS; /* nothing to listen to yet: find it */
    s_on = true;
    search_start();
    render();
}

typedef struct {
    act_t act;
    uint32_t arg;
} todo_t;

static todo_t s_todo;

/* After the event: most of these delete the button that was pressed. */
static void act_async(void *arg)
{
    (void)arg;
    if (!s_root) {
        return;
    }
    const todo_t d = s_todo;
    switch (d.act) {
    case A_JUMP:
        act_jump((int)d.arg);
        break;
    case A_POWER:
        if (s_on && !d.arg) {
            radio_stop();
        } else {
            radio_play();
        }
        os_fm_status(&s_st);
        paint_player();
        break;
    case A_LIST:
        s_view = V_STATIONS;
        if (g_fm.when == -1) {
            search_start();
        }
        render();
        break;
    case A_SAVE:
        open_save(g_fm.hz);
        break;
    case A_PLAY:
        if (s_scanning) { /* heard enough: this one */
            os_fm_stop();
            s_on = false;
            search_end();
        }
        g_fm.hz = d.arg;
        radio_play();
        render();
        break;
    case A_STAR:
        if (!s_scanning) {
            act_star(d.arg);
        }
        break;
    case A_SEARCH:
        act_search();
        break;
    case A_STORE:
        store_field();
        break;
    case A_NOTICE:
        act_notice();
        break;
    default:
        close_modal();
        break;
    }
}

static void act_cb(lv_event_t *ev)
{
    const act_t act = (act_t)(uintptr_t)lv_event_get_user_data(ev);
    const uint32_t arg = (uint32_t)(uintptr_t)lv_obj_get_user_data(lv_event_get_target_obj(ev));
    if (act == A_STEP) {
        if (lv_event_get_code(ev) == LV_EVENT_SHORT_CLICKED) {
            os_haptic_click();
        }
        act_step((int)arg);
        return;
    }
    os_haptic_click();
    s_todo = (todo_t){act, arg};
    lv_async_call(act_async, NULL);
}

/* --------------------------------------------------------------- lifecycle */

static void render(void)
{
    pic_free(&s_p.dial);
    pic_free(&s_l.graph);
    lv_obj_clean(s_root);
    memset(&s_p, 0, sizeof s_p);
    const int named = s_l.named;
    memset(&s_l, 0, sizeof s_l);
    s_l.named = named;
    if (s_view == V_PLAYER) {
        build_player();
    } else {
        build_stations();
    }
}

static void tick(lv_timer_t *t)
{
    (void)t;
    s_st.size = sizeof s_st;
    os_fm_status(&s_st);
    if (s_scanning) {
        tick_search();
        return;
    }
    if (s_tune_at && lv_tick_elaps(s_tune_at) >= TUNE_MS) {
        radio_play();
        return;
    }
    const bool learnt = s_words_new;
    words_keep();
    if (s_view == V_PLAYER) {
        paint_player();
    } else if (s_words_new && !learnt && !os_modal_is_open()) {
        fill_list();
    }
}

static void resize_async(void *arg)
{
    (void)arg;
    if (!s_root) {
        return;
    }
    const bool wide = lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL);
    if (wide == s_wide) {
        return; /* the keyboard came or went */
    }
    s_wide = wide;
    close_modal();
    render();
    if (!g_fm.notice_seen) {
        open_notice();
    }
}

static void resize_cb(lv_event_t *ev)
{
    (void)ev;
    lv_async_call(resize_async, NULL);
}

static void on_create(lv_obj_t *root)
{
    s_root = root;
    s_wide = lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL);
    s_view = V_PLAYER;
    s_on = s_scanning = s_claimed = s_words_new = false;
    s_tune_at = 0;
    fm_store_load();
    s_st = (os_fm_status_t){.size = sizeof s_st};
    os_fm_status(&s_st);

    lv_obj_set_style_bg_color(root, lv_color_hex(C_BG), LV_PART_MAIN);
    lv_obj_set_style_pad_all(root, PAD, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, GAP, LV_PART_MAIN);
    lv_obj_set_style_pad_column(root, PAD, LV_PART_MAIN);
    lv_obj_set_scrollable(root, false);
    lv_obj_add_event_cb(root, resize_cb, LV_EVENT_SIZE_CHANGED, NULL);
    lv_obj_update_layout(root);
    if (g_fm.notice_seen) {
        radio_play();
    }
    render();
    if (!g_fm.notice_seen) {
        open_notice();
    }
    s_tick = lv_timer_create(tick, TICK_MS, NULL);
}

static bool on_back(void)
{
    if (s_view == V_PLAYER) {
        return false;
    }
    if (s_scanning) {
        os_fm_stop();
        search_end();
    }
    s_view = V_PLAYER;
    render();
    return true;
}

static void on_destroy(void)
{
    if (s_tick) {
        lv_timer_delete(s_tick);
        s_tick = NULL;
    }
    close_modal();
    if (s_scanning) {
        os_fm_stop();
        s_on = false;
        search_end();
    }
    radio_stop();
    words_save();
    fm_store_save_state();
    lv_obj_clean(s_root);
    pic_free(&s_p.dial);
    pic_free(&s_l.graph);
    s_root = NULL;
    memset(&s_p, 0, sizeof s_p);
    memset(&s_l, 0, sizeof s_l);
}

/* Its name, icon, colour and what it needs (requires: fm) are in
 * apps/fm/manifest.json. */
static const aether_app_t FM_APP = {
    .api = AETHER_API,
    .on_create = on_create,
    .on_destroy = on_destroy,
    .on_back = on_back,
};
AETHER_APP(FM_APP)
