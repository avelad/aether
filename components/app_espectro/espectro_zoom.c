/*
 * Espectro, zoom: a narrow window around one frequency, transformed by the
 * LR2021 itself or, with V1's SX1262, by the P4 (board_lora_fft_*;
 * docs/apps/ESPECTRO.md §9).
 *
 * WHAT THE AXES CAN CLAIM. The chip's FFT is relative power in half-dB, with
 * no calibration to dBm, so the trace is labelled dB and every reading is in
 * dB over the floor of the window -- the median of the bins inside the
 * filter. A number in dBm here would be invented.
 *
 * THE SPAN IS WIDER THAN THE FILTER. At 250 kS/s the bins reach ±125 kHz but
 * only ±50 kHz is inside the LR2021's filter and ±100 the SX1262's; the rest is its roll-off, where a
 * signal is attenuated and the floor falls away. That part is hatched and
 * labelled, as the sub-GHz view hatches the stretches it does not sweep, so a
 * quiet skirt is not read as a quiet band. Peaks are looked for inside the
 * filter only.
 *
 * ONE PIXEL PER ROW, WHOLE PIXELS PER BIN. Rows arrive about twenty times a
 * second; a row a pixel tall keeps several seconds on screen. Columns are
 * stretched by a whole number, never a fraction (espectro_priv.h), so a
 * narrow screen shows fewer bins around the centre rather than smearing them.
 */
#include "espectro_priv.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "aether_font.h"
#include "board.h"
#include "esp_heap_caps.h"
#include "os_i18n.h"
#include "os_label.h"
#include "os_metrics.h"
#include "os_palette.h"
#include "os_ui.h"
#include "os_fmt.h"

#include "app_espectro_i18n_T.inc"

static const char *T(int id)
{
    const char *s = T_STR[os_i18n_lang()][id];
    return s ? s : T_STR[OS_LANG_EN][id];
}

#define NB      BOARD_LORA_FFT_BINS
#define TRACE_H 96
#define HEAD_H  26
#define AXIS_H  30
#define GAP_Y   4
#define HOLD_S  3
#define LINE_HD 12          /* a peak is 6 dB over the floor, in half-dB */
#define LO_HZ   85000000u   /* the synthesizer locks from 84.3 (V1) */
#define HI_HZ   2740000000u

static const uint32_t RATES[2] = {250000, 125000};

static uint32_t s_centre;
static uint8_t s_span;                    /* index into RATES */
static bool s_on;
static board_lora_fft_info_t s_info;
static uint32_t s_seen_rows, s_seen_gen = UINT32_MAX;
static bool s_dirty;
static int s_cursor = -1;             /* a pinned bin, -1 for the peak */
static uint8_t *s_rows;                    /* rows fetched for painting, PSRAM */
static uint8_t *s_cvbuf;
static uint8_t s_hold[NB];
static uint8_t s_floor_hd;                /* half-dB, the window's floor */

static bool s_wide;
static lv_obj_t *s_stage, *s_canvas;
static lv_obj_t *s_centre_lbl, *s_peak, *s_peak_sub, *s_bin, *s_rate, *s_dot;

/* ---------------------------------------------------------------- radio */

static uint32_t clamp_hz(uint32_t hz)
{
    if (hz < LO_HZ) {
        return LO_HZ;
    }
    if (hz > HI_HZ) {
        return HI_HZ;
    }
    return hz;
}

/* The zoom is the LoRa chip's, whoever sweeps the band. */
static const char *chip_name(void)
{
    return board_lora_kind() == BOARD_LORA_SX1262 ? "SX1262" : "LR2021";
}

bool zm_available(int band)
{
    /* The SDR's band is the co-processor's, and its stretch is past the
     * zoom's; the zoom is for what the LoRa chip and the keyboard sweep. */
    return band > ESP_BAND_24 && band < ESP_BAND_COUNT && band != ESP_BAND_SDR &&
           sg_band_source(band) != ESP_SRC_NONE &&
           board_lora_fft_available();
}

