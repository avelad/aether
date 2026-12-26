/*
 * Espectro — what is using the 2.4 GHz band: occupancy on the keyboard
 * accessory's nRF24L01+, or on the LR2021 when there is no keyboard.
 *
 * THE ONE FACT THAT SHAPES EVERY PIXEL HERE: the nRF24's RPD register is a
 * single bit — "above -64 dBm in this channel, or not". There is no magnitude
 * and nothing below the threshold. So this app never draws power. It draws
 * OCCUPANCY: of the sweeps in the window, how many found something. board.h
 * says the same thing where the board layer starts, and the footnote says it
 * where the user can read it, because a spectrum analyser that is not showing
 * dBm has to admit so on the screen.
 *
 * AND THE NUMBER THAT SET THE COLOURS, measured on V1: a genuinely busy Wi-Fi channel comes out near 65
 * per-mille. Not 65 percent — 6.5 percent. A 60 us dwell inside a ~60 ms sweep
 * listens to each channel about a tenth of a percent of the time, so the honest
 * absolute ceiling is around 100 per-mille and the thresholds sit under it. The
 * first draft of this screen used 25 % and 60 %, straight from the mockup, and
 * would have painted the entire real world green. That is why the absolute
 * scale starts at 100 per-mille and not 1000, and why "Auto" exists at all.
 *
 * THE ABSOLUTE SCALE STEPS, ITS COLOURS DO NOT. A crowded room, or the LR2021
 * at -80 dBm, puts a channel at 15-20 %, which a fixed 10 % top clips into a
 * row of identical full bars. So the bars' top takes the first of 10, 20, 50
 * and 100 % that holds the window's busiest channel: up at once, down only
 * after the busiest has stayed under 80 % of the lower step for a while, so
 * the picture does not breathe with every burst. The colours stay on the
 * measured 1 % and 4 % whatever the top, so red means the same thing at
 * every step and two screens can still be compared by colour; the gutter
 * prints the top. Auto is the other answer: the busiest channel IS the top,
 * which shows the shape of a quiet band and says nothing absolute.
 *
 * TWO VIEWS OVER THE SAME NUMBERS. Bars answer "what is busy"; the waterfall
 * answers "when was it busy", which is the only way to tell a microwave oven
 * from a router. They share one geometry function so a channel is at the same x
 * in both, and so the cursor survives switching between them.
 *
 * THE LR2021 DRAWS THE SAME PICTURE FROM dBm. Its sweep reads a power per
 * channel, and a channel counts as occupied on a sweep when that power is over
 * a threshold the user picks (board_lora_occ_*): -64 dBm is the nRF24's own,
 * so the two compare, and -80 -- 22 dB over the measured floor -- reaches
 * emitters the RPD never sees. Same arithmetic (rfscan_acc), same screen.
 *
 * THE NETWORKS ARE A SECOND MEASUREMENT, AND THEY LOOK LIKE ONE: the Wi-Fi
 * layer is espectro_nets.c, shared with the LR2021's dBm view.
 *
 * ALWAYS ON HOME: every board carries a LoRa chip that sweeps -- an LR2021,
 * or V1's SX1262 -- so the app has no hardware gate. Which bands are on offer
 * follows the hardware (sg_bands): the keyboard gives the nRF24's 2.4 GHz and
 * the CC1101's bands, the LR2021 2.4 GHz in dBm, 87.5-1500 MHz unbroken and
 * 1.5-2.74 GHz, the SX1262 100-1100 MHz -- and either chip every sub-GHz band
 * when there is no keyboard.
 */
#include "app_espectro.h"

#include <stdio.h>
#include <string.h>

#include "aether_font.h"
#include "aether_icons.h"
#include "board.h"
#include "esp_heap_caps.h"
#include "nvs.h"
#include "svc_sdr.h"
#include "os_core.h"
#include "os_i18n.h"
#include "os_metrics.h"
#include "os_modal.h"
#include "os_power.h"
#include "os_ui.h"
#include "rfscan_acc.h"

#include "espectro_priv.h"

#include "app_espectro_i18n_T.inc"

static const char *T(int id)
{
    const char *s = T_STR[os_i18n_lang()][id];
    return s ? s : T_STR[OS_LANG_EN][id];
}

const char *esp_T(int id)
{
    return T(id);
}

/* ------------------------------------------------------------------ palette */

/* The shared palette is in espectro_priv.h; this one is the 2.4 GHz view's
 * own. */
#define C_BLE 0xa78bfa

/* The waterfall's thermal ramp: black through blue, teal and green to yellow,
 * orange and finally white for a channel that was busy on every sweep in the
 * row. Nine steps because a row is 32 sweeps and eight thresholds is as fine as
 * the eye reads a 4 px band. */
const uint32_t ESP_THERMAL[9] = {
    0x0a0d12,
    0x0e2244,
    0x14417f,
    0x1668c0,
    0x0f9488,
    0x35c759,
    0xffd60a,
    0xff7a1a,
    0xffffff,
};

/* Wi-Fi's three non-overlapping channels, in nRF24 channel numbers: a 20 MHz
 * channel centred on 2412/2437/2462 MHz reaches ten either side. */
static const struct {
    uint8_t lo, hi;
    const char *tag;
} WIFI[3] = {
    {2, 22, "W1"},
    {27, 47, "W6"},
    {52, 72, "W11"},
};

/* ------------------------------------------------------------------- state */

enum {
    VIEW_BARS = 0,
    VIEW_WATERFALL = 1,
    VIEW_ZOOM = 2
};

static lv_obj_t *s_root;
static lv_obj_t *s_stage;        /* the drawing surface; owns all geometry */
static lv_obj_t *s_canvas;       /* the waterfall, a child of the stage     */
static lv_obj_t *s_peak_big;
static lv_obj_t *s_peak_sub;   /* portrait only */
static lv_obj_t *s_occ;        /* landscape only */
static lv_obj_t *s_rate;
static lv_obj_t *s_dot;
static lv_obj_t *s_peak_col;   /* landscape: gives way to the networks column */
static lv_obj_t *s_net_col;    /* landscape only */
static lv_obj_t *s_net_lbl;    /* the networks over the channel being read */
static lv_obj_t *s_view_chip[3];
static lv_obj_t *s_pause_chip;
static lv_obj_t *s_nets_chip;
static lv_timer_t *s_tick;

static bool s_wide;
static int s_view;
static bool s_paused;
static bool s_auto;              /* auto-ranged colour scale */
static rfscan_top_t s_top;       /* the absolute scale's stepped top */
static bool s_ism;               /* show 0-85 instead of 0-125 */
static int s_band = ESP_BAND_24; /* which radio, and where it listens */
/* Who measures the occupancy band right now: the nRF24, or the LR2021. */
static esp_src_t s_osrc = ESP_SRC_NONE;
/* The window, held here: without the accessory board_nrf_window() is a stub. */
static uint16_t s_window = RFSCAN_WIN_DEFAULT;
/* The LR2021's occupancy threshold. Measured on V1 (ESPECTRO §8.5): the floor
 * under the 1.1 MHz filter sits at -102 dBm (median; -106 to -94), and at -85
 * the board's spur on channel 0 already counts 5 %. -80 is the quietest
 * threshold that stays clean; -64 is the nRF24's RPD, for comparison. */
static const int8_t LR_THR[3] = {-64, -72, -80};
static uint8_t s_thr = 2;
static int s_cursor = -1;       /* pinned channel, -1 for none */

static board_nrf_snapshot_t s_snap;
static uint8_t *s_rows;          /* WF_ROWS * RFSCAN_CHANNELS */
static uint8_t *s_cvbuf;
static uint32_t s_seen_rows;     /* completed rows last painted */
static bool s_wf_dirty;

/* The sheet's chips, so a tap can restyle them without deleting the object
 * whose event is running. os_modal owns whether the sheet is open; this is only
 * the list of things to repaint while it is. */
/* The largest sheet is upright with both radios: nine bands, then window,
 * cadence or threshold, scale, range and the Wi-Fi layer -- 21 chips. */
#define CHIPS_MAX 24
static struct {
    lv_obj_t *obj;
    uint8_t group;
    uint8_t value;
} s_chips[CHIPS_MAX];
static int s_nchips;

enum {
    G_WINDOW = 0,
    G_CADENCE,
    G_SCALE,
    G_RANGE,
    G_NETS,
    G_BAND,
    G_HOLD,
    G_SPAN,
    G_THRESH,
    G_SDR_WIDTH,
    G_SDR_RANGE
};

/* --------------------------------------------------------------- settings */

/* APP-PATTERN §6: small settings in NVS, under the app's own namespace, loaded
 * into defaults that are already valid. */
