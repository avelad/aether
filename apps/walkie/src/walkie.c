/*
 * Walkie Talkie — PMR446 on the LoRa radio, talking to ordinary analogue
 * hand-helds (docs/apps/WALKIE.md). An external app: it is built from
 * apps/walkie/ and loaded from the microSD (docs/apps/EXTERNAL-APPS.md).
 *
 * This file is the screen and the settings. Everything that touches the radio
 * or the audio path is walkie_radio.c, which owns its tasks; this side reads
 * walkie_radio_status() from an lv_timer and tells it what the person asked.
 *
 * The talk button is the one control that must not wait: it keys the radio on
 * PRESSED and releases it on RELEASED or PRESS_LOST, so a finger sliding off
 * the button ends the transmission instead of leaving the carrier up.
 */
#include <stdio.h>
#include <string.h>

#include "aether/app.h"
#include "aether_font.h"
#include "aether_icons.h"
#include "board.h"
#include "board_walkie.h"
#include "lvgl.h"
#include "nvs.h"
#include "os_appdata.h"
#include "os_audio.h"
#include "os_core.h"
#include "os_haptic.h"
#include "os_i18n.h"
#include "os_metrics.h"
#include "os_modal.h"
#include "os_power.h"
#include "walkie_engine.h"
#include "walkie_radio.h"

#include "walkie_i18n_T.inc"

static const char *T(int id)
{
    const char *s = T_STR[os_i18n_lang()][id];
    return s ? s : T_STR[OS_LANG_EN][id];
}

#define C_BG    0x0e1116
#define C_CARD  0x101821
#define C_EDGE  0x1c2733
#define C_BLUE  0x186def
#define C_GREEN 0x31d35a
#define C_RED   0xff453a
#define C_AMBER 0xffb020
#define C_DIM   0x7d8896
#define C_TEXT  0xe6edf3
#define C_TRACK 0x26303c

/* The deviation and level bars span this many dB. */
#define BAR_DB 40

/* ------------------------------------------------------------------ state */

static walkie_cfg_t s_cfg;
static bool s_latch;       /* talk button: tap on / tap off, not hold        */
static bool s_notice_ok;   /* the one-time regulatory notice was accepted    */
static bool s_radio_on;
static bool s_latched;     /* latch mode, key currently down                 */
static bool s_down;        /* hold mode, finger currently on the button      */
static bool s_wide;
static lv_obj_t *s_root;
static lv_timer_t *s_tick;

/* The face. All of these are rebuilt together, so all are cleared together. */
static lv_obj_t *s_chan_num, *s_chan_freq, *s_code_val, *s_sq_val;
static lv_obj_t *s_dot, *s_name, *s_big, *s_unit, *s_sub, *s_foot, *s_bar;
static lv_obj_t *s_vol_val, *s_ptt, *s_ptt_title, *s_ptt_sub;
static lv_obj_t *s_heard_lbl;          /* the "heard now" row of the code sheet */

static const int TIMEOUTS[] = {0, 30, 60, 180};
static const int SQUELCHES[] = {0, 3, 5, 8};

/* --------------------------------------------------------------- settings */

/* The settings file on the card (os_appdata.h): a version byte and one byte
 * a field, the timeout in two (little-endian). A file of another version is
 * ignored and the defaults stand. */
#define SETTINGS_FILE    "settings"
#define SETTINGS_VERSION 1
#define SETTINGS_LEN     11

static const char *const NVS_KEYS[] = {"ch", "ctcss", "sq", "pwr", "tmo", "roger", "latch", "notice"};

static void settings_defaults(void)
{
    s_cfg.channel = 1;
    s_cfg.ctcss = 0;
    s_cfg.squelch = 3;
    s_cfg.power = 0;
    s_cfg.timeout_s = 60;
    s_cfg.roger = false;
    s_latch = false;
    s_notice_ok = false;
}

/* Each value is range-checked wherever it came from: a file someone edited,
 * or an NVS key an older Walkie wrote. */
static void settings_set(int key, int32_t v)
{
    switch (key) {
    case 0:
        if (v >= 1 && v <= WALKIE_CHANNELS) {
            s_cfg.channel = (int)v;
        }
        break;
    case 1:
        if (v >= 0 && v <= WALKIE_CTCSS_TONES) {
            s_cfg.ctcss = (int)v;
        }
        break;
    case 2:
        if (v >= 0 && v <= 9) {
            s_cfg.squelch = (int)v;
        }
        break;
    case 3:
        if (v >= 0 && v <= 2) {
            s_cfg.power = (int)v;
        }
        break;
    case 4:
        if (v >= 0 && v <= 600) {
            s_cfg.timeout_s = (int)v;
        }
        break;
    case 5:
        s_cfg.roger = v != 0;
        break;
    case 6:
        s_latch = v != 0;
        break;
    case 7:
        s_notice_ok = v != 0;
        break;
    default:
        break;
    }
}

static void settings_save(void)
{
    const uint8_t b[SETTINGS_LEN] = {
        SETTINGS_VERSION,
        (uint8_t)s_cfg.channel,
        (uint8_t)s_cfg.ctcss,
        (uint8_t)s_cfg.squelch,
        (uint8_t)s_cfg.power,
        (uint8_t)(s_cfg.timeout_s & 0xff),
        (uint8_t)(s_cfg.timeout_s >> 8),
        (uint8_t)s_cfg.roger,
        (uint8_t)s_latch,
        (uint8_t)s_notice_ok,
        0,
    };
    os_appdata_write(SETTINGS_FILE, b, sizeof b);
}