bool zm_start(uint32_t centre_hz)
{
    s_centre = clamp_hz(centre_hz);
    s_cursor = -1;
    s_seen_rows = 0;
    s_seen_gen = UINT32_MAX;
    memset(&s_info, 0, sizeof s_info);
    memset(s_hold, 0, sizeof s_hold);
    s_on = board_lora_fft_start(s_centre, RATES[s_span]);
    return s_on;
}

void zm_stop(void)
{
    board_lora_fft_stop();
    s_on = false;
}

bool zm_running(void)
{
    return s_on;
}
uint32_t zm_centre(void)
{
    return s_centre;
}
uint8_t zm_span(void)
{
    return s_span;
}
void zm_set_centre(uint32_t hz)
{
    s_centre = clamp_hz(hz);
}

void zm_set_span(uint8_t idx)
{
    s_span = idx > 1 ? 1 : idx;
    s_cursor = -1;
    if (s_on) {
        board_lora_fft_tune(s_centre, RATES[s_span]);
    }
}

const char *zm_span_label(void)
{
    return s_span ? "±62.5" : "±125";
}

/* ‹ and ›: the filter's half-width, so the next window starts where this
 * one's clean part ends. */
void zm_step(int dir)
{
    const uint32_t step = s_info.passband_hz ? s_info.passband_hz : RATES[s_span] / 5;
    s_centre = clamp_hz(dir < 0 ? s_centre - step : s_centre + step);
    s_cursor = -1;
    if (s_on) {
        board_lora_fft_tune(s_centre, RATES[s_span]);
    }
}

void zm_free(void)
{
    free(s_rows);
    s_rows = NULL;
    free(s_cvbuf);
    s_cvbuf = NULL;
}

/* ------------------------------------------------------------- geometry */

typedef struct {
    int32_t x1, x2;              /* the bins' columns, absolute */
    int32_t head_y, trace_y1, trace_y2, wf_y1, wf_y2, axis_y;
    int pitch, nbins, first;     /* pixels per bin, bins shown, first bin shown */
} geom_t;

static bool geom_of(geom_t *g)
{
    if (!s_stage) {
        return false;
    }
    lv_area_t a;
    lv_obj_get_content_coords(s_stage, &a);
    const int32_t w = lv_area_get_width(&a);
    const int32_t h = lv_area_get_height(&a);
    if (w < 64 || h < HEAD_H + TRACE_H + AXIS_H + 40) {
        return false;
    }
    g->pitch = w >= 3 * NB || w >= 480 ? 3 : 2;
    g->nbins = (int)(w / g->pitch);
    if (g->nbins > NB) {
        g->nbins = NB;
    }
    g->nbins &= ~1;
    g->first = (NB - g->nbins) / 2;
    const int32_t used = g->nbins * g->pitch;
    g->x1 = a.x1 + (w - used) / 2;
    g->x2 = g->x1 + used;
    g->head_y = a.y1;
    g->trace_y1 = a.y1 + HEAD_H;
    g->trace_y2 = g->trace_y1 + TRACE_H;
    g->wf_y1 = g->trace_y2 + GAP_Y;
    g->axis_y = a.y2 - AXIS_H;
    g->wf_y2 = g->axis_y;
    int rows = (int)(g->wf_y2 - g->wf_y1);
    if (rows > WF_MAX_H) {
        g->wf_y2 = g->wf_y1 + WF_MAX_H;
    }
    return g->wf_y2 > g->wf_y1 + 8;
}

static inline int32_t bin_x(const geom_t *g, int bin)
{
    return g->x1 + (bin - g->first) * g->pitch;
}

static uint32_t bin_hz(void)
{
    return (uint32_t)((uint64_t)(s_info.rate_hz ? s_info.rate_hz : RATES[s_span]) * 1000u / NB);
}

/* Offset of a bin from the centre, in hertz. */
static int32_t bin_offset_hz(int bin)
{
    return (int32_t)((int64_t)(bin - NB / 2) * (s_info.rate_hz ? s_info.rate_hz : RATES[s_span]) / NB);
}