static void settings_load(void)
{
    nvs_handle_t h;
    uint16_t window = RFSCAN_WIN_DEFAULT;
    uint8_t cadence = BOARD_NRF_BALANCED;
    /* i32 for all of them: it is the one width both ESP-IDF and the simulator's
     * shim carry, and a setting that only persists on the device is a setting
     * whose persistence nobody ever tests. */
    if (nvs_open("espectro", NVS_READONLY, &h) == ESP_OK) {
        int32_t v = 0;
        if (nvs_get_i32(h, "view", &v) == ESP_OK && v >= VIEW_BARS && v <= VIEW_ZOOM) {
            s_view = (int)v;
        }
        if (nvs_get_i32(h, "auto", &v) == ESP_OK) {
            s_auto = v != 0;
        }
        if (nvs_get_i32(h, "ism", &v) == ESP_OK) {
            s_ism = v != 0;
        }
        if (nvs_get_i32(h, "nets", &v) == ESP_OK) {
            esp_nets_set(v != 0);
        }
        if (nvs_get_i32(h, "lrthr", &v) == ESP_OK && v >= 0 && v <= 2) {
            s_thr = (uint8_t)v;
        }
        if (nvs_get_i32(h, "band", &v) == ESP_OK && v >= 0 && v < ESP_BAND_COUNT) {
            s_band = (int)v;
        } else {
            s_band = sg_band_default();
        }
        if (nvs_get_i32(h, "hold", &v) == ESP_OK && v >= 0 && v <= 2) {
            sg_set_hold((uint8_t)v);
        }
        if (nvs_get_i32(h, "cadence", &v) == ESP_OK && v >= 0 && v <= BOARD_NRF_SENSITIVE) {
            cadence = (uint8_t)v;
        }
        if (nvs_get_i32(h, "window", &v) == ESP_OK && (v == 100 || v == 300 || v == 1000)) {
            window = (uint16_t)v;
        }
        /* kHz: 2.74 GHz in hertz does not fit an i32. */
        if (nvs_get_i32(h, "zcentre", &v) == ESP_OK && v > 0) {
            zm_set_centre((uint32_t)v * 1000u);
        }
        if (nvs_get_i32(h, "sdrw", &v) == ESP_OK) {
            sg_sdr_set_width((uint8_t)v);
        }
        if (nvs_get_i32(h, "sdrr", &v) == ESP_OK) {
            sg_sdr_set_range((uint8_t)v);
        }
        if (nvs_get_i32(h, "zspan", &v) == ESP_OK && v >= 0 && v <= 1) {
            zm_set_span((uint8_t)v);
        }
        nvs_close(h);
    }
    /* A band remembered from other hardware -- the keyboard's, last time --
     * is not one this board can measure now. */
    if (sg_band_source(s_band) == ESP_SRC_NONE) {
        s_band = sg_band_default();
    }
    if (s_view == VIEW_ZOOM && !zm_available(s_band)) {
        s_view = VIEW_WATERFALL;
    }
    s_window = window;
    board_nrf_set_window(window);
    board_nrf_set_cadence((board_nrf_cadence_t)cadence);
}