/* Walkie 1.0 kept its settings in NVS namespace "walkie". Read once, moved to
 * the card, and erased only after the file is written. True when there were
 * any. */
static bool settings_from_nvs(void)
{
    nvs_handle_t h;
    if (nvs_open("walkie", NVS_READWRITE, &h) != ESP_OK) {
        return false;
    }
    bool any = false;
    for (int i = 0; i < (int)(sizeof NVS_KEYS / sizeof *NVS_KEYS); i++) {
        int32_t v;
        if (nvs_get_i32(h, NVS_KEYS[i], &v) == ESP_OK) {
            settings_set(i, v);
            any = true;
        }
    }
    if (any) {
        settings_save();
        uint8_t check[SETTINGS_LEN];
        if (os_appdata_read(SETTINGS_FILE, check, sizeof check) == SETTINGS_LEN) {
            for (int i = 0; i < (int)(sizeof NVS_KEYS / sizeof *NVS_KEYS); i++) {
                nvs_erase_key(h, NVS_KEYS[i]);
            }
            nvs_commit(h);
        }
    }
    nvs_close(h);
    return any;
}

static void settings_load(void)
{
    settings_defaults();
    uint8_t b[SETTINGS_LEN];
    if (os_appdata_read(SETTINGS_FILE, b, sizeof b) == SETTINGS_LEN && b[0] == SETTINGS_VERSION) {
        for (int i = 0; i < 4; i++) {
            settings_set(i, b[1 + i]);
        }
        settings_set(4, b[5] | (b[6] << 8));
        for (int i = 5; i < 8; i++) {
            settings_set(i, b[2 + i]);
        }
        return;
    }
    settings_from_nvs();
}

/* ----------------------------------------------------------------- strings */

static void code_text(char *out, size_t n, int ctcss)
{
    if (ctcss <= 0) {
        snprintf(out, n, "%s", T(T_CODE_NONE));
        return;
    }
    const int d = walkie_ctcss_dhz(ctcss);
    snprintf(out, n, "CTCSS %02d · %d.%d Hz", ctcss, d / 10, d % 10);
}

static void freq_text(char *out, size_t n, int channel)
{
    const uint32_t hz = walkie_channel_hz(channel);
    snprintf(out, n, "%u.%05u", (unsigned)(hz / 1000000u), (unsigned)((hz % 1000000u) / 10u));
}

static const char *sq_label(int sq)
{
    if (sq == 0) {
        return T(T_MONITOR);
    }
    if (sq <= 3) {
        return T(T_LOW);
    }
    if (sq <= 5) {
        return T(T_MEDIUM);
    }
    return T(T_HIGH);
}

/* ------------------------------------------------------------------ widgets */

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

static lv_obj_t *card_make(lv_obj_t *parent)
{
    lv_obj_t *o = plain(parent);
    lv_obj_set_style_bg_color(o, lv_color_hex(C_CARD), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(o, 2, LV_PART_MAIN);
    lv_obj_set_style_border_color(o, lv_color_hex(C_EDGE), LV_PART_MAIN);
    lv_obj_set_style_radius(o, 28, LV_PART_MAIN);
    lv_obj_set_style_pad_all(o, 16, LV_PART_MAIN);
    return o;
}

static lv_obj_t *label(lv_obj_t *parent, const char *txt, const lv_font_t *font, uint32_t col)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_font(l, font, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, lv_color_hex(col), LV_PART_MAIN);
    return l;
}