static bool in_filter(int bin)
{
    const int32_t off = bin_offset_hz(bin);
    const int32_t pb = (int32_t)(s_info.passband_hz ? s_info.passband_hz : RATES[s_span] / 5);
    return off >= -pb && off <= pb;
}

/* ---------------------------------------------------------------- floor/peak */

static int cmp_u8(const void *a, const void *b)
{
    return *(const uint8_t *)a - *(const uint8_t *)b;
}

static void floor_update(void)
{
    uint8_t v[NB];
    int n = 0;
    for (int k = 0; k < NB; k++) {
        if (in_filter(k)) {
            v[n++] = s_info.avg[k];
        }
    }
    if (!n) {
        return;
    }
    qsort(v, (size_t)n, 1, cmp_u8);
    s_floor_hd = v[n / 2];
}

/* The strongest bin inside the filter, or -1 when nothing stands LINE_HD
 * over the floor. */
static int peak_bin(void)
{
    int best = -1;
    for (int k = 1; k < NB - 1; k++) {
        if (!in_filter(k)) {
            continue;
        }
        if (best < 0 || s_info.avg[k] > s_info.avg[best]) {
            best = k;
        }
    }
    return best >= 0 && s_info.avg[best] >= s_floor_hd + LINE_HD ? best : -1;
}

/* ------------------------------------------------------------------ drawing */

static int32_t trace_y(const geom_t *g, int hd)
{
    /* From 6 dB under the floor to 44 dB over it. */
    const int lo = (int)s_floor_hd - 12;
    const int hi = (int)s_floor_hd + 88;
    if (hd < lo) {
        hd = lo;
    }
    if (hd > hi) {
        hd = hi;
    }
    return g->trace_y2 - (int32_t)((hd - lo) * (TRACE_H - 2) / (hi - lo)) - 1;
}

static void hatch(lv_layer_t *layer, int32_t x1, int32_t y1, int32_t x2, int32_t y2)
{
    for (int32_t y = y1; y <= y2; y += 3) {
        for (int32_t x = x1 + (int32_t)((y - y1) % 12); x <= x2; x += 12) {
            esp_fill(layer, x, y, x + 2 > x2 ? x2 : x + 2, y + 1 > y2 ? y2 : y + 1, OS_C_LINE, LV_OPA_COVER);
        }
    }
}

static void trace_line(lv_layer_t *layer, const geom_t *g, const uint8_t *v, uint32_t colour, int w)
{
    int32_t prev = trace_y(g, v[g->first]);
    for (int k = g->first; k < g->first + g->nbins; k++) {
        const int32_t y = trace_y(g, v[k]);
        const int32_t top = y < prev ? y : prev;
        const int32_t bot = y < prev ? prev : y;
        const int32_t x = bin_x(g, k);
        esp_fill(layer, x, top, x + g->pitch - 1, bot + w - 1, colour, LV_OPA_COVER);
        prev = y;
    }
}