static void settings_save(void)
{
    nvs_handle_t h;
    if (nvs_open("espectro", NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    nvs_set_i32(h, "view", s_view);
    nvs_set_i32(h, "zcentre", (int32_t)(zm_centre() / 1000u));
    nvs_set_i32(h, "zspan", zm_span());
    nvs_set_i32(h, "auto", s_auto);
    nvs_set_i32(h, "ism", s_ism);
    nvs_set_i32(h, "nets", esp_nets_on());
    nvs_set_i32(h, "lrthr", s_thr);
    nvs_set_i32(h, "band", s_band);
    nvs_set_i32(h, "hold", sg_hold());
    nvs_set_i32(h, "cadence", (int32_t)board_nrf_cadence());
    nvs_set_i32(h, "window", (int32_t)s_window);
    nvs_set_i32(h, "sdrw", sg_sdr_width());
    nvs_set_i32(h, "sdrr", sg_sdr_range());
    nvs_commit(h);
    nvs_close(h);
}

/* ---------------------------------------------------------------- the radio */

/* The occupancy band's reads, from whichever radio measures it. */
static bool occ_read(board_nrf_snapshot_t *out)
{
    return s_osrc == ESP_SRC_LORA ? board_lora_occ_read(out) : board_nrf_read(out);
}

static size_t occ_rows(uint8_t *dst, size_t max)
{
    return s_osrc == ESP_SRC_LORA ? board_lora_occ_read_rows(dst, max) : board_nrf_read_rows(dst, max);
}

static bool lane_on(void)
{
    return esp_nets_lane();
}

/* -------------------------------------------------------------- geometry */

typedef struct {
    int32_t px1, py1, px2, py2;   /* the plot rectangle, absolute            */
    int lo, hi, n;                /* channels drawn                          */
    int pitch, bw;                /* pixels per channel, and the bar's width */
} geom_t;

/* The left gutter carries the scale (bars) or the clock (waterfall); the bottom
 * one carries the channel axis. Both are reserved in BOTH views so a channel
 * sits at the same x whichever one is up. */
#define GUT_LEFT   50
#define GUT_BOTTOM 42

static bool geom_of(geom_t *g)
{
    if (!s_stage) {
        return false;
    }
    lv_area_t a;
    lv_obj_get_content_coords(s_stage, &a);
    g->px1 = a.x1 + GUT_LEFT;
    g->py1 = a.y1 + 10 + (lane_on() ? ESP_NETS_LANE_H : 0);
    g->py2 = a.y2 - GUT_BOTTOM;
    g->lo = 0;
    g->hi = s_ism ? 85 : (RFSCAN_CHANNELS - 1);
    g->n = g->hi - g->lo + 1;

    const int32_t avail = (a.x2 - 8) - g->px1;
    if (avail < g->n || g->py2 - g->py1 < 40) {
        return false;
    }
    g->pitch = (int)(avail / g->n);
    g->bw = g->pitch > 2 ? g->pitch - 1 : g->pitch;
    /* End the plot where the last channel ends, so the axis ticks and the
     * Wi-Fi bands cannot drift off the bars by a rounding remainder. */
    g->px2 = g->px1 + g->pitch * g->n;
    return true;
}

static inline int32_t ch_x(const geom_t *g, int ch)
{
    return g->px1 + (ch - g->lo) * g->pitch;
}

static int32_t ch_x_cb(void *ctx, int ch)
{
    return ch_x((const geom_t *)ctx, ch);
}

/* ---------------------------------------------------------------- colours */

/* THREE COLOURS, AND WHITE IS NOT ONE OF THEM. White belongs to the cap that
 * marks "busy in the LAST sweep", and a fourth tier painted white made a
 * saturated bar indistinguishable from a live one — caught in the simulator,
 * where channel 11 drew a full white column and channel 40 drew a white tick
 * for an entirely different reason. Red is the top of the scale; the cap is the
 * only thing on this screen that is white. */
static uint32_t abs_top(void)
{
    return rfscan_top_permille(&s_top);
}

/* The occupancy scale's top as drawn, per-mille: for the simulator's checks. */
uint16_t esp_occ_top_permille(void)
{
    if (s_auto) {
        if (s_snap.max_permille) {
            return s_snap.max_permille;
        }
        return 1u;
    }
    return (uint16_t)abs_top();
}

static uint32_t bar_colour(uint16_t pm, uint16_t maxpm)
{
    if (s_auto) {
        const uint32_t m = maxpm ? maxpm : 1;
        const uint32_t f = (uint32_t)pm * 8u / m;
        if (f >= 4) {
            return C_RED;
        }
        if (f >= 1) {
            return C_YELLOW;
        }
        return C_GREEN;
    }
    /* Absolute, calibrated on the hardware measurement: 1 % and 4 % occupancy. */
    if (pm >= 40) {
        return C_RED;
    }
    if (pm >= 10) {
        return C_YELLOW;
    }
    return C_GREEN;
}

static int32_t bar_h(uint16_t pm, uint16_t maxpm, int32_t h)
{
    uint32_t denom;
    if (s_auto) {
        if (maxpm) {
            denom = maxpm;
        } else {
            denom = 1u;
        }
    } else {
        denom = abs_top();
    }
    uint32_t v = ((uint32_t)pm * (uint32_t)h) / denom;
    if (v > (uint32_t)h) {
        v = (uint32_t)h;
    }
    return (int32_t)v;
}

static int wf_level(uint8_t cell, uint8_t maxcell)
{
    if (cell == 0) {
        return 0;
    }
    if (s_auto) {
        const uint32_t m = maxcell ? maxcell : 1u;
        const uint32_t l = (uint32_t)cell * 8u / m;
        return (int)(l > 8 ? 8 : l);
    }
    /* A cell is hits out of RFSCAN_ROW_SWEEPS, so per-mille first, then the
     * same absolute top the bars use. */
    const int pm = (int)cell * 1000 / RFSCAN_ROW_SWEEPS;
    const int l = pm * 8 / (int)abs_top();
    return l > 8 ? 8 : l;
}

/* ----------------------------------------------------------------- drawing */

static void draw_text(lv_layer_t *layer, const char *txt, int32_t x, int32_t y, uint32_t colour,
    const lv_font_t *font, lv_text_align_t align)
{
    lv_draw_label_dsc_t d;
    lv_draw_label_dsc_init(&d);
    d.text = txt;
    d.font = font;
    d.color = lv_color_hex(colour);
    d.align = align;
    /* THE BOX IS THE ALIGNMENT. lv_draw_label aligns INSIDE the area it is
     * given, so one box centred on x cannot serve all three: a left-aligned
     * label drawn that way starts 60 px to the left of where it was asked for,
     * which is how the scale ended up inside the plot and the band tags ended
     * up beside their bands rather than in them. */
    lv_area_t a;
    if (align == LV_TEXT_ALIGN_LEFT) {
        a = (lv_area_t){x, y, x + 420, y + 26};
    } else if (align == LV_TEXT_ALIGN_RIGHT) {
        a = (lv_area_t){x - 420, y, x, y + 26};
    } else {
        a = (lv_area_t){x - 70, y, x + 70, y + 26};
    }
    lv_draw_label(layer, &d, &a);
}

static void fill(
    lv_layer_t *layer, int32_t x1, int32_t y1, int32_t x2, int32_t y2, uint32_t colour, lv_opa_t opa)
{
    if (x2 < x1 || y2 < y1) {
        return;
    }
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_color = lv_color_hex(colour);
    d.bg_opa = opa;
    d.radius = 0;
    lv_area_t a = {x1, y1, x2, y2};
    lv_draw_rect(layer, &d, &a);
}

void esp_draw_text(lv_layer_t *layer, const char *txt, int32_t x, int32_t y, uint32_t colour,
    const lv_font_t *font, lv_text_align_t align)
{
    draw_text(layer, txt, x, y, colour, font, align);
}

void esp_fill(
    lv_layer_t *layer, int32_t x1, int32_t y1, int32_t x2, int32_t y2, uint32_t colour, lv_opa_t opa)
{
    fill(layer, x1, y1, x2, y2, colour, opa);
}

static void wifi_guides_draw(lv_layer_t *layer, const geom_t *g)
{
    /* Wi-Fi's three channels, behind everything in bars and over the canvas in
     * the waterfall: the whole point of the picture is which of them is busy.
     * Only when no real network is drawn -- a guide beside the real thing
     * would be two answers to one question. */
    for (int i = 0; i < 3 && !lane_on(); i++) {
        if (WIFI[i].lo < g->lo || WIFI[i].hi > g->hi) {
            continue;
        }
        const int32_t x1 = ch_x(g, WIFI[i].lo);
        const int32_t x2 = ch_x(g, WIFI[i].hi + 1) - 1;
        if (s_view == VIEW_BARS) {
            fill(layer, x1, g->py1, x2, g->py2, C_ACCENT, 23);
        }
        fill(layer, x1, g->py1, x1, g->py2, C_ACCENT, 90);
        fill(layer, x2, g->py1, x2, g->py2, C_ACCENT, 90);
        /* On the waterfall the tag lands on whatever colour the band is at that
         * moment, and over a white row it disappears. A dark plate under it
         * costs nothing and makes the label independent of the data. */
        if (s_view == VIEW_WATERFALL) {
            fill(layer, x1 + 2, g->py1 + 1, x1 + 2 + 34, g->py1 + 23, 0x0a0d12, 190);
        }
        draw_text(layer, WIFI[i].tag, x1 + 6, g->py1 + 2, s_view == VIEW_BARS ? C_DIM : 0xcfe0ff,
            &aether_font_16, LV_TEXT_ALIGN_LEFT);
    }
}

/* The grid, each channel's occupancy bar and its last-sweep cap. */
static void bars_draw(lv_layer_t *layer, const geom_t *g, int32_t h, uint16_t maxpm)
{
    for (int q = 1; q <= 3; q++) {
        const int32_t y = g->py2 - (h * q) / 4;
        fill(layer, g->px1, y, g->px2, y, C_GRID, LV_OPA_COVER);
    }

    for (int ch = g->lo; ch <= g->hi; ch++) {
        const uint16_t pm = s_snap.permille[ch];
        const int32_t x = ch_x(g, ch);
        if (pm > 0) {
            const int32_t bh = bar_h(pm, maxpm, h);
            if (bh > 0) {
                fill(layer, x, g->py2 - bh, x + g->bw - 1, g->py2, bar_colour(pm, maxpm), LV_OPA_COVER);
            }
        }
        /* The cap: busy in the LAST sweep, which the average cannot say. */
        if (s_snap.last[ch >> 3] & (1u << (ch & 7))) {
            const int32_t bh = bar_h(pm, maxpm, h);
            const int32_t cy = g->py2 - bh - 5;
            fill(layer, x, cy < g->py1 ? g->py1 : cy, x + g->bw - 1, (cy < g->py1 ? g->py1 : cy) + 3, C_WHITE,
                LV_OPA_COVER);
        }
    }
}

static void bars_scale_draw(lv_layer_t *layer, const geom_t *g, int32_t h, uint16_t maxpm)
{
    /* The scale, in the left gutter. Its top is the absolute scale's step
     * and the busiest channel on the auto one, which is the whole
     * difference between the two and has to be legible as a number. */
    uint32_t top;
    if (s_auto) {
        if (maxpm) {
            top = maxpm;
        } else {
            top = 1u;
        }
    } else {
        top = abs_top();
    }
    for (int q = 4; q >= 1; q--) {
        char buf[16];
        const uint32_t v = top * (uint32_t)q / 4u;
        if (v % 10) {
            snprintf(buf, sizeof buf, "%u.%u", (unsigned)(v / 10), (unsigned)(v % 10));
        } else {
            snprintf(buf, sizeof buf, "%u", (unsigned)(v / 10));
        }
        draw_text(
            layer, buf, g->px1 - 8, g->py2 - (h * q) / 4 - 10, C_DIM, &aether_font_16, LV_TEXT_ALIGN_RIGHT);
    }
    draw_text(layer, "%", g->px1 - 8, g->py2 - 22, C_DIM, &aether_font_16, LV_TEXT_ALIGN_RIGHT);
}

static void waterfall_clock_draw(lv_layer_t *layer, const geom_t *g, int32_t h)
{
    /* The waterfall's gutter is a clock, not a scale. */
    const uint16_t rate = s_snap.rate_x10 ? s_snap.rate_x10 : 221;  /* measured default */
    const int visible = (int)(h / WF_ROW_PX);
    const int span_s = (int)((uint32_t)visible * RFSCAN_ROW_SWEEPS * 10u / rate);
    for (int q = 0; q <= 4; q++) {
        char buf[16];
        if (q == 0) {
            snprintf(buf, sizeof buf, "%s", T(T_NOW));
        } else {
            snprintf(buf, sizeof buf, "-%ds", span_s * q / 4);
        }
        draw_text(layer, buf, g->px1 - 8, g->py1 + (h * q) / 4 - (q ? 10 : 0), q ? C_DIM : C_TEXT,
            &aether_font_16, LV_TEXT_ALIGN_RIGHT);
    }
}

static void axis_draw(lv_layer_t *layer, const geom_t *g)
{
    /* The baseline, then the channel axis under it. */
    fill(layer, g->px1, g->py2, g->px2, g->py2, C_AXIS, LV_OPA_COVER);

    /* Bluetooth's three advertising channels, 2402/2426/2480 MHz: the spikes
     * the first measurement found at exactly these channels (ESPECTRO §2).
     * Marked under the axis, never on the bars, because nothing here says a
     * given hit was BLE -- only where BLE would land. */
    static const uint8_t BLE_CH[3] = {2, 26, 80};
    for (int i = 0; i < 3; i++) {
        if (BLE_CH[i] < g->lo || BLE_CH[i] > g->hi) {
            continue;
        }
        const int32_t x = ch_x(g, BLE_CH[i]);
        fill(layer, x, g->py2 + 2, x + (g->bw > 2 ? g->bw - 1 : 2), g->py2 + 6, C_BLE, LV_OPA_COVER);
    }
    if (g->hi >= 80) {
        draw_text(
            layer, "BLE", ch_x(g, 80) + g->pitch + 6, g->py2 + 4, C_BLE, &aether_font_16, LV_TEXT_ALIGN_LEFT);
    }
    for (int ch = g->lo; ch <= g->hi; ch += 25) {
        char buf[16];
        snprintf(buf, sizeof buf, "%d", ch);
        draw_text(layer, buf, ch_x(g, ch), g->py2 + 6, C_DIM, &aether_font_16, LV_TEXT_ALIGN_CENTER);
    }
    {
        char buf[24];
        snprintf(buf, sizeof buf, "%d MHz", 2400 + g->lo);
        draw_text(layer, buf, g->px1, g->py2 + 24, 0x4a525e, &aether_font_16, LV_TEXT_ALIGN_LEFT);
        snprintf(buf, sizeof buf, "%d MHz", 2400 + g->hi);
        draw_text(layer, buf, g->px2, g->py2 + 24, 0x4a525e, &aether_font_16, LV_TEXT_ALIGN_RIGHT);
    }
}

/* Everything is drawn in DRAW_POST_END rather than MAIN_END because the
 * waterfall's canvas is a CHILD of this object: bands, cursor and axis have to
 * land on top of it, and post-draw is the pass that runs after children. */
static void stage_draw(lv_event_t *ev)
{
    lv_layer_t *layer = lv_event_get_layer(ev);
    geom_t g;
    if (!geom_of(&g)) {
        return;
    }

    const int32_t h = g.py2 - g.py1;
    const uint16_t maxpm = s_snap.max_permille;

    const esp_nets_axis_t ax = {ch_x_cb, &g, g.lo, g.hi, g.py1, g.py2};
    esp_nets_draw(layer, &ax, s_cursor, s_view == VIEW_BARS);

    wifi_guides_draw(layer, &g);

    if (s_view == VIEW_BARS) {
        bars_draw(layer, &g, h, maxpm);

        bars_scale_draw(layer, &g, h, maxpm);
    } else {
        waterfall_clock_draw(layer, &g, h);
    }

    axis_draw(layer, &g);

    /* The cursor last, over everything, because it is the thing being asked
     * about. Two pixels wide at any pitch: at pitch 3 a one-pixel line is lost
     * among the bars it is supposed to single out. */
    if (s_cursor >= g.lo && s_cursor <= g.hi) {
        const int32_t x = ch_x(&g, s_cursor);
        fill(layer, x - 1, g.py1, x + g.bw, g.py1 + 1, C_WHITE, LV_OPA_COVER);
        fill(layer, x - 1, g.py1, x - 1, g.py2, C_WHITE, 200);
        fill(layer, x + g.bw, g.py1, x + g.bw, g.py2, C_WHITE, 200);
    }
}

/* ---------------------------------------------------------------- waterfall */

static void wf_paint(void)
{
    geom_t g;
    if (!s_canvas || !s_rows || !geom_of(&g)) {
        return;
    }

    const int32_t ph = g.py2 - g.py1;
    const int visible = (int)(ph / WF_ROW_PX);
    if (visible <= 0) {
        return;
    }

    const size_t got = occ_rows(s_rows, (size_t)visible);

    uint8_t maxcell = 1;
    if (s_auto) {
        for (size_t y = 0; y < got; y++) {
            for (int ch = g.lo; ch <= g.hi; ch++) {
                const uint8_t c = s_rows[y * RFSCAN_CHANNELS + ch];
                if (c > maxcell) {
                    maxcell = c;
                }
            }
        }
    }

    for (int32_t py = 0; py < ph; py++) {
        const int row = (int)(py / WF_ROW_PX);
        for (int x = 0; x < g.n; x++) {
            uint32_t colour;
            if (row < (int)got) {
                colour = ESP_THERMAL[wf_level(s_rows[(size_t)row * RFSCAN_CHANNELS + g.lo + x], maxcell)];
            } else {
                /* NOT the palette's black. A row nothing has been measured into
                 * yet and a row measured as empty are different claims, and
                 * painting both with THERMAL[0] told the second lie for four
                 * minutes after every launch. */
                colour = C_CARD;
            }
            lv_canvas_set_px(s_canvas, x, py, lv_color_hex(colour), LV_OPA_COVER);
        }
    }
}

/* The canvas is an image the size of the data — one pixel per channel, one row
 * per 32 sweeps — stretched to the plot rectangle with antialiasing OFF, so a
 * channel stays a crisp block instead of being smeared into its neighbours. */
static void wf_place(void)
{
    geom_t g;
    if (!s_canvas || !geom_of(&g)) {
        return;
    }
    lv_area_t a;
    lv_obj_get_content_coords(s_stage, &a);
    int32_t ph = g.py2 - g.py1;
    if (ph > WF_MAX_H) {
        ph = WF_MAX_H;
    }
    lv_canvas_set_buffer(s_canvas, s_cvbuf, g.n, ph, LV_COLOR_FORMAT_RGB565);
    lv_obj_set_pos(s_canvas, g.px1 - a.x1, g.py1 - a.y1);
    lv_obj_set_size(s_canvas, g.px2 - g.px1, ph);
    /* Stretched in X by a whole number of pixels per channel, untouched in Y,
     * and never smoothed: a channel is a block, not a gradient. */
    lv_image_set_inner_align(s_canvas, LV_IMAGE_ALIGN_STRETCH);
    lv_image_set_antialias(s_canvas, false);
    s_wf_dirty = true;
}

/* ---------------------------------------------------------------- telemetry */

static void telemetry_paint(void)
{
    if (!s_peak_big) {
        return;
    }

    const int ch = (s_cursor >= 0) ? s_cursor : s_snap.peak_ch;
    const uint16_t pm = s_snap.permille[ch];
    char big[48];
    char sub[96];

    /* Upright the column is ~230 px on the TFT and "CH 125 · 2525 MHz" at
     * 32 px is ~260, so the frequency is the big line, as on the dBm view,
     * and the channel leads the line under it. */
    if (s_peak_sub) {
        snprintf(big, sizeof big, "%d MHz", 2400 + ch);
    } else {
        snprintf(big, sizeof big, "CH %d · %d MHz", ch, 2400 + ch);
    }
    if (strcmp(lv_label_get_text(s_peak_big), big) != 0) {
        lv_label_set_text(s_peak_big, big);
    }
    lv_obj_set_style_text_color(
        s_peak_big, lv_color_hex(s_cursor >= 0 ? C_TEXT : bar_colour(pm, s_snap.max_permille)), LV_PART_MAIN);

    const bool now = (s_snap.last[ch >> 3] & (1u << (ch & 7))) != 0;
    if (s_peak_sub) {
        snprintf(sub, sizeof sub, "CH %d · %u.%u %% · %u/%u%s%s", ch, (unsigned)(pm / 10),
            (unsigned)(pm % 10), (unsigned)((uint32_t)pm * s_snap.denom / 1000u), (unsigned)s_snap.denom,
            now ? " · " : "", now ? T(T_LASTSWEEP) : "");
        if (strcmp(lv_label_get_text(s_peak_sub), sub) != 0) {
            lv_label_set_text(s_peak_sub, sub);
        }
    }
    if (s_occ) {
        snprintf(sub, sizeof sub, "%u.%u %%", (unsigned)(pm / 10), (unsigned)(pm % 10));
        lv_label_set_text(s_occ, sub);
        lv_obj_set_style_text_color(s_occ, lv_color_hex(bar_colour(pm, s_snap.max_permille)), LV_PART_MAIN);
    }

    if (s_net_lbl) {
        char nets[80];
        esp_nets_text(ch, nets, sizeof nets);
        /* Only when it changed: this runs ten times a second, and setting a
         * scrolling label's text restarts its marquee from the beginning --
         * a long name would never get past its first letters. */
        if (strcmp(lv_label_get_text(s_net_lbl), nets) != 0) {
            lv_label_set_text(s_net_lbl, nets);
        }
    }

    if (s_rate) {
        char r[32];
        if (s_snap.running && s_snap.rate_x10) {
            snprintf(
                r, sizeof r, "%u.%u Hz", (unsigned)(s_snap.rate_x10 / 10), (unsigned)(s_snap.rate_x10 % 10));
        } else {
            snprintf(r, sizeof r, "—");
        }
        if (strcmp(lv_label_get_text(s_rate), r) != 0) {
            lv_label_set_text(s_rate, r);
        }
    }
    if (s_dot) {
        lv_obj_set_style_bg_color(s_dot, lv_color_hex(s_snap.running ? C_GREEN : C_DIM), LV_PART_MAIN);
    }
}

/* --------------------------------------------------------------------- tick */

static void band_set(int band);
static void band_restart(void);
static void view_set(int view);

/* THE HARDWARE CAN CHANGE UNDER AN OPEN APP. Pulling the keyboard with the
 * LR2021 still here keeps the app open (its `present` holds), but the band on
 * screen may have lost its radio, or a fine band may now belong to the other
 * one. Checked once a second, from the tick, never from a hot-plug callback. */
static void hardware_check(void)
{
    static int ticks;
    if (++ticks < 10) {
        return;
    }
    ticks = 0;
    const esp_src_t want = sg_band_source(s_band);
    if (want == ESP_SRC_NONE) {
        /* The sheet's chips name bands that may no longer be on offer. */
        if (os_modal_is_open()) {
            os_modal_close();
        }
        band_set(sg_band_default());
    } else if (s_view == VIEW_ZOOM) {
        /* The zoom is the LR2021's whoever sweeps the band, and it leaves
         * with the LR2021 alone. */
        if (!zm_available(s_band)) {
            view_set(VIEW_WATERFALL);
        }
    } else if (s_band != ESP_BAND_24 ? want != sg_source() : want != s_osrc) {
        band_restart();
    }
}

/* Who has which radio, for the status bar and the LR2021's priority (os_svc.h,
 * "who has which chip"): a claim for each one sweeping right now. */
static void chip_claim_if(os_chip_t chip, bool busy)
{
    if (busy) {
        os_chip_claim(chip, "espectro", false);
    } else {
        os_chip_release(chip, "espectro");
    }
}

static void chip_sync(void)
{
    chip_claim_if(OS_CHIP_LORA, board_lora_spectrum_running() || board_lora_fft_running());
    chip_claim_if(OS_CHIP_CC1101, board_subghz_spectrum_running());
    chip_claim_if(OS_CHIP_NRF24, board_nrf_running());
}

static void tick(lv_timer_t *t)
{
    (void)t;
    chip_sync();
    hardware_check();
    if (!s_root) {
        return;
    }
    if (s_view == VIEW_ZOOM && s_band != ESP_BAND_24) {
        zm_tick(s_paused);
        return;
    }
    if (s_band != ESP_BAND_24) {
        sg_tick(s_paused);
        return;
    }
    if (!s_paused) {
        occ_read(&s_snap);
        /* A new history starts at the bottom step (rfscan_top_reset where it
         * is cleared); the waterfall shades against the top, so a move
         * repaints it. */
        if (rfscan_top_follow(&s_top, s_snap.max_permille, s_snap.denom, lv_tick_get()) && !s_auto) {
            s_wf_dirty = true;
        }
        /* Paused freezes BOTH layers: bars from one moment under networks
         * from another would be a picture of nothing that happened. */
        const bool had_lane = lane_on();
        esp_nets_collect();
        /* The lane coming or going moves the plot's top edge, and the
         * waterfall's canvas is placed against it. */
        if (had_lane != lane_on() && s_view == VIEW_WATERFALL) {
            wf_place();
        }
    }

    if (s_view == VIEW_WATERFALL) {
        const uint32_t rows = s_snap.sweeps / RFSCAN_ROW_SWEEPS;
        if (s_wf_dirty || rows != s_seen_rows) {
            s_seen_rows = rows;
            s_wf_dirty = false;
            wf_paint();
        }
    }
    telemetry_paint();
    if (s_stage) {
        lv_obj_invalidate(s_stage);
    }
}

/* ------------------------------------------------------------------- input */

/* A tap on the plot pins a channel; tapping the pinned one lets it go. */
static void stage_click(lv_event_t *ev)
{
    (void)ev;
    geom_t g;
    if (!geom_of(&g)) {
        return;
    }

    lv_indev_t *indev = lv_indev_active();
    if (!indev) {
        return;
    }
    lv_point_t p;
    lv_indev_get_point(indev, &p);
    /* The lane counts as the plot: a bracket is a target, and tapping it pins
     * the channel under the finger like a tap on the bars below it. */
    const int32_t top = lane_on() ? g.py1 - ESP_NETS_LANE_H : g.py1;
    if (p.x < g.px1 || p.x >= g.px2 || p.y < top || p.y > g.py2) {
        return;
    }

    const int ch = g.lo + (int)((p.x - g.px1) / g.pitch);
    if (ch == s_cursor) {
        s_cursor = -1;
    } else if (ch > g.hi) {
        s_cursor = g.hi;
    } else {
        s_cursor = ch;
    }
    telemetry_paint();
    lv_obj_invalidate(s_stage);
}

/* The networks reading follows the layer's switch. Sideways it is a column that
 * takes the slack the channel column had, so a long SSID is cut with an
 * ellipsis rather than pushing the sweep rate off the strip. */
static void net_col_show(void)
{
    if (s_net_col) {
        lv_obj_set_hidden(s_net_col, !esp_nets_on());
        /* Not growing is not enough: a column that stops growing keeps the
         * width the last layout gave it, which cut "CH 16 · 2416 MHz" to
         * "CH 16 · 241" in the simulator. It has to go back to its content. */
        if (s_peak_col) {
            lv_obj_set_flex_grow(s_peak_col, esp_nets_on() ? 0 : 1);
            if (esp_nets_on()) {
                lv_obj_set_width(s_peak_col, LV_SIZE_CONTENT);
            }
        }
    } else if (s_net_lbl) {
        lv_obj_set_hidden(s_net_lbl, !esp_nets_on());
    }
}

/* ------------------------------------------------------------------- chips */

static void chip_style(lv_obj_t *c, bool on)
{
    lv_obj_set_style_bg_color(c, lv_color_hex(on ? C_CHIP_ON : C_CARD), LV_PART_MAIN);
    lv_obj_set_style_border_width(c, on ? 0 : 1, LV_PART_MAIN);
    lv_obj_t *l = lv_obj_get_child(c, 0);
    if (l) {
        lv_obj_set_style_text_color(l, lv_color_hex(on ? 0xffffff : C_MUTED), LV_PART_MAIN);
    }
}

static lv_obj_t *chip_make(lv_obj_t *parent, const char *txt, bool on, bool grow)
{
    lv_obj_t *c = lv_button_create(parent);
    /* Drawn at 64 and reaching 88 with an invisible margin — os_metrics.h. A
     * secondary control does not get to be the size of a primary one. */
    lv_obj_set_height(c, OS_CHIP_H);
    lv_obj_set_ext_click_area(c, OS_CHIP_EXT);
    if (grow) {
        lv_obj_set_flex_grow(c, 1);
    } else {
        lv_obj_set_style_pad_hor(c, 18, LV_PART_MAIN);
    }
    lv_obj_set_style_radius(c, OS_CHIP_H / 2, LV_PART_MAIN);
    lv_obj_set_style_border_color(c, lv_color_hex(0x30363d), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(c, 0, LV_PART_MAIN);
    lv_obj_t *l = lv_label_create(c);
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_font(l, &aether_font_20, LV_PART_MAIN);
    lv_obj_center(l);
    chip_style(c, on);
    return c;
}

/* An icon in place of a word, for the bar: a round chip as tall as it
 * is wide, drawn in the 26 px face because the 20 px glyph reads as a speck
 * inside a 64 px circle. */
static lv_obj_t *icon_chip(lv_obj_t *parent, const char *sym, bool on)
{
    lv_obj_t *c = chip_make(parent, sym, on, false);
    lv_obj_set_width(c, OS_CHIP_H);
    lv_obj_set_style_pad_hor(c, 0, LV_PART_MAIN);
    lv_obj_set_style_text_font(lv_obj_get_child(c, 0), &aether_font_26, LV_PART_MAIN);
    return c;
}

lv_obj_t *esp_icon_chip(lv_obj_t *parent, const char *sym)
{
    return icon_chip(parent, sym, false);
}

static void seg_style(lv_obj_t *s, bool on)
{
    lv_obj_set_style_bg_opa(s, on ? LV_OPA_COVER : LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_t *l = lv_obj_get_child(s, 0);
    if (l) {
        lv_obj_set_style_text_color(l, lv_color_hex(on ? 0xffffff : C_MUTED), LV_PART_MAIN);
    }
}

/* The views: one pill holding a segment per view, each as wide as its word,
 * the chosen one filled as a pill of its own -- so nothing has to clip to the
 * track's corners.
 *
 * EACH SEGMENT IS ITS OWN BUTTON, reaching past what it is drawn at like a
 * chip (OS_CHIP_EXT). LVGL looks for children only inside the parent's area,
 * or its extra draw area when overflow is visible, so the track lets its
 * children overflow and widens that area by the same margin. A segment fills
 * the track INSIDE its border, 62 px and not 64, so both reach that much
 * further: SEG_EXT brings the hit area to the 88 px floor. */
#define SEG_BORDER 1
#define SEG_EXT    (OS_CHIP_EXT + SEG_BORDER)
static void view_cb(lv_event_t *ev);

static lv_obj_t *seg_make(lv_obj_t *parent)
{
    lv_obj_t *seg = lv_obj_create(parent);
    lv_obj_set_size(seg, LV_SIZE_CONTENT, OS_CHIP_H);
    lv_obj_set_clickable(seg, false);
    lv_obj_set_overflow_visible(seg, true);
    lv_obj_set_ext_draw_size(seg, SEG_EXT);
    lv_obj_set_style_radius(seg, OS_CHIP_H / 2, LV_PART_MAIN);
    lv_obj_set_style_bg_color(seg, lv_color_hex(C_CARD), LV_PART_MAIN);
    lv_obj_set_style_border_color(seg, lv_color_hex(0x30363d), LV_PART_MAIN);
    lv_obj_set_style_border_width(seg, SEG_BORDER, LV_PART_MAIN);
    lv_obj_set_style_pad_all(seg, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_column(seg, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(seg, false);
    lv_obj_set_flex_flow(seg, LV_FLEX_FLOW_ROW);
    lv_obj_refresh_ext_draw_size(seg);
    return seg;
}

static lv_obj_t *seg_add(lv_obj_t *seg, const char *txt, int view)
{
    lv_obj_t *s = lv_button_create(seg);
    lv_obj_set_size(s, LV_SIZE_CONTENT, LV_PCT(100));
    lv_obj_set_ext_click_area(s, SEG_EXT);
    lv_obj_set_style_radius(s, OS_CHIP_H / 2, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(s, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(s, 18, LV_PART_MAIN);
    lv_obj_set_style_border_width(s, 0, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(s, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s, lv_color_hex(C_CHIP_ON), LV_PART_MAIN);
    lv_obj_set_flex_flow(s, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_add_event_cb(s, view_cb, LV_EVENT_CLICKED, (void *)(intptr_t)view);
    lv_obj_t *l = lv_label_create(s);
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_font(l, &aether_font_20, LV_PART_MAIN);
    seg_style(s, view == s_view);
    return s;
}

/* The layer is shared by the occupancy view and the LR2021's dBm view; the
 * lane coming or going moves the plot's top edge either way. */
static void nets_toggled(bool on)
{
    esp_nets_set(on);
    if (s_band != ESP_BAND_24) {
        sg_nets_changed();
        return;
    }
    net_col_show();
    wf_place();
    telemetry_paint();
    if (s_stage) {
        lv_obj_invalidate(s_stage);
    }
}

/* The scan window a G_WINDOW chip stands for, in ms. */
static uint16_t window_ms(uint8_t value)
{
    if (value == 0) {
        return 100;
    }
    return value == 1 ? 300 : 1000;
}

static bool chip_is_on(uint8_t group, uint8_t value)
{
    switch (group) {
    case G_WINDOW:
        return s_window == window_ms(value);
    case G_CADENCE:
        return (uint8_t)board_nrf_cadence() == value;
    case G_SCALE:
        return s_auto == (value != 0);
    case G_RANGE:
        return s_ism == (value != 0);
    case G_NETS:
        return esp_nets_on() == (value == 0);
    case G_THRESH:
        return s_thr == value;
    case G_BAND:
        return s_band == (int)value;
    case G_HOLD:
        return sg_hold() == value;
    case G_SPAN:
        return zm_span() == value;
    case G_SDR_WIDTH:
        return sg_sdr_width() == value;
    case G_SDR_RANGE:
        return sg_sdr_range() == value;
    default:
        return false;
    }
}

static void chips_repaint(void)
{
    for (int i = 0; i < s_nchips; i++) {
        if (s_chips[i].obj) {
            chip_style(s_chips[i].obj, chip_is_on(s_chips[i].group, s_chips[i].value));
        }
    }
}

/* Deferred: the chip that asked lives on the sheet, and closing the sheet from
 * inside its own click deletes the object whose event is still running. */
static void band_async(void *arg)
{
    if (os_modal_is_open()) {
        os_modal_close();
    }
    band_set((int)(intptr_t)arg);
}

static void sdr_restart_async(void *arg)
{
    (void)arg;
    band_restart();
}

static void sheet_chip_cb(lv_event_t *ev)
{
    const int packed = (int)(intptr_t)lv_event_get_user_data(ev);
    const uint8_t group = (uint8_t)(packed >> 8);
    const uint8_t value = (uint8_t)(packed & 0xff);

    switch (group) {
    case G_WINDOW:
        s_window = window_ms(value);
        board_nrf_set_window(s_window);
        board_lora_occ_set_window(s_window);
        rfscan_top_reset(&s_top);
        s_wf_dirty = true;
        break;
    case G_THRESH:
        s_thr = value > 2 ? 2 : value;
        board_lora_occ_set_threshold(LR_THR[s_thr]);
        rfscan_top_reset(&s_top);
        s_wf_dirty = true;
        break;
    case G_CADENCE:
        board_nrf_set_cadence((board_nrf_cadence_t)value);
        break;
    case G_SCALE:
        s_auto = (value != 0);
        s_wf_dirty = true;
        break;
    case G_RANGE:
        s_ism = (value != 0);
        if (s_cursor > (s_ism ? 85 : RFSCAN_CHANNELS - 1)) {
            s_cursor = -1;
        }
        wf_place();
        break;
    case G_NETS:
        nets_toggled(value == 0);
        break;
    case G_BAND:
        lv_async_call(band_async, (void *)(intptr_t)value);
        return;
    case G_HOLD:
        sg_set_hold(value);
        break;
    case G_SPAN:
        zm_set_span(value);
        break;
    case G_SDR_WIDTH:
    case G_SDR_RANGE:
        /* Another set of steps or bursts: the band starts again, as when its
         * radio changes -- deferred, the sheet closes with it. */
        if (group == G_SDR_WIDTH) {
            sg_sdr_set_width(value);
        } else {
            sg_sdr_set_range(value);
        }
        settings_save();
        lv_async_call(sdr_restart_async, NULL);
        return;
    default:
        break;
    }
    settings_save();
    chips_repaint();
    telemetry_paint();
    if (s_stage) {
        lv_obj_invalidate(s_stage);
    }
}

static void sheet_gone(lv_event_t *ev)
{
    (void)ev;
    s_nchips = 0;
    memset(s_chips, 0, sizeof s_chips);
}

/* Half of a landscape options sheet. */
static lv_obj_t *sheet_column(lv_obj_t *parent)
{
    lv_obj_t *c = lv_obj_create(parent);
    lv_obj_set_flex_grow(c, 1);
    lv_obj_set_height(c, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(c, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(c, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(c, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_row(c, 12, LV_PART_MAIN);
    lv_obj_set_scrollable(c, false);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    return c;
}

static void sheet_group_values(
    lv_obj_t *card, const char *title, uint8_t group, const char *const *labels, const int *values, int n)
{
    lv_obj_t *lab = lv_label_create(card);
    lv_label_set_text(lab, title);
    lv_obj_set_style_text_font(lab, &aether_font_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(lab, lv_color_hex(C_DIM), LV_PART_MAIN);

    /* WRAPPING, AND THE CHIPS MEASURE THEMSELVES. Three equal columns clipped
     * "Equilibrado" to "quilibrad" in the simulator, and that is the shortest
     * of the six languages' words for it -- German's is longer. A chip sized by
     * its own text cannot clip, and a row that wraps cannot overflow. */
    lv_obj_t *row = lv_obj_create(card);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(row, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(row, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_column(row, OS_CHIP_GAP, LV_PART_MAIN);
    lv_obj_set_style_pad_row(row, OS_CHIP_GAP, LV_PART_MAIN);
    lv_obj_set_scrollable(row, false);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW_WRAP);

    for (int i = 0; i < n && s_nchips < CHIPS_MAX; i++) {
        const uint8_t value = (uint8_t)(values ? values[i] : i);
        lv_obj_t *c = chip_make(row, labels[i], chip_is_on(group, value), false);
        lv_obj_add_event_cb(c, sheet_chip_cb, LV_EVENT_CLICKED, (void *)(intptr_t)((group << 8) | value));
        s_chips[s_nchips].obj = c;
        s_chips[s_nchips].group = group;
        s_chips[s_nchips].value = value;
        s_nchips++;
    }
}

static void sheet_group(lv_obj_t *card, const char *title, uint8_t group, const char *const *labels, int n)
{
    sheet_group_values(card, title, group, labels, NULL, n);
}

/* The bands this hardware has, with the band's own number as the chip's. */
static void band_group(lv_obj_t *card)
{
    int ids[ESP_BAND_COUNT] = {0};
    const char *labels[ESP_BAND_COUNT] = {0};
    const int n = sg_bands(ids, ESP_BAND_COUNT);
    for (int i = 0; i < n; i++) {
        labels[i] = sg_band_label(ids[i]);
    }
    const int first = s_nchips;
    sheet_group_values(card, T(T_BAND), G_BAND, labels, ids, n);
    /* One row per kind of band, so the order reads as frequency. */
    for (int i = 1; i < n && first + i < s_nchips; i++) {
        if (sg_band_row(ids[i]) != sg_band_row(ids[i - 1])) {
            lv_obj_set_flex_in_new_track(s_chips[first + i].obj, true);
        }
    }
}

static void options_open(lv_event_t *ev)
{
    (void)ev;
    lv_obj_t *card = os_modal_open(OS_MODAL_SHEET);
    s_nchips = 0;
    memset(s_chips, 0, sizeof s_chips);
    lv_obj_add_event_cb(card, sheet_gone, LV_EVENT_DELETE, NULL);

    static const char *win[3];
    win[0] = "100";
    win[1] = "300";
    win[2] = "1000";
    const char *cad[3] = {T(T_FAST), T(T_BALANCED), T(T_SENSITIVE)};
    const char *scl[2] = {T(T_ABS), T(T_AUTO)};
    const char *rng[2] = {T(T_ALL), T(T_ISM)};
    const char *net[2] = {T(T_SHOW), T(T_HIDE)};

    /* FOUR GROUPS DO NOT FIT IN A LANDSCAPE SHEET. Stacked, the last one and
     * the footnote fell off the bottom of a 568 px screen and only a scrollbar
     * said so. Sideways the scarce axis is height and the free one is width --
     * UI-DESIGN §4 again -- so the groups pair up into two columns. */
    lv_obj_t *colA = card;
    lv_obj_t *colB = card;
    if (s_wide) {
        lv_obj_t *host = lv_obj_create(card);
        lv_obj_set_width(host, LV_PCT(100));
        lv_obj_set_height(host, LV_SIZE_CONTENT);
        lv_obj_set_style_bg_opa(host, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_border_width(host, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_all(host, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_column(host, 32, LV_PART_MAIN);
        lv_obj_set_scrollable(host, false);
        lv_obj_set_flex_flow(host, LV_FLEX_FLOW_ROW);
        colA = sheet_column(host);
        colB = sheet_column(host);
    }

    /* The band is a chip on the bar sideways; upright the bar is full, so it
     * leads the sheet. */
    if (!s_wide) {
        band_group(card);
    }

    if (s_view == VIEW_ZOOM) {
        const char *span[2] = {"±125 kHz", "±62.5 kHz"};
        sheet_group(colA, T(T_SPAN), G_SPAN, span, 2);
        lv_obj_t *foot = lv_label_create(card);
        lv_label_set_text(foot, T(T_FOOT_ZOOM));
        lv_label_set_long_mode(foot, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_width(foot, LV_PCT(100));
        lv_obj_set_style_text_font(foot, &aether_font_16, LV_PART_MAIN);
        lv_obj_set_style_text_color(foot, lv_color_hex(C_DIM), LV_PART_MAIN);
        return;
    }

    if (s_band != ESP_BAND_24) {
        const char *hold[3] = {"1 s", "3 s", "10 s"};
        sheet_group(colA, T(T_HOLD), G_HOLD, hold, 3);
        if (s_band == ESP_BAND_SDR) {
            static const char *width[SVC_SDR_VIEW_COUNT] = {"40 MHz", "20 MHz", "10 MHz"};
            const char *range[SDR_RANGE_COUNT] = {"1850–2700", "ISM 2.4", "B1 2100", "B7 2600"};
            sheet_group(colA, T(T_SDR_WIDTH), G_SDR_WIDTH, width, SVC_SDR_VIEW_COUNT);
            sheet_group(colB, T(T_RANGE), G_SDR_RANGE, range, SDR_RANGE_COUNT);
            lv_obj_t *foot = lv_label_create(card);
            lv_label_set_text(foot, T(T_FOOT_SDR));
            lv_label_set_long_mode(foot, LV_LABEL_LONG_MODE_WRAP);
            lv_obj_set_width(foot, LV_PCT(100));
            lv_obj_set_style_text_font(foot, &aether_font_16, LV_PART_MAIN);
            lv_obj_set_style_text_color(foot, lv_color_hex(C_DIM), LV_PART_MAIN);
            return;
        }
        /* The LR2021's 2.4 GHz has the Wi-Fi layer too; sideways its switch
         * is on the bar, as for occupancy. */
        const bool lr24 = s_band == ESP_BAND_LR24;
        if (lr24 && !s_wide) {
            sheet_group(card, T(T_NETS), G_NETS, net, 2);
        }
        lv_obj_t *foot = lv_label_create(card);
        if (sg_source() == ESP_SRC_LORA) {
            lv_label_set_text_fmt(foot, T(T_FOOT_LR), esp_lora_name());
        } else {
            lv_label_set_text(foot, T(T_FOOT_SG));
        }
        lv_label_set_long_mode(foot, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_width(foot, LV_PCT(100));
        lv_obj_set_style_text_font(foot, &aether_font_16, LV_PART_MAIN);
        lv_obj_set_style_text_color(foot, lv_color_hex(C_DIM), LV_PART_MAIN);
        if (lr24) {
            lv_obj_t *nfoot = lv_label_create(card);
            lv_label_set_text(nfoot, T(T_FOOT_NETS));
            lv_label_set_long_mode(nfoot, LV_LABEL_LONG_MODE_WRAP);
            lv_obj_set_width(nfoot, LV_PCT(100));
            lv_obj_set_style_text_font(nfoot, &aether_font_16, LV_PART_MAIN);
            lv_obj_set_style_text_color(nfoot, lv_color_hex(C_DIM), LV_PART_MAIN);
        }
        return;
    }

    sheet_group(colA, T(T_WINDOW), G_WINDOW, win, 3);
    /* The nRF24's knob is its dwell; the LR2021's is the power that counts
     * as occupied. Neither radio has the other's. */
    if (s_osrc == ESP_SRC_LORA) {
        static const char *thr[3] = {"-64 dBm", "-72 dBm", "-80 dBm"};
        sheet_group(colA, T(T_THRESHOLD), G_THRESH, thr, 3);
    } else {
        sheet_group(colA, T(T_CADENCE), G_CADENCE, cad, 3);
    }
    sheet_group(colB, T(T_SCALE), G_SCALE, scl, 2);
    sheet_group(colB, T(T_RANGE), G_RANGE, rng, 2);
    /* Upright the switch lives here: the bar is 568 px wide and a fifth chip
     * pushed Options off its end. Sideways it is on the bar (nets_cb). */
    if (!s_wide) {
        sheet_group(card, T(T_NETS), G_NETS, net, 2);
    }

    lv_obj_t *foot = lv_label_create(card);
    lv_label_set_text(foot, T(s_osrc == ESP_SRC_LORA ? T_FOOT_LR_OCC : T_FOOT));
    lv_label_set_long_mode(foot, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(foot, LV_PCT(100));
    lv_obj_set_style_text_font(foot, &aether_font_16, LV_PART_MAIN);
    lv_obj_set_style_text_color(foot, lv_color_hex(C_DIM), LV_PART_MAIN);

    lv_obj_t *nfoot = lv_label_create(card);
    lv_label_set_text(nfoot, T(T_FOOT_NETS));
    lv_label_set_long_mode(nfoot, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(nfoot, LV_PCT(100));
    lv_obj_set_style_text_font(nfoot, &aether_font_16, LV_PART_MAIN);
    lv_obj_set_style_text_color(nfoot, lv_color_hex(C_DIM), LV_PART_MAIN);
}

/* Sideways the band has its own chip, and its own small sheet. */
static void band_open(lv_event_t *ev)
{
    (void)ev;
    lv_obj_t *card = os_modal_open(OS_MODAL_SHEET);
    s_nchips = 0;
    memset(s_chips, 0, sizeof s_chips);
    lv_obj_add_event_cb(card, sheet_gone, LV_EVENT_DELETE, NULL);
    band_group(card);
}

/* Into or out of the zoom the radio changes hands and the body is another
 * one, so the face is rebuilt -- deferred, because the chip that asked is
 * part of it (as band_async). */
static void view_async(void *arg)
{
    view_set((int)(intptr_t)arg);
}

static void face_rebuild(void);

static void view_set(int view)
{
    if (!s_root || view == s_view) {
        return;
    }
    const bool zoom_is = view == VIEW_ZOOM;
    if (zoom_is && !zm_available(s_band)) {
        return;
    }
    s_view = view;
    if (zoom_is) {
        /* Centred on what the sweep was showing: the pinned step or the
         * peak. A sweep that has not run yet leaves the last centre. */
        const uint32_t hz = sg_focus_hz();
        if (hz) {
            zm_set_centre(hz);
        }
        sg_stop();
        zm_start(zm_centre());
    } else {
        zm_stop();
        sg_start(s_band);
    }
    settings_save();
    face_rebuild();
}

/* The three views' segments. */
static void views_paint(void)
{
    static const int of[3] = {VIEW_BARS, VIEW_WATERFALL, VIEW_ZOOM};
    for (int i = 0; i < 3; i++) {
        if (!s_view_chip[i]) {
            continue;
        }
        seg_style(s_view_chip[i], s_view == of[i]);
    }
}

static void view_pick(int v);

static void view_cb(lv_event_t *ev)
{
    view_pick((int)(intptr_t)lv_event_get_user_data(ev));
}

static void view_pick(int v)
{
    if (v == s_view) {
        return;
    }
    if (v == VIEW_ZOOM || s_view == VIEW_ZOOM) {
        lv_async_call(view_async, (void *)(intptr_t)v);
        return;
    }
    s_view = v;
    settings_save();
    views_paint();
    if (s_band != ESP_BAND_24) {
        sg_set_view(s_view);
        return;
    }
    if (s_canvas) {
        if (s_view == VIEW_WATERFALL) {
            lv_obj_set_hidden(s_canvas, false);
            wf_place();
        } else {
            lv_obj_set_hidden(s_canvas, true);
        }
    }
    telemetry_paint();
    if (s_stage) {
        lv_obj_invalidate(s_stage);
    }
}

/* SIDEWAYS THE LAYER'S SWITCH IS ON THE BAR, NOT IN THE SHEET. As a fifth
 * group in Options it pushed the footnotes off a 568 px landscape sheet --
 * Cadence and Range already wrap to two rows of chips each -- and a layer you
 * switch while looking at the plot belongs where the plot is. Upright the bar
 * has no room for it and the stacked sheet does, so there it is a group. */
static void nets_cb(lv_event_t *ev)
{
    (void)ev;
    nets_toggled(!esp_nets_on());
    settings_save();
    chip_style(s_nets_chip, esp_nets_on());
}

static const char *pause_text(void)
{
    return s_paused ? LV_SYMBOL_PLAY : LV_SYMBOL_PAUSE;
}

static void pause_cb(lv_event_t *ev)
{
    (void)ev;
    s_paused = !s_paused;
    lv_obj_t *l = lv_obj_get_child(s_pause_chip, 0);
    if (l) {
        lv_label_set_text(l, pause_text());
    }
    chip_style(s_pause_chip, s_paused);
}

/* -------------------------------------------------------------------- face */

static lv_obj_t *card_make(lv_obj_t *parent)
{
    lv_obj_t *c = lv_obj_create(parent);
    lv_obj_set_width(c, LV_PCT(100));
    lv_obj_set_style_bg_color(c, lv_color_hex(C_CARD), LV_PART_MAIN);
    lv_obj_set_style_border_color(c, lv_color_hex(C_BORDER), LV_PART_MAIN);
    lv_obj_set_style_border_width(c, 1, LV_PART_MAIN);
    lv_obj_set_style_radius(c, 16, LV_PART_MAIN);
    lv_obj_set_scrollable(c, false);
    return c;
}

/* One reading in the telemetry box: a small grey tag over a value. */
static lv_obj_t *stat_col(lv_obj_t *parent, bool grow)
{
    lv_obj_t *c = lv_obj_create(parent);
    if (grow) {
        lv_obj_set_flex_grow(c, 1);
    } else {
        lv_obj_set_width(c, LV_SIZE_CONTENT);
    }
    lv_obj_set_height(c, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(c, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(c, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(c, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_row(c, 2, LV_PART_MAIN);
    lv_obj_set_scrollable(c, false);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    return c;
}

static void stat_tag(lv_obj_t *parent, const char *txt)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_font(l, &aether_font_16, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, lv_color_hex(C_DIM), LV_PART_MAIN);
}

/* The dot (green while the radio sweeps) and the chip's name, at the end of
 * the telemetry strip. Returns the dot. */
lv_obj_t *esp_status(lv_obj_t *tel, const char *chip_name)
{
    lv_obj_t *statusrow = lv_obj_create(tel);
    lv_obj_set_size(statusrow, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(statusrow, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(statusrow, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(statusrow, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_column(statusrow, 8, LV_PART_MAIN);
    lv_obj_set_scrollable(statusrow, false);
    lv_obj_set_flex_flow(statusrow, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(statusrow, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *dot = lv_obj_create(statusrow);
    lv_obj_set_size(dot, 12, 12);
    lv_obj_set_style_radius(dot, 6, LV_PART_MAIN);
    lv_obj_set_style_border_width(dot, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_color(dot, lv_color_hex(C_DIM), LV_PART_MAIN);

    lv_obj_t *chip = lv_label_create(statusrow);
    lv_label_set_text(chip, chip_name);
    lv_obj_set_style_text_font(chip, &aether_font_16, LV_PART_MAIN);
    lv_obj_set_style_text_color(chip, lv_color_hex(C_MUTED), LV_PART_MAIN);
    return dot;
}

lv_obj_t *esp_card(lv_obj_t *parent)
{
    return card_make(parent);
}
lv_obj_t *esp_stat_col(lv_obj_t *parent, bool grow)
{
    return stat_col(parent, grow);
}
void esp_stat_tag(lv_obj_t *parent, const char *txt)
{
    stat_tag(parent, txt);
}

static void build_face(lv_obj_t *root)
{
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 0, LV_PART_MAIN);

    /* THE BAR OF CONTROLS IS ONE ROW, and the same row both ways up: the
     * views share one segmented pill, Pause and Options are icons, and the
     * zoom's ‹ › stand beside the centre they move, in its card (zm_build);
     * the span is in Options. Upright the row is 536 px and words do not fit
     * it -- three view chips, Pause and Options are ~650 px in Spanish; the
     * pill in German, the widest, is ~330. Sideways the bar merges into the
     * telemetry strip (492 px of height has no separate row to give away,
     * UI-DESIGN §4) and adds what its sheet has no room for: the band, and
     * 2.4 GHz's Wi-Fi layer. */
    const bool zoom_offered = zm_available(s_band);
    lv_obj_t *head = card_make(root);
    lv_obj_set_height(head, s_wide ? 96 : 104);
    lv_obj_set_style_radius(head, 0, LV_PART_MAIN);
    lv_obj_set_style_border_width(head, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_color(head, lv_color_hex(0x12161c), LV_PART_MAIN);
    lv_obj_set_style_pad_hor(head, 16, LV_PART_MAIN);
    lv_obj_set_flex_flow(head, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(head, OS_CHIP_GAP, LV_PART_MAIN);
    lv_obj_set_flex_align(head, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    if (s_wide) {
        lv_obj_t *bc = chip_make(head, sg_band_label(s_band), false, false);
        lv_obj_add_event_cb(bc, band_open, LV_EVENT_CLICKED, NULL);
    }
    lv_obj_t *seg = seg_make(head);
    s_view_chip[0] = seg_add(seg, T(T_BARS), VIEW_BARS);
    s_view_chip[1] = seg_add(seg, T(T_WATERFALL), VIEW_WATERFALL);
    s_view_chip[2] = zoom_offered ? seg_add(seg, T(T_ZOOM), VIEW_ZOOM) : NULL;
    views_paint();

    /* The actions, right-aligned by a group that takes the rest of the row --
     * not by a spring, which costs a gap of its own: on the 508 px of the TFT
     * German's pill leaves no 24 px to spare. The group is as tall as the bar
     * and lets its chips' reach overflow it sideways, so the margin of a tap
     * survives (LVGL looks for children inside the parent's area). */
    lv_obj_t *acts = lv_obj_create(head);
    lv_obj_set_height(acts, LV_PCT(100));
    lv_obj_set_flex_grow(acts, 1);
    lv_obj_set_clickable(acts, false);
    lv_obj_set_overflow_visible(acts, true);
    lv_obj_set_ext_draw_size(acts, OS_CHIP_EXT);
    lv_obj_set_style_bg_opa(acts, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(acts, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(acts, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_column(acts, OS_CHIP_GAP, LV_PART_MAIN);
    lv_obj_set_scrollable(acts, false);
    lv_obj_set_flex_flow(acts, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(acts, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_refresh_ext_draw_size(acts);

    s_nets_chip = NULL;
    if (s_wide && (s_band == ESP_BAND_24 || s_band == ESP_BAND_LR24)) {
        s_nets_chip = chip_make(acts, "Wi-Fi", esp_nets_on(), false);
        lv_obj_add_event_cb(s_nets_chip, nets_cb, LV_EVENT_CLICKED, NULL);
    }
    s_pause_chip = icon_chip(acts, pause_text(), s_paused);
    lv_obj_add_event_cb(s_pause_chip, pause_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *opts = icon_chip(acts, LV_SYMBOL_SETTINGS, false);
    lv_obj_add_event_cb(opts, options_open, LV_EVENT_CLICKED, NULL);

    lv_obj_t *body = lv_obj_create(root);
    lv_obj_set_width(body, LV_PCT(100));
    lv_obj_set_flex_grow(body, 1);
    lv_obj_set_style_bg_opa(body, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(body, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(body, s_wide ? 20 : 32, LV_PART_MAIN);
    lv_obj_set_style_pad_row(body, s_wide ? 16 : 24, LV_PART_MAIN);
    lv_obj_set_scrollable(body, false);
    lv_obj_set_flex_flow(body, LV_FLEX_FLOW_COLUMN);

    if (s_band != ESP_BAND_24) {
        s_peak_big = s_peak_sub = s_occ = s_rate = s_dot = NULL;
        s_peak_col = s_net_col = s_net_lbl = NULL;
        s_stage = NULL;
        s_canvas = NULL;
        if (s_view == VIEW_ZOOM) {
            zm_build(body, s_wide);
        } else {
            sg_build(body, s_wide, s_view, s_paused);
        }
        return;
    }

    /* Telemetry. The reading is the PEAK until a channel is pinned, and then it
     * is that channel — one box, because two would make the user work out which
     * of them the colour belonged to.
     *
     * SIDEWAYS IT IS A STRIP, NOT A STACK. 88 px is what UI-DESIGN §4 leaves
     * for it there, and three stacked lines do not fit in 88: the first draft
     * put them in a column and the simulator showed the occupancy and the chip
     * status simply clipped away. Portrait has 150 px and keeps the stack. */
    lv_obj_t *tel = card_make(body);
    lv_obj_set_height(tel, s_wide ? 88 : 150);
    lv_obj_set_style_pad_all(tel, s_wide ? 12 : 20, LV_PART_MAIN);
    lv_obj_set_flex_flow(tel, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(tel, s_wide ? 16 : 20, LV_PART_MAIN);
    lv_obj_set_flex_align(tel, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    s_peak_sub = NULL;
    s_occ = NULL;
    s_net_col = NULL;
    s_net_lbl = NULL;

    lv_obj_t *left = stat_col(tel, true);
    s_peak_col = left;
    stat_tag(left, T(T_PEAK));
    s_peak_big = lv_label_create(left);
    lv_label_set_text(s_peak_big, s_wide ? "CH 0 · 2400 MHz" : "2400 MHz");
    lv_obj_set_style_text_font(s_peak_big, s_wide ? &aether_font_26 : &aether_font_32, LV_PART_MAIN);
    if (!s_wide) {
        s_peak_sub = lv_label_create(left);
        lv_label_set_text(s_peak_sub, "");
        /* "· en el último barrido" is longer than the column in every
         * language: it scrolls, as the networks line does. */
        os_ui_label_scroll_circular(s_peak_sub);
        lv_obj_set_width(s_peak_sub, LV_PCT(100));
        lv_obj_set_style_text_font(s_peak_sub, &aether_font_20, LV_PART_MAIN);
        lv_obj_set_style_text_color(s_peak_sub, lv_color_hex(C_MUTED), LV_PART_MAIN);

        s_net_lbl = lv_label_create(left);
        lv_label_set_text(s_net_lbl, "");
        /* A long SSID scrolls rather than being cut: the name is the answer
         * this line exists to give. The shell's marquee, as on Home. */
        os_ui_label_scroll_circular(s_net_lbl);
        lv_obj_set_width(s_net_lbl, LV_PCT(100));
        lv_obj_set_style_text_font(s_net_lbl, &aether_font_20, LV_PART_MAIN);
        lv_obj_set_style_text_color(s_net_lbl, lv_color_hex(ESP_C_NET), LV_PART_MAIN);
    } else {
        lv_obj_t *occ = stat_col(tel, false);
        stat_tag(occ, T(T_OCCUPANCY));
        s_occ = lv_label_create(occ);
        lv_label_set_text(s_occ, "");
        lv_obj_set_style_text_font(s_occ, &aether_font_26, LV_PART_MAIN);

        s_net_col = stat_col(tel, true);
        stat_tag(s_net_col, T(T_NETS_HERE));
        s_net_lbl = lv_label_create(s_net_col);
        lv_label_set_text(s_net_lbl, "");
        os_ui_label_scroll_circular(s_net_lbl);
        lv_obj_set_width(s_net_lbl, LV_PCT(100));
        lv_obj_set_style_text_font(s_net_lbl, &aether_font_26, LV_PART_MAIN);
        lv_obj_set_style_text_color(s_net_lbl, lv_color_hex(ESP_C_NET_HOT), LV_PART_MAIN);
    }
    net_col_show();

    lv_obj_t *right = stat_col(tel, false);
    stat_tag(right, T(T_SWEEPS));
    s_rate = lv_label_create(right);
    lv_label_set_text(s_rate, "—");
    lv_obj_set_style_text_font(s_rate, &aether_font_26, LV_PART_MAIN);

    s_dot = esp_status(tel, s_osrc == ESP_SRC_LORA ? "LR2021" : "nRF24L01+");

    /* The plot. */
    lv_obj_t *plot = card_make(body);
    lv_obj_set_flex_grow(plot, 1);
    lv_obj_set_style_pad_all(plot, 12, LV_PART_MAIN);

    s_stage = lv_obj_create(plot);
    lv_obj_set_size(s_stage, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_opa(s_stage, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_stage, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_stage, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(s_stage, false);
    /* APP-PATTERN §4: a full-surface touch target must not let the shell read
     * the drag as "go back" or "open the shade". Maps closed itself this way. */
    lv_obj_set_gesture_bubble(s_stage, false);
    lv_obj_set_clickable(s_stage, true);
    lv_obj_add_event_cb(s_stage, stage_draw, LV_EVENT_DRAW_POST_END, NULL);
    lv_obj_add_event_cb(s_stage, stage_click, LV_EVENT_CLICKED, NULL);

    s_canvas = lv_canvas_create(s_stage);
    lv_obj_set_clickable(s_canvas, false);

    lv_obj_update_layout(root);
    if (s_view == VIEW_WATERFALL) {
        wf_place();
    } else {
        lv_obj_set_hidden(s_canvas, true);
    }
    telemetry_paint();
}

static void on_resize(lv_event_t *ev)
{
    (void)ev;
    const bool wide = lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL);
    if (wide == s_wide || !s_root) {
        return;
    }
    s_wide = wide;
    face_rebuild();
}

static void face_rebuild(void)
{
    s_canvas = NULL;
    s_stage = NULL;
    sg_forget();
    zm_forget();
    lv_obj_clean(s_root);
    build_face(s_root);
}

/* Whatever this band and view measure with. */
static void radio_start(void)
{
    if (s_band == ESP_BAND_24) {
        s_osrc = sg_band_source(ESP_BAND_24);
        rfscan_top_reset(&s_top);
        if (s_osrc == ESP_SRC_LORA) {
            board_lora_occ_start(LR_THR[s_thr], s_window);
        } else {
            board_nrf_start(board_nrf_cadence());
        }
    } else if (s_view == VIEW_ZOOM) {
        zm_start(zm_centre());
    } else {
        sg_start(s_band);
    }
}

static void radio_stop(void)
{
    board_nrf_stop();
    board_lora_spectrum_stop();     /* the LR2021's occupancy is its sweep */
    s_osrc = ESP_SRC_NONE;
    sg_stop();
    zm_stop();
}

/* One radio at a time: the nRF24 and the CC1101 share the accessory's SPI bus
 * and its power rail, and a picture of one band while the other sweeps would
 * spend the bus on a measurement nobody is looking at. */
static void band_set(int band)
{
    if (band < 0 || band >= ESP_BAND_COUNT || !s_root) {
        return;
    }
    if (band == s_band || sg_band_source(band) == ESP_SRC_NONE) {
        return;
    }
    radio_stop();
    s_band = band;
    s_cursor = -1;
    /* A new band is a new place to look: the wide view first. */
    if (s_view == VIEW_ZOOM) {
        s_view = VIEW_WATERFALL;
    }
    settings_save();
    radio_start();
    face_rebuild();
}

/* The same band on its other radio: the keyboard came, or went. */
static void band_restart(void)
{
    if (!s_root) {
        return;
    }
    if (os_modal_is_open()) {
        os_modal_close();
    }
    s_cursor = -1;
    if (s_band == ESP_BAND_24) {
        radio_stop();
        memset(&s_snap, 0, sizeof s_snap);
        s_seen_rows = 0;
        radio_start();
    } else {
        sg_stop();
        sg_start(s_band);
    }
    face_rebuild();
}

/* ---------------------------------------------------------------- lifecycle */

static const char *espectro_name(void)
{
    return T(T_NAME);
}

static void on_create(lv_obj_t *root)
{
    s_root = root;
    s_wide = lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL);
    s_cursor = -1;
    s_paused = false;
    s_seen_rows = 0;
    memset(&s_snap, 0, sizeof s_snap);

    if (!s_rows) {
        s_rows = heap_caps_malloc((size_t)(WF_MAX_H / WF_ROW_PX) * RFSCAN_CHANNELS, MALLOC_CAP_SPIRAM);
    }
    if (!s_cvbuf) {
        s_cvbuf = heap_caps_malloc(LV_CANVAS_BUF_SIZE(RFSCAN_CHANNELS, WF_MAX_H, 16, 64), MALLOC_CAP_SPIRAM);
    }

    /* THE SCREEN MUST NOT SLEEP HERE. This app is a thing you watch fill in --
     * a waterfall is literally a picture of the last few minutes -- and the
     * default timeout would black it out mid-sweep, which is the app failing at
     * its one job. Compass, Level and the NFC reader take the same hold for the
     * same reason (os_power.h); released on the way out, which restarts the
     * user's own timeout from that moment. No IMU hold: nothing here reads it. */
    os_power_wake_lock();

    settings_load();
    radio_start();
    esp_nets_collect();

    build_face(root);
    lv_obj_add_event_cb(root, on_resize, LV_EVENT_SIZE_CHANGED, NULL);
    s_tick = lv_timer_create(tick, 100, NULL);
}

static void on_destroy(void)
{
    if (s_tick) {
        lv_timer_delete(s_tick);
        s_tick = NULL;
    }
    /* The sheet lives on the top layer, which outlives this root. */
    if (os_modal_is_open()) {
        os_modal_close();
    }
    s_nchips = 0;
    radio_stop();
    chip_sync();
    os_power_wake_unlock();
    settings_save();

    free(s_rows);
    s_rows = NULL;
    free(s_cvbuf);
    s_cvbuf = NULL;
    sg_forget();
    sg_free();
    zm_forget();
    zm_free();

    s_root = NULL;
    s_stage = NULL;
    s_canvas = NULL;
    s_peak_big = s_peak_sub = s_occ = s_rate = s_dot = NULL;
    s_peak_col = s_net_col = s_net_lbl = NULL;
    esp_nets_forget();
    s_view_chip[0] = s_view_chip[1] = s_view_chip[2] = NULL;
    s_pause_chip = NULL;
    s_nets_chip = NULL;
}

static const os_app_t ESPECTRO_APP = {
    .id = "espectro",
    .name = espectro_name,
    .icon = AETHER_SYM_SPECTRUM,
    .color = 0xbf5af2,
    .on_create = on_create,
    .on_destroy = on_destroy,
};

void app_espectro_register(void)
{
    os_app_register(&ESPECTRO_APP);
}