static lv_obj_t *button(lv_obj_t *parent, uint32_t bg, int radius)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_style_bg_color(b, lv_color_hex(bg), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(b, radius, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_set_style_border_width(b, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(b, 0, LV_PART_MAIN);
    return b;
}

static void column(lv_obj_t *o, int gap)
{
    lv_obj_set_flex_flow(o, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(o, gap, LV_PART_MAIN);
}

static void row(lv_obj_t *o, int gap, lv_flex_align_t cross)
{
    lv_obj_set_flex_flow(o, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(o, gap, LV_PART_MAIN);
    lv_obj_set_flex_align(o, LV_FLEX_ALIGN_START, cross, cross);
}

/* ------------------------------------------------------------- radio glue */

static void radio_start(void)
{
    if (s_radio_on) {
        return;
    }
    /* Claimed first, so a background holder (ADS-B) is already giving the
     * radio back when the receiver asks for it (os_svc.h). */
    os_chip_claim(OS_CHIP_LORA, "walkie", false);
    s_radio_on = walkie_radio_open(&s_cfg);
}

static void radio_apply(void)
{
    if (s_radio_on) {
        walkie_radio_configure(&s_cfg);
    }
}

static void ptt(bool down)
{
    if (!s_radio_on) {
        return;
    }
    walkie_radio_ptt(down);
}

/* --------------------------------------------------------------- the face */

static void face_values(void)
{
    char t[64];
    if (s_chan_num) {
        snprintf(t, sizeof t, "%d", s_cfg.channel);
        lv_label_set_text(s_chan_num, t);
    }
    if (s_chan_freq) {
        char f[16];
        freq_text(f, sizeof f, s_cfg.channel);
        snprintf(t, sizeof t, "%s MHz", f);
        lv_label_set_text(s_chan_freq, t);
    }
    if (s_code_val) {
        code_text(t, sizeof t, s_cfg.ctcss);
        lv_label_set_text(s_code_val, t);
    }
    if (s_sq_val) {
        lv_label_set_text(s_sq_val, sq_label(s_cfg.squelch));
    }
}

static void channel_set(int ch)
{
    if (ch < 1) {
        ch = WALKIE_CHANNELS;
    }
    if (ch > WALKIE_CHANNELS) {
        ch = 1;
    }
    if (ch == s_cfg.channel) {
        return;
    }
    s_cfg.channel = ch;
    radio_apply();
    face_values();
}

static void step_cb(lv_event_t *ev)
{
    channel_set(s_cfg.channel + (int)(intptr_t)lv_event_get_user_data(ev));
    os_haptic_click();
}

/* ----------------------------------------------------------------- sheets */

static void sheet_title(lv_obj_t *card, const char *txt)
{
    lv_obj_t *l = label(card, txt, &aether_font_32, C_TEXT);
    lv_obj_set_style_pad_bottom(l, 8, LV_PART_MAIN);
}

static void chan_pick_cb(lv_event_t *ev)
{
    channel_set((int)(intptr_t)lv_event_get_user_data(ev));
    os_modal_close();
}

static void channel_open(lv_event_t *ev)
{
    (void)ev;
    lv_obj_t *card = os_modal_open(OS_MODAL_SHEET);
    sheet_title(card, T(T_CHANNEL));

    const int cols = s_wide ? 8 : 4;
    const int rows = WALKIE_CHANNELS / cols;
    static int32_t col_dsc[9];
    static int32_t row_dsc[5];
    for (int i = 0; i < cols; i++) {
        col_dsc[i] = LV_GRID_FR(1);
    }
    col_dsc[cols] = LV_GRID_TEMPLATE_LAST;
    for (int i = 0; i < rows; i++) {
        row_dsc[i] = 96;
    }
    row_dsc[rows] = LV_GRID_TEMPLATE_LAST;

    lv_obj_t *grid = plain(card);
    lv_obj_set_width(grid, LV_PCT(100));
    lv_obj_set_height(grid, LV_SIZE_CONTENT);
    lv_obj_set_layout(grid, LV_LAYOUT_GRID);
    lv_obj_set_grid_dsc_array(grid, col_dsc, row_dsc);
    lv_obj_set_style_pad_column(grid, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_row(grid, 10, LV_PART_MAIN);

    for (int n = 1; n <= WALKIE_CHANNELS; n++) {
        const bool sel = n == s_cfg.channel;
        lv_obj_t *b = button(grid, sel ? C_BLUE : C_CARD, 28);
        lv_obj_set_grid_cell(
            b, LV_GRID_ALIGN_STRETCH, (n - 1) % cols, 1, LV_GRID_ALIGN_STRETCH, (n - 1) / cols, 1);
        lv_obj_set_flex_flow(b, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(b, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        char t[16];
        snprintf(t, sizeof t, "%d", n);
        label(b, t, &aether_font_32, 0xffffff);
        freq_text(t, sizeof t, n);
        label(b, t, &aether_font_16, sel ? 0xd8e4fb : C_DIM);
        lv_obj_add_event_cb(b, chan_pick_cb, LV_EVENT_CLICKED, (void *)(intptr_t)n);
    }
    label(card, T(T_CH_FOOT), &aether_font_20, C_DIM);
}

static void code_pick_cb(lv_event_t *ev)
{
    int n = (int)(intptr_t)lv_event_get_user_data(ev);
    if (n < 0) {   /* "Use it": the tone on the channel right now */
        walkie_status_t st;
        walkie_radio_status(&st);
        if (st.heard <= 0) {
            return;
        }
        n = st.heard;
    }
    s_cfg.ctcss = n;
    radio_apply();
    face_values();
    os_modal_close();
}

static void heard_gone(lv_event_t *ev)
{
    (void)ev;
    s_heard_lbl = NULL;
}

static void code_open(lv_event_t *ev)
{
    (void)ev;
    lv_obj_t *card = os_modal_open(OS_MODAL_SHEET);
    sheet_title(card, T(T_CODE));

    /* The tone on the channel now, with a button to take it: the way to find
     * out which code the other hand-set is sending. */
    lv_obj_t *hr = card_make(card);
    lv_obj_set_width(hr, LV_PCT(100));
    lv_obj_set_height(hr, 96);
    lv_obj_set_style_pad_all(hr, 12, LV_PART_MAIN);
    row(hr, 12, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *col = plain(hr);
    lv_obj_set_flex_grow(col, 1);
    lv_obj_set_height(col, LV_SIZE_CONTENT);
    column(col, 2);
    label(col, T(T_HEARD), &aether_font_20, C_DIM);
    s_heard_lbl = label(col, "–", &aether_font_26, C_GREEN);
    lv_obj_add_event_cb(hr, heard_gone, LV_EVENT_DELETE, NULL);
    lv_obj_t *use = button(hr, 0x16202b, 38);
    lv_obj_set_size(use, 170, 72);
    lv_obj_t *ul = label(use, T(T_USE_IT), &aether_font_26, C_TEXT);
    lv_obj_center(ul);
    lv_obj_add_event_cb(use, code_pick_cb, LV_EVENT_CLICKED, (void *)(intptr_t)-1);

    lv_obj_t *list = plain(card);
    lv_obj_set_width(list, LV_PCT(100));
    lv_obj_set_height(list, s_wide ? 200 : 480);
    lv_obj_set_scrollable(list, true);
    lv_obj_set_scroll_dir(list, LV_DIR_VER);
    column(list, 6);

    for (int n = 0; n <= WALKIE_CTCSS_TONES; n++) {
        const bool sel = n == s_cfg.ctcss;
        lv_obj_t *b = button(list, sel ? 0x12306a : C_CARD, 24);
        lv_obj_set_width(b, LV_PCT(100));
        lv_obj_set_height(b, 88);
        row(b, 16, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_hor(b, 24, LV_PART_MAIN);
        char t[32];
        if (n == 0) {
            label(b, T(T_OFF), &aether_font_26, C_TEXT);
        } else {
            const int d = walkie_ctcss_dhz(n);
            snprintf(t, sizeof t, "%02d", n);
            label(b, t, &aether_font_26, C_TEXT);
            snprintf(t, sizeof t, "%d.%d Hz", d / 10, d % 10);
            label(b, t, &aether_font_26, sel ? C_TEXT : C_DIM);
        }
        if (sel) {
            lv_obj_t *sp = plain(b);
            lv_obj_set_flex_grow(sp, 1);
            lv_obj_set_height(sp, 1);
            label(b, AETHER_SYM_CHECK, &aether_icons_28, C_BLUE);
        }
        lv_obj_add_event_cb(b, code_pick_cb, LV_EVENT_CLICKED, (void *)(intptr_t)n);
        if (sel) {
            lv_obj_scroll_to_view(b, LV_ANIM_OFF);
        }
    }
    label(card, T(T_CODE_FOOT), &aether_font_20, C_DIM);
}

/* The options sheet: one row of chips per setting, the way Espectro does it. */
enum {
    G_POWER,
    G_SQUELCH,
    G_TALK,
    G_ROGER,
    G_TIMEOUT
};
#define CHIPS_MAX 24
static struct {
    lv_obj_t *obj;
    uint8_t grp;
    int val;
} s_chips[CHIPS_MAX];
static int s_nchips;

static bool chip_on(uint8_t grp, int val)
{
    switch (grp) {
    case G_POWER:
        return s_cfg.power == val;
    case G_SQUELCH:
        return s_cfg.squelch == val;
    case G_TALK:
        return (int)s_latch == val;
    case G_ROGER:
        return (int)s_cfg.roger == val;
    default:
        return s_cfg.timeout_s == val;
    }
}

static void chip_paint(lv_obj_t *c, bool on)
{
    lv_obj_set_style_bg_color(c, lv_color_hex(on ? C_BLUE : C_CARD), LV_PART_MAIN);
    lv_obj_set_style_border_width(c, on ? 0 : 2, LV_PART_MAIN);
    lv_obj_t *l = lv_obj_get_child(c, 0);
    if (l) {
        lv_obj_set_style_text_color(l, lv_color_hex(on ? 0xffffff : C_DIM), LV_PART_MAIN);
    }
}

static void chip_cb(lv_event_t *ev)
{
    const int packed = (int)(intptr_t)lv_event_get_user_data(ev);
    const uint8_t grp = (uint8_t)(packed >> 16);
    const int val = (int16_t)(packed & 0xffff);
    switch (grp) {
    case G_POWER:
        s_cfg.power = val;
        break;
    case G_SQUELCH:
        s_cfg.squelch = val;
        break;
    case G_TALK:
        if (s_latched) {
            s_latched = false;
            ptt(false);
        }
        s_latch = val != 0;
        break;
    case G_ROGER:
        s_cfg.roger = val != 0;
        break;
    default:
        s_cfg.timeout_s = val;
        break;
    }
    radio_apply();
    for (int i = 0; i < s_nchips; i++) {
        if (s_chips[i].grp == grp) {
            chip_paint(s_chips[i].obj, chip_on(grp, s_chips[i].val));
        }
    }
    face_values();
    os_haptic_click();
}

static void chips_gone(lv_event_t *ev)
{
    (void)ev;
    s_nchips = 0;
    memset(s_chips, 0, sizeof s_chips);
}

static void chip_group(
    lv_obj_t *card, const char *title, uint8_t grp, const char *const *labels, const int *vals, int n)
{
    label(card, title, &aether_font_20, C_DIM);
    lv_obj_t *r = plain(card);
    lv_obj_set_width(r, LV_PCT(100));
    lv_obj_set_height(r, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_column(r, OS_CHIP_GAP, LV_PART_MAIN);
    lv_obj_set_style_pad_row(r, OS_CHIP_GAP, LV_PART_MAIN);

    for (int i = 0; i < n && s_nchips < CHIPS_MAX; i++) {
        lv_obj_t *c = button(r, C_CARD, OS_CHIP_H / 2);
        lv_obj_set_height(c, OS_CHIP_H);
        lv_obj_set_ext_click_area(c, OS_CHIP_EXT);
        lv_obj_set_style_pad_hor(c, 22, LV_PART_MAIN);
        lv_obj_set_style_border_color(c, lv_color_hex(C_EDGE), LV_PART_MAIN);
        lv_obj_t *l = label(c, labels[i], &aether_font_20, C_DIM);
        lv_obj_center(l);
        chip_paint(c, chip_on(grp, vals[i]));
        lv_obj_add_event_cb(
            c, chip_cb, LV_EVENT_CLICKED, (void *)(intptr_t)(((int)grp << 16) | (vals[i] & 0xffff)));
        s_chips[s_nchips].obj = c;
        s_chips[s_nchips].grp = grp;
        s_chips[s_nchips].val = vals[i];
        s_nchips++;
    }
}

static void options_open(lv_event_t *ev)
{
    (void)ev;
    lv_obj_t *card = os_modal_open(OS_MODAL_SHEET);
    s_nchips = 0;
    memset(s_chips, 0, sizeof s_chips);
    lv_obj_add_event_cb(card, chips_gone, LV_EVENT_DELETE, NULL);
    lv_obj_set_style_pad_row(card, 10, LV_PART_MAIN);
    sheet_title(card, T(T_OPTIONS));

    static char pw[3][16];
    for (int i = 0; i < 3; i++) {
        snprintf(pw[i], sizeof pw[i], "%d dBm", walkie_radio_power_dbm(i));
    }
    const char *pwl[3] = {pw[0], pw[1], pw[2]};
    const int pwv[3] = {0, 1, 2};
    const char *sql[4] = {T(T_MONITOR), T(T_LOW), T(T_MEDIUM), T(T_HIGH)};
    const char *tkl[2] = {T(T_HOLD), T(T_LATCH)};
    const int tkv[2] = {0, 1};
    const char *rgl[2] = {T(T_OFF), T(T_ON)};
    static char tm[4][16];
    const char *tml[4];
    for (int i = 0; i < 4; i++) {
        if (TIMEOUTS[i] == 0) {
            snprintf(tm[i], sizeof tm[i], "%s", T(T_OFF));
        } else if (TIMEOUTS[i] < 60) {
            snprintf(tm[i], sizeof tm[i], "%d s", TIMEOUTS[i]);
        } else {
            snprintf(tm[i], sizeof tm[i], "%d min", TIMEOUTS[i] / 60);
        }
        tml[i] = tm[i];
    }

    chip_group(card, T(T_POWER), G_POWER, pwl, pwv, 3);
    chip_group(card, T(T_SQUELCH), G_SQUELCH, sql, SQUELCHES, 4);
    chip_group(card, T(T_TALK), G_TALK, tkl, tkv, 2);
    chip_group(card, T(T_ROGER), G_ROGER, rgl, tkv, 2);
    chip_group(card, T(T_TIMEOUT), G_TIMEOUT, tml, TIMEOUTS, 4);
}

/* ---------------------------------------------------------- the talk button */

static void ptt_cb(lv_event_t *ev)
{
    const lv_event_code_t code = lv_event_get_code(ev);
    if (s_latch) {
        if (code != LV_EVENT_CLICKED) {
            return;
        }
        s_latched = !s_latched;
        ptt(s_latched);
        return;
    }
    if (code == LV_EVENT_PRESSED) {
        s_down = true;
        ptt(true);
    } else if ((code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) && s_down) {
        s_down = false;
        ptt(false);
    }
}

static void vol_cb(lv_event_t *ev)
{
    lv_obj_t *sl = lv_event_get_target_obj(ev);
    const int v = lv_slider_get_value(sl);
    os_audio_set_volume(v);
    if (s_vol_val) {
        char t[8];
        snprintf(t, sizeof t, "%d%%", v);
        lv_label_set_text(s_vol_val, t);
    }
}

/* ---------------------------------------------------------------- building */

static lv_obj_t *tile_make(lv_obj_t *parent, const char *cap, lv_obj_t **val, int h)
{
    lv_obj_t *b = button(parent, C_CARD, 28);
    lv_obj_set_style_border_width(b, 2, LV_PART_MAIN);
    lv_obj_set_style_border_color(b, lv_color_hex(C_EDGE), LV_PART_MAIN);
    lv_obj_set_height(b, h);
    lv_obj_set_style_pad_hor(b, 20, LV_PART_MAIN);
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(b, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    label(b, cap, &aether_font_20, C_DIM);
    *val = label(b, "", &aether_font_26, C_TEXT);
    lv_label_set_long_mode(*val, LV_LABEL_LONG_CLIP);
    return b;
}

static lv_obj_t *arrow_make(lv_obj_t *parent, const char *glyph, int dir, int h)
{
    lv_obj_t *b = button(parent, 0x16202b, 28);
    lv_obj_set_size(b, 96, h);
    lv_obj_t *g = label(b, glyph, &aether_icons_40, C_TEXT);
    lv_obj_center(g);
    lv_obj_add_event_cb(b, step_cb, LV_EVENT_CLICKED, (void *)(intptr_t)dir);
    return b;
}

static void stepper_make(lv_obj_t *parent, int h)
{
    lv_obj_t *c = card_make(parent);
    lv_obj_set_width(c, LV_PCT(100));
    lv_obj_set_height(c, h);
    lv_obj_set_style_pad_all(c, 12, LV_PART_MAIN);
    row(c, 12, LV_FLEX_ALIGN_CENTER);

    arrow_make(c, AETHER_SYM_CHEVRON_LEFT, -1, h - 24 - 4);

    lv_obj_t *mid = button(c, C_CARD, 20);
    lv_obj_set_flex_grow(mid, 1);
    lv_obj_set_height(mid, h - 24 - 4);
    lv_obj_set_flex_flow(mid, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(mid, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    s_chan_num = label(mid, "", &aether_display_64, C_TEXT);
    s_chan_freq = label(mid, "", &aether_font_20, C_DIM);
    lv_obj_add_event_cb(mid, channel_open, LV_EVENT_CLICKED, NULL);

    arrow_make(c, AETHER_SYM_CHEVRON, 1, h - 24 - 4);
}

static void status_make(lv_obj_t *parent, int h)
{
    lv_obj_t *c = card_make(parent);
    lv_obj_set_width(c, LV_PCT(100));
    lv_obj_set_height(c, h);
    lv_obj_set_style_pad_all(c, 20, LV_PART_MAIN);
    column(c, 6);

    lv_obj_t *top = plain(c);
    lv_obj_set_width(top, LV_PCT(100));
    lv_obj_set_height(top, LV_SIZE_CONTENT);
    row(top, 14, LV_FLEX_ALIGN_CENTER);
    s_dot = plain(top);
    lv_obj_set_size(s_dot, 22, 22);
    lv_obj_set_style_radius(s_dot, 11, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_dot, LV_OPA_COVER, LV_PART_MAIN);
    s_name = label(top, "", &aether_font_32, C_TEXT);
    lv_obj_set_flex_grow(s_name, 1);
    lv_label_set_long_mode(s_name, LV_LABEL_LONG_CLIP);
    s_big = label(top, "", &aether_display_28, C_TEXT);
    s_unit = label(top, "", &aether_font_20, C_DIM);

    s_sub = label(c, "", &aether_font_20, C_DIM);
    lv_obj_set_width(s_sub, LV_PCT(100));
    lv_label_set_long_mode(s_sub, LV_LABEL_LONG_WRAP);

    s_bar = lv_bar_create(c);
    lv_obj_set_width(s_bar, LV_PCT(100));
    lv_obj_set_height(s_bar, s_wide ? 18 : 26);
    lv_bar_set_range(s_bar, 0, BAR_DB);
    lv_obj_set_style_bg_color(s_bar, lv_color_hex(C_TRACK), LV_PART_MAIN);
    lv_obj_set_style_radius(s_bar, 6, LV_PART_MAIN);
    lv_obj_set_style_radius(s_bar, 6, LV_PART_INDICATOR);
    lv_obj_set_style_anim_duration(s_bar, 0, LV_PART_MAIN);

    s_foot = NULL;
    if (!s_wide) {
        s_foot = label(c, "", &aether_font_20, C_DIM);
        lv_obj_set_width(s_foot, LV_PCT(100));
        lv_label_set_long_mode(s_foot, LV_LABEL_LONG_WRAP);
    }
}

static void volume_make(lv_obj_t *parent)
{
    lv_obj_t *c = card_make(parent);
    lv_obj_set_width(c, LV_PCT(100));
    lv_obj_set_height(c, 96);
    lv_obj_set_style_pad_hor(c, 20, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(c, 0, LV_PART_MAIN);
    row(c, 28, LV_FLEX_ALIGN_CENTER);
    label(c, AETHER_SYM_VOLUME, &aether_icons_28, C_DIM);

    lv_obj_t *sl = lv_slider_create(c);
    lv_obj_set_flex_grow(sl, 1);
    lv_slider_set_range(sl, 0, 100);
    lv_obj_set_height(sl, 16);
    lv_obj_set_ext_click_area(sl, (OS_ROW_MIN - 16) / 2);
    lv_slider_set_value(sl, os_audio_volume(), LV_ANIM_OFF);
    lv_obj_add_event_cb(sl, vol_cb, LV_EVENT_VALUE_CHANGED, NULL);

    char t[8];
    snprintf(t, sizeof t, "%d%%", os_audio_volume());
    s_vol_val = label(c, t, &aether_font_20, C_TEXT);
    lv_obj_set_width(s_vol_val, 64);
    lv_obj_set_style_text_align(s_vol_val, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
}

static void ptt_make(lv_obj_t *parent)
{
    s_ptt = button(parent, C_BLUE, 44);
    lv_obj_set_width(s_ptt, LV_PCT(100));
    lv_obj_set_flex_grow(s_ptt, 1);
    lv_obj_set_flex_flow(s_ptt, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s_ptt, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(s_ptt, 6, LV_PART_MAIN);
    lv_obj_set_scroll_chain(s_ptt, false);
    label(s_ptt, AETHER_SYM_RECORDER, &aether_icons_40, 0xffffff);
    s_ptt_title = label(s_ptt, "", &aether_font_32, 0xffffff);
    s_ptt_sub = label(s_ptt, "", &aether_font_20, 0xd8e4fb);
    lv_obj_add_event_cb(s_ptt, ptt_cb, LV_EVENT_ALL, NULL);
}

static void faces_forget(void)
{
    s_chan_num = s_chan_freq = s_code_val = s_sq_val = NULL;
    s_dot = s_name = s_big = s_unit = s_sub = s_foot = s_bar = NULL;
    s_vol_val = s_ptt = s_ptt_title = s_ptt_sub = NULL;
}

static void build_face(lv_obj_t *root)
{
    faces_forget();
    lv_obj_set_style_pad_all(root, 16, LV_PART_MAIN);
    lv_obj_set_style_bg_color(root, lv_color_hex(C_BG), LV_PART_MAIN);
    lv_obj_set_scrollable(root, false);

    lv_obj_t *left = root;
    lv_obj_t *right = root;
    if (s_wide) {
        lv_obj_set_flex_flow(root, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_column(root, 16, LV_PART_MAIN);
        left = plain(root);
        lv_obj_set_flex_grow(left, 3);
        lv_obj_set_height(left, LV_PCT(100));
        right = plain(root);
        lv_obj_set_flex_grow(right, 2);
        lv_obj_set_height(right, LV_PCT(100));
        column(left, 12);
        column(right, 12);
    } else {
        column(root, 12);
    }

    stepper_make(left, s_wide ? 168 : 200);

    lv_obj_t *tiles = plain(left);
    lv_obj_set_width(tiles, LV_PCT(100));
    lv_obj_set_height(tiles, s_wide ? 96 : 112);
    row(tiles, 12, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *code = tile_make(tiles, T(T_CODE), &s_code_val, s_wide ? 96 : 112);
    lv_obj_set_flex_grow(code, 3);
    lv_obj_add_event_cb(code, code_open, LV_EVENT_CLICKED, NULL);
    lv_obj_t *sq = tile_make(tiles, T(T_SQUELCH), &s_sq_val, s_wide ? 96 : 112);
    lv_obj_set_flex_grow(sq, 2);
    lv_obj_add_event_cb(sq, options_open, LV_EVENT_CLICKED, NULL);

    status_make(left, s_wide ? 172 : 224);
    volume_make(right);
    ptt_make(right);
    face_values();
}

/* ------------------------------------------------------------------ polling */

static void bar_color(uint32_t col)
{
    if (!s_bar) {
        return;
    }
    lv_obj_set_style_bg_color(s_bar, lv_color_hex(col), LV_PART_INDICATOR);
    if (s_dot) {
        lv_obj_set_style_bg_color(s_dot, lv_color_hex(col), LV_PART_MAIN);
    }
}

static void text_set(lv_obj_t *l, const char *t)
{
    if (l && strcmp(lv_label_get_text(l), t) != 0) {
        lv_label_set_text(l, t);
    }
}

/* The caption under the state: squelch off, the tone it waits for, or any carrier. */
static void squelch_sub(char *sub, size_t size, int code_id, int any_id, const char *code)
{
    if (s_cfg.squelch == 0) {
        snprintf(sub, size, "%s", T(T_SQ_OFF));
    } else if (s_cfg.ctcss) {
        snprintf(sub, size, T(code_id), code);
    } else {
        snprintf(sub, size, "%s", T(any_id));
    }
}

/* The talk button: its colour, what a press does, and why it waits. */
static void ptt_paint(const walkie_status_t *st, bool tx)
{
    const bool busy = !tx && st->open && st->audible && s_cfg.squelch > 0;
    lv_obj_set_style_bg_color(s_ptt, lv_color_hex(tx ? C_RED : C_BLUE), LV_PART_MAIN);
    const char *title;
    if (tx) {
        title = T(T_TRANSMITTING);
    } else if (s_latch) {
        title = T(T_TAP_TO_TALK);
    } else {
        title = T(T_HOLD_TO_TALK);
    }
    text_set(s_ptt_title, title);
    const char *sub;
    if (tx) {
        if (s_latch) {
            sub = T(T_TAP_STOP);
        } else {
            sub = T(T_RELEASE_LISTEN);
        }
    } else if (busy) {
        sub = T(T_BUSY);
    } else {
        sub = T(T_RELEASE_LISTEN);
    }
    text_set(s_ptt_sub, sub);
}

static void paint(const walkie_status_t *st)
{
    char sub[96] = "";
    char foot[96] = "";
    char big[16] = "";
    char code[48];
    const char *name;
    const char *unit = "";
    uint32_t col = C_DIM;
    int bar = 0;
    code_text(code, sizeof code, s_cfg.ctcss);
    const bool tx = st->tx != WALKIE_TX_NONE;
    os_chip_set_tx("walkie", st->tx == WALKIE_TX_ON_AIR);

    if (st->tx == WALKIE_TX_ON_AIR) {
        col = C_RED;
        name = T(T_TRANSMITTING);
        const unsigned s = st->tx_ms / 1000u;
        snprintf(big, sizeof big, "%u:%02u", s / 60u, s % 60u);
        if (s_cfg.ctcss) {
            snprintf(sub, sizeof sub, T(T_TX_CODE), code);
        } else {
            snprintf(sub, sizeof sub, "%s", code);
        }
        bar = (int)(st->tx_level * BAR_DB);
        if (s_cfg.timeout_s) {
            snprintf(foot, sizeof foot, T(T_TIMEOUT_AT), (unsigned)s_cfg.timeout_s / 60u,
                (unsigned)s_cfg.timeout_s % 60u);
        }
    } else if (st->tx == WALKIE_TX_PREPARING) {
        col = C_AMBER;
        name = T(T_PREPARING);
    } else if (!st->radio_ok) {
        name = T(T_NO_RADIO);
    } else {
        const int lvl = (int)(st->level_db + (st->level_db < 0 ? -0.5f : 0.5f));
        snprintf(big, sizeof big, "%d", lvl);
        unit = " dBFS";
        bar = (int)(st->level_db - st->floor_db);
        if (st->open && st->audible) {
            col = C_GREEN;
            name = T(T_RECEIVING);
            squelch_sub(sub, sizeof sub, T_RX_CODE, T_RX_ANY, code);
        } else if (st->open) {
            col = C_AMBER;
            name = T(T_BUSY);
            snprintf(sub, sizeof sub, "%s", T(T_BUSY_SUB));
        } else {
            name = T(T_LISTENING);
            squelch_sub(sub, sizeof sub, T_SUB_WAIT_CODE, T_SUB_WAIT, code);
        }
    }
    if (bar < 0) {
        bar = 0;
    }
    if (bar > BAR_DB) {
        bar = BAR_DB;
    }

    if (!tx && st->tx_failed) {
        snprintf(foot, sizeof foot, "%s", T(T_TX_FAILED));
    } else if (!tx && st->timed_out) {
        snprintf(foot, sizeof foot, "%s", T(T_TIMED_OUT));
    }
    /* Sideways there is no footer line: fold it into the caption. */
    char caption[sizeof sub + sizeof foot + 4];
    snprintf(caption, sizeof caption, "%s%s%s", sub, !s_foot && foot[0] && sub[0] ? " · " : "",
        !s_foot ? foot : "");

    bar_color(col);
    if (s_name) {
        lv_obj_set_style_text_color(s_name, lv_color_hex(col == C_DIM ? C_TEXT : col), LV_PART_MAIN);
    }
    text_set(s_name, name);
    text_set(s_big, big);
    text_set(s_unit, unit);
    text_set(s_sub, caption);
    text_set(s_foot, foot);
    if (s_foot) {
        lv_obj_set_hidden(s_foot, !foot[0]);
    }
    if (s_bar) {
        lv_bar_set_value(s_bar, bar, LV_ANIM_OFF);
    }

    if (s_ptt) {
        ptt_paint(st, tx);
    }
}

static void tick(lv_timer_t *t)
{
    (void)t;
    walkie_status_t st;
    walkie_radio_status(&st);

    /* A time-out or a failed start ends the transmission under the button's
     * feet; the latch has to follow or the next tap would "stop" a silence. */
    if (s_latched && st.tx == WALKIE_TX_NONE && (st.timed_out || st.tx_failed)) {
        s_latched = false;
    }

    paint(&st);

    if (s_heard_lbl) {
        char t2[48];
        if (st.heard > 0) {
            code_text(t2, sizeof t2, st.heard);
        } else {
            snprintf(t2, sizeof t2, "–");
        }
        text_set(s_heard_lbl, t2);
    }
}

/* -------------------------------------------------------------- the notice */

static void notice_go(lv_event_t *ev)
{
    (void)ev;
    s_notice_ok = true;
    settings_save();
    os_modal_close();
    radio_start();
}

static void leave_async(void *arg)
{
    (void)arg;
    os_app_home();
}

static void notice_cancel(lv_event_t *ev)
{
    (void)ev;
    os_modal_close();
    lv_async_call(leave_async, NULL);
}

static void notice_open(void)
{
    lv_obj_t *card = os_modal_open(OS_MODAL_CENTRE);
    label(card, T(T_NOTICE_TITLE), &aether_font_32, C_TEXT);
    lv_obj_t *body = label(card, T(T_NOTICE_BODY), &aether_font_20, C_DIM);
    lv_obj_set_width(body, LV_PCT(100));
    lv_label_set_long_mode(body, LV_LABEL_LONG_WRAP);

    lv_obj_t *r = plain(card);
    lv_obj_set_width(r, LV_PCT(100));
    lv_obj_set_height(r, 96);
    row(r, 16, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *no = button(r, C_CARD, 48);
    lv_obj_set_flex_grow(no, 1);
    lv_obj_set_height(no, 88);
    lv_obj_set_style_border_width(no, 2, LV_PART_MAIN);
    lv_obj_set_style_border_color(no, lv_color_hex(C_EDGE), LV_PART_MAIN);
    lv_obj_center(label(no, T(T_CANCEL), &aether_font_26, C_DIM));
    lv_obj_add_event_cb(no, notice_cancel, LV_EVENT_CLICKED, NULL);
    lv_obj_t *ok = button(r, C_BLUE, 48);
    lv_obj_set_flex_grow(ok, 1);
    lv_obj_set_height(ok, 88);
    lv_obj_center(label(ok, T(T_NOTICE_OK), &aether_font_26, 0xffffff));
    lv_obj_add_event_cb(ok, notice_go, LV_EVENT_CLICKED, NULL);
}

/* --------------------------------------------------------------- lifecycle */

static void rebuild_async(void *arg)
{
    (void)arg;
    if (!s_root) {
        return;
    }
    const bool wide = lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL);
    if (wide == s_wide) {
        return;
    }
    s_wide = wide;
    if (os_modal_is_open()) {
        os_modal_close();
    }
    lv_obj_clean(s_root);
    build_face(s_root);
}

static void on_resize(lv_event_t *ev)
{
    (void)ev;
    lv_async_call(rebuild_async, NULL);
}

static void on_create(lv_obj_t *root)
{
    s_root = root;
    s_wide = lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL);
    s_latched = s_down = s_radio_on = false;

    /* The screen stays on: this is an app you listen to with the device on the
     * table, and a sleeping screen would hide the talk button. */
    os_power_wake_lock();
    settings_load();
    build_face(root);
    lv_obj_add_event_cb(root, on_resize, LV_EVENT_SIZE_CHANGED, NULL);
    s_tick = lv_timer_create(tick, 100, NULL);

    if (s_notice_ok) {
        radio_start();
    } else {
        notice_open();
    }
}

static void on_destroy(void)
{
    if (s_tick) {
        lv_timer_delete(s_tick);
        s_tick = NULL;
    }
    if (os_modal_is_open()) {
        os_modal_close();
    }
    if (s_radio_on) {
        ptt(false);
        walkie_radio_close();
        s_radio_on = false;
    }
    os_chip_release(OS_CHIP_LORA, "walkie");
    s_latched = s_down = false;
    os_power_wake_unlock();
    settings_save();
    s_root = NULL;
    s_heard_lbl = NULL;
    s_nchips = 0;
    faces_forget();
}

/* Its name, icon, colour and the board it needs (requires: walkie) are in
 * apps/walkie/manifest.json. */
static const aether_app_t WALKIE_APP = {
    .api = AETHER_API,
    .on_create = on_create,
    .on_destroy = on_destroy,
};
AETHER_APP(WALKIE_APP)