static void stage_draw(lv_event_t *ev)
{
    lv_layer_t *layer = lv_event_get_layer(ev);
    geom_t g;
    if (!geom_of(&g)) {
        return;
    }
    char buf[48];

    /* The header: the unit and the axis's meaning. */
    esp_draw_text(layer, "dB", g.x1, g.head_y, OS_C_FAINT, &aether_font_16, LV_TEXT_ALIGN_LEFT);
    esp_draw_text(layer, T(T_KHZ_FROM), g.x2, g.head_y, OS_C_FAINT, &aether_font_16, LV_TEXT_ALIGN_RIGHT);

    /* The trace's ground and grid. */
    esp_fill(layer, g.x1, g.trace_y1, g.x2 - 1, g.trace_y2 - 1, OS_C_CARD, LV_OPA_COVER);
    for (int q = 1; q < 4; q++) {
        const int32_t y = g.trace_y1 + TRACE_H * q / 4;
        esp_fill(layer, g.x1, y, g.x2 - 1, y, C_GRID, LV_OPA_COVER);
    }
    if (s_info.rows) {
        trace_line(layer, &g, s_hold, OS_C_FAINT, 1);
        trace_line(layer, &g, s_info.avg, C_ACCENT, 2);
    }
    const int32_t cx = bin_x(&g, NB / 2) + g.pitch / 2;
    for (int32_t y = g.trace_y1; y < g.trace_y2; y += 6) {
        esp_fill(layer, cx, y, cx, y + 2, OS_C_WHITE, 90);
    }

    /* Outside the filter, on the trace (the waterfall's own pixels carry it there). */
    int lo_in = NB / 2;
    int hi_in = NB / 2;
    while (lo_in > 0 && in_filter(lo_in - 1)) {
        lo_in--;
    }
    while (hi_in < NB - 1 && in_filter(hi_in + 1)) {
        hi_in++;
    }
    if (lo_in > g.first) {
        const int32_t xe = bin_x(&g, lo_in) - 1;
        esp_fill(layer, g.x1, g.trace_y1, xe, g.trace_y2 - 1, OS_C_CARD, 150);
        hatch(layer, g.x1, g.trace_y1, xe, g.trace_y2 - 1);
        hatch(layer, bin_x(&g, hi_in + 1), g.trace_y1, g.x2 - 1, g.trace_y2 - 1);
        esp_fill(layer, bin_x(&g, hi_in + 1), g.trace_y1, g.x2 - 1, g.trace_y2 - 1, OS_C_CARD, 150);
        /* The label, where the waterfall's hatch leaves room for it. */
        const int32_t mid = (g.wf_y1 + g.wf_y2) / 2 - 10;
        const int32_t wl = xe - g.x1;
        if (wl >= 150) {
            esp_draw_text(
                layer, T(T_OUTSIDE), g.x1 + wl / 2, mid, OS_C_DIM, &aether_font_16, LV_TEXT_ALIGN_CENTER);
            esp_draw_text(layer, T(T_OUTSIDE), bin_x(&g, hi_in + 1) + wl / 2, mid, OS_C_DIM, &aether_font_16,
                LV_TEXT_ALIGN_CENTER);
        }
    }

    /* The axis: offsets from the centre, every 50 kHz (25 at the narrow span). */
    esp_fill(layer, g.x1, g.axis_y, g.x2 - 1, g.axis_y, OS_C_OFF, LV_OPA_COVER);
    const int32_t tick = s_span ? 25000 : 50000;
    const int32_t half = (int32_t)((int64_t)(g.nbins / 2) * (int32_t)RATES[s_span] / NB);
    for (int32_t off = -(half / tick) * tick; off <= half; off += tick) {
        const int bin = NB / 2 + (int)((int64_t)off * NB / (int32_t)RATES[s_span]);
        if (bin < g.first || bin >= g.first + g.nbins) {
            continue;
        }
        const int32_t x = bin_x(&g, bin) + g.pitch / 2;
        esp_fill(layer, x, g.axis_y + 1, x, g.axis_y + 5, OS_C_OFF, LV_OPA_COVER);
        if (off == 0) {
            snprintf(buf, sizeof buf, "0");
        } else {
            snprintf(buf, sizeof buf, "%s%ld", off > 0 ? "+" : "−", (long)labs(off / 1000));
        }
        esp_draw_text(
            layer, buf, x, g.axis_y + 6, off ? OS_C_FAINT : OS_C_TEXT, &aether_font_16, LV_TEXT_ALIGN_CENTER);
    }

    if (s_cursor >= 0) {
        const int32_t x = bin_x(&g, s_cursor);
        esp_fill(layer, x - 1, g.trace_y1, x + g.pitch, g.trace_y1 + 1, OS_C_WHITE, LV_OPA_COVER);
        esp_fill(layer, x - 1, g.trace_y1, x - 1, g.wf_y2, OS_C_WHITE, 200);
        esp_fill(layer, x + g.pitch, g.trace_y1, x + g.pitch, g.wf_y2, OS_C_WHITE, 200);
    }
}

/* ---------------------------------------------------------------- waterfall */

static void wf_place(void)
{
    geom_t g;
    if (!s_canvas || !geom_of(&g)) {
        return;
    }
    const int rows = (int)(g.wf_y2 - g.wf_y1);
    if (!s_cvbuf) {
        s_cvbuf = heap_caps_malloc(LV_CANVAS_BUF_SIZE(NB, WF_MAX_H, 16, 64), MALLOC_CAP_SPIRAM);
        if (!s_cvbuf) {
            return;
        }
    }
    lv_area_t a;
    lv_obj_get_content_coords(s_stage, &a);
    lv_canvas_set_buffer(s_canvas, s_cvbuf, g.nbins, rows, LV_COLOR_FORMAT_RGB565);
    lv_obj_set_pos(s_canvas, g.x1 - a.x1, g.wf_y1 - a.y1);
    lv_obj_set_size(s_canvas, g.nbins * g.pitch, rows);
    lv_image_set_inner_align(s_canvas, LV_IMAGE_ALIGN_STRETCH);
    lv_image_set_antialias(s_canvas, false);
    s_dirty = true;
}

/* Only the rows that arrived are drawn; the picture moves down by them.
 * `fresh` 0 repaints everything. */
static void wf_paint(int fresh)
{
    geom_t g;
    if (!s_canvas || !geom_of(&g)) {
        return;
    }
    const int rows = (int)(g.wf_y2 - g.wf_y1);
    const lv_image_dsc_t *image = lv_canvas_get_image(s_canvas);
    if (!image || image->header.w != (uint32_t)g.nbins || image->header.h != (uint32_t)rows) {
        wf_place();
        image = lv_canvas_get_image(s_canvas);
        if (!image || !image->header.w || !image->header.h) {
            return;
        }
        fresh = 0;
    }
    lv_draw_buf_t *db = lv_canvas_get_draw_buf(s_canvas);
    if (!db || db->header.cf != LV_COLOR_FORMAT_RGB565) {
        return;
    }
    if (!s_rows) {
        s_rows = heap_caps_malloc((size_t)BOARD_LORA_FFT_ROWS * NB, MALLOC_CAP_SPIRAM);
        if (!s_rows) {
            return;
        }
    }
    const uint32_t stride = db->header.stride;
    uint8_t *data = db->data;
    const int paint = fresh > 0 && fresh < rows ? fresh : rows;
    const size_t want = (size_t)(paint < BOARD_LORA_FFT_ROWS ? paint : BOARD_LORA_FFT_ROWS);
    const size_t got = board_lora_fft_rows(s_rows, want);
    if (paint < rows) {
        memmove(data + (size_t)paint * stride, data, (size_t)(rows - paint) * stride);
    }

    /* Four dB under the floor is the ramp's black, 36 over it its white. */
    uint16_t pal[9];
    uint16_t dim[9];
    const lv_color_t ground = lv_color_hex(OS_C_CARD);
    for (int l = 0; l < 9; l++) {
        pal[l] = lv_color_to_u16(lv_color_hex(ESP_THERMAL[l]));
        dim[l] = lv_color_to_u16(lv_color_mix(lv_color_hex(ESP_THERMAL[l]), ground, 90));
    }
    const uint16_t hatch_line = lv_color_to_u16(lv_color_hex(OS_C_LINE));
    const int base = (int)s_floor_hd - 8;
    for (int r = 0; r < paint; r++) {
        uint16_t *px = (uint16_t *)(data + (size_t)r * stride);
        const uint8_t *row = s_rows + (size_t)r * NB;
        for (int c = 0; c < g.nbins; c++) {
            const int k = g.first + c;
            if (r >= (int)got) {
                px[c] = lv_color_to_u16(ground);
                continue;
            }
            int l = ((int)row[k] - base) * 8 / 80;
            if (l < 0) {
                l = 0;
            }
            if (l > 8) {
                l = 8;
            }
            if (in_filter(k)) {
                px[c] = pal[l];
            } else {
                px[c] = ((c + r) % 4) == 0 ? hatch_line : dim[l];
            }
        }
    }
    lv_obj_invalidate(s_canvas);
}

/* ---------------------------------------------------------------- telemetry */

static void set_text(lv_obj_t *l, const char *txt)
{
    if (l && strcmp(lv_label_get_text(l), txt) != 0) {
        lv_label_set_text(l, txt);
    }
}

static void fmt_offset(char *out, size_t cap, int32_t hz)
{
    char khz[16];
    os_fmt_unit(khz, sizeof khz, fabs(hz / 1000.0), 1, "kHz");
    snprintf(out, cap, "%s%s", hz < 0 ? "−" : "+", khz);
}

static void telemetry_paint(void)
{
    char buf[64];
    char sub[64];
    if (s_centre_lbl) {
        os_fmt_mhz(buf, sizeof buf, s_info.centre_hz ? s_info.centre_hz : s_centre, 3, 3);
        set_text(s_centre_lbl, buf);
    }
    const int k = s_cursor >= 0 ? s_cursor : peak_bin();
    if (k >= 0 && s_info.rows) {
        fmt_offset(buf, sizeof buf, bin_offset_hz(k));
        const int over = ((int)s_info.avg[k] - (int)s_floor_hd) / 2;
        snprintf(sub, sizeof sub, T(T_OVER_FLOOR), over);
    } else {
        snprintf(buf, sizeof buf, "—");
        snprintf(sub, sizeof sub, "%s", s_info.rows ? T(T_NOTHING_OVER) : "");
    }
    set_text(s_peak, buf);
    if (s_peak) {
        uint32_t peak_color;
        if (k < 0) {
            peak_color = OS_C_FAINT;
        } else if (s_cursor >= 0) {
            peak_color = OS_C_TEXT;
        } else {
            peak_color = C_YELLOW;
        }
        lv_obj_set_style_text_color(s_peak, lv_color_hex(peak_color), LV_PART_MAIN);
    }
    set_text(s_peak_sub, sub);
    if (s_bin) {
        snprintf(buf, sizeof buf, "%u Hz", (unsigned)(bin_hz() / 1000u));
        set_text(s_bin, buf);
    }
    if (s_rate) {
        if (s_info.running && s_info.fps_x10) {
            snprintf(buf, sizeof buf, "%u /s", (unsigned)((s_info.fps_x10 + 5) / 10));
        } else {
            snprintf(buf, sizeof buf, "—");
        }
        set_text(s_rate, buf);
    }
    if (s_dot) {
        lv_obj_set_style_bg_color(s_dot, lv_color_hex(s_info.running ? OS_C_GOOD : OS_C_FAINT), LV_PART_MAIN);
    }
}

void zm_tick(bool paused)
{
    if (!s_on) {
        return;
    }
    if (!paused) {
        board_lora_fft_read(&s_info);
        floor_update();
    }
    if (s_info.gen != s_seen_gen) {
        s_seen_gen = s_info.gen;
        s_seen_rows = 0;
        memset(s_hold, 0, sizeof s_hold);
        s_dirty = true;
    }
    const bool fresh_rows = s_info.rows != s_seen_rows;
    if (!paused && fresh_rows) {
        /* The held maximum: the strongest of the last HOLD_S seconds of rows. */
        if (!s_rows) {
            s_rows = heap_caps_malloc((size_t)BOARD_LORA_FFT_ROWS * NB, MALLOC_CAP_SPIRAM);
        }
        /* A row is 16 FFTs (board_lora_fft.cpp), so HOLD_S seconds are fps * HOLD_S / 16 rows. */
        const size_t want = (size_t)(s_info.fps_x10 ? s_info.fps_x10 * HOLD_S / 160u : 60u);
        const size_t got = s_rows ? board_lora_fft_rows(s_rows, want ? want : 1) : 0;
        memset(s_hold, 0, sizeof s_hold);
        for (size_t r = 0; r < got; r++) {
            for (int k = 0; k < NB; k++) {
                if (s_rows[r * NB + k] > s_hold[k]) {
                    s_hold[k] = s_rows[r * NB + k];
                }
            }
        }
    }
    if (s_dirty || (!paused && fresh_rows)) {
        const int fresh = s_dirty || s_info.rows < s_seen_rows ? 0 : (int)(s_info.rows - s_seen_rows);
        s_seen_rows = s_info.rows;
        s_dirty = false;
        wf_paint(fresh);
        if (s_stage) {
            lv_obj_invalidate(s_stage);
        }
    }
    telemetry_paint();
}

/* ------------------------------------------------------------------- input */

/* A tap pins a bin; tapping it again lets go. */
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
    if (p.x < g.x1 || p.x >= g.x2 || p.y < g.trace_y1 || p.y > g.wf_y2) {
        return;
    }
    const int bin = g.first + (int)((p.x - g.x1) / g.pitch);
    s_cursor = bin == s_cursor ? -1 : bin;
    telemetry_paint();
    lv_obj_invalidate(s_stage);
}

/* -------------------------------------------------------------------- face */

static lv_obj_t *value_label(lv_obj_t *col, const lv_font_t *font)
{
    lv_obj_t *l = lv_label_create(col);
    lv_label_set_text(l, "—");
    lv_obj_set_style_text_font(l, font, LV_PART_MAIN);
    return l;
}

static lv_obj_t *sub_label(lv_obj_t *col)
{
    lv_obj_t *l = os_label(col, "", &aether_font_20, OS_C_DIM);
    return l;
}

void zm_forget(void)
{
    s_stage = s_canvas = NULL;
    s_centre_lbl = s_peak = s_peak_sub = s_bin = s_rate = s_dot = NULL;
}

static void plot_build(lv_obj_t *parent)
{
    lv_obj_t *plot = esp_card(parent);
    lv_obj_set_flex_grow(plot, 1);
    lv_obj_set_style_pad_all(plot, 12, LV_PART_MAIN);
    if (s_wide) {
        lv_obj_set_height(plot, LV_PCT(100));
    }

    s_stage = lv_obj_create(plot);
    lv_obj_set_size(s_stage, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_opa(s_stage, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_stage, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_stage, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(s_stage, false);
    lv_obj_set_gesture_bubble(s_stage, false);
    lv_obj_set_clickable(s_stage, true);
    lv_obj_add_event_cb(s_stage, stage_draw, LV_EVENT_DRAW_POST_END, NULL);
    lv_obj_add_event_cb(s_stage, stage_click, LV_EVENT_CLICKED, NULL);

    s_canvas = lv_canvas_create(s_stage);
    lv_obj_set_clickable(s_canvas, false);
}

static void step_cb(lv_event_t *ev)
{
    zm_step((int)(intptr_t)lv_event_get_user_data(ev));
    telemetry_paint();
}

/* SIDEWAYS THE READINGS ARE A COLUMN BESIDE THE PLOT, NOT A STRIP ABOVE IT:
 * the waterfall wants every pixel of the scarce axis, and the plot is narrower
 * than the screen anyway once the bins are drawn at whole pixels. Upright they
 * are the strip the other views have. */
void zm_build(lv_obj_t *body, bool wide)
{
    zm_forget();
    s_wide = wide;
    s_dirty = true;

    if (wide) {
        lv_obj_set_flex_flow(body, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_column(body, 16, LV_PART_MAIN);
        plot_build(body);
    }

    lv_obj_t *tel = esp_card(body);
    lv_obj_set_style_pad_all(tel, wide ? 14 : 20, LV_PART_MAIN);
    lv_obj_set_flex_flow(tel, wide ? LV_FLEX_FLOW_COLUMN : LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_row(tel, wide ? 10 : 14, LV_PART_MAIN);
    lv_obj_set_style_pad_column(tel, 20, LV_PART_MAIN);
    if (wide) {
        lv_obj_set_size(tel, 210, LV_PCT(100));
    } else {
        lv_obj_set_height(tel, LV_SIZE_CONTENT);
        lv_obj_set_flex_align(tel, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START);
    }

    /* ‹ › STAND BY THE CENTRE THEY MOVE, not on the bar, which is one row
     * (build_face). Upright they flank it on its own line, and the peak, the
     * rate and the chip share the line under it -- four columns do not fit
     * 476 px with a frequency in each. Sideways the column is 210 px, too
     * narrow to flank a frequency, so they are a pair under it. */
    if (!wide) {
        lv_obj_t *dn = esp_icon_chip(tel, LV_SYMBOL_LEFT);
        lv_obj_add_event_cb(dn, step_cb, LV_EVENT_CLICKED, (void *)(intptr_t)-1);
    }
    lv_obj_t *c1 = esp_stat_col(tel, !wide);
    if (wide) {
        /* The chip's dot rides on the centre's tag line: the column is full
         * once the arrows are in it, and the tag line has room to spare. */
        lv_obj_set_width(c1, LV_PCT(100));
        lv_obj_t *tagrow = lv_obj_create(c1);
        lv_obj_set_size(tagrow, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_style_bg_opa(tagrow, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_border_width(tagrow, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_all(tagrow, 0, LV_PART_MAIN);
        lv_obj_set_scrollable(tagrow, false);
        lv_obj_set_flex_flow(tagrow, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(
            tagrow, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        esp_stat_tag(tagrow, T(T_CENTRE));
        s_dot = esp_status(tagrow, chip_name());
    } else {
        esp_stat_tag(c1, T(T_CENTRE));
    }
    s_centre_lbl = value_label(c1, wide ? &aether_font_26 : &aether_font_32);
    lv_obj_set_style_text_color(s_centre_lbl, lv_color_hex(C_ACCENT), LV_PART_MAIN);
    if (!wide) {
        lv_obj_set_flex_align(c1, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_t *up = esp_icon_chip(tel, LV_SYMBOL_RIGHT);
        lv_obj_add_event_cb(up, step_cb, LV_EVENT_CLICKED, (void *)(intptr_t)1);
    } else {
        lv_obj_t *pair = lv_obj_create(tel);
        lv_obj_set_size(pair, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_style_bg_opa(pair, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_border_width(pair, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_all(pair, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_column(pair, OS_CHIP_GAP, LV_PART_MAIN);
        lv_obj_set_scrollable(pair, false);
        lv_obj_set_flex_flow(pair, LV_FLEX_FLOW_ROW);
        lv_obj_t *dn = esp_icon_chip(pair, LV_SYMBOL_LEFT);
        lv_obj_add_event_cb(dn, step_cb, LV_EVENT_CLICKED, (void *)(intptr_t)-1);
        lv_obj_t *up = esp_icon_chip(pair, LV_SYMBOL_RIGHT);
        lv_obj_add_event_cb(up, step_cb, LV_EVENT_CLICKED, (void *)(intptr_t)1);
    }

    lv_obj_t *c2 = esp_stat_col(tel, !wide);
    if (!wide) {
        lv_obj_set_flex_in_new_track(c2, true);
    }
    esp_stat_tag(c2, T(T_PEAK));
    s_peak = value_label(c2, &aether_font_26);
    s_peak_sub = sub_label(c2);

    lv_obj_t *c4 = NULL;
    if (!wide) {
        c4 = esp_stat_col(tel, false);
        esp_stat_tag(c4, T(T_FFTS));
        s_rate = value_label(c4, &aether_font_26);
        s_dot = esp_status(tel, chip_name());
    }

    if (wide) {
        lv_obj_t *c3 = esp_stat_col(tel, false);
        esp_stat_tag(c3, T(T_BIN));
        s_bin = value_label(c3, &aether_font_26);
        c4 = esp_stat_col(tel, false);
        esp_stat_tag(c4, T(T_FFTS));
        s_rate = value_label(c4, &aether_font_26);
    }

    if (!wide) {
        plot_build(body);
    }

    lv_obj_update_layout(lv_obj_get_parent(body));
    wf_place();
    telemetry_paint();
}
