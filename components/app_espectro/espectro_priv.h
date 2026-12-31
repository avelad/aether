/*
 * Espectro's two halves, private to the component.
 *
 * app_espectro.c is the shell of the screen -- the bar of chips, the options
 * sheet, the 2.4 GHz view on the nRF24 -- and espectro_subghz.c is the sub-GHz
 * view on the CC1101. They share the look (palette, chips, cards, the way text
 * and rectangles are drawn onto the stage) through the helpers below, and
 * nothing else: each half owns its radio, its plot and its telemetry.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lvgl.h"
#include "os_palette.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The palette both halves draw with. */
#define C_GRID    0x1f252e
#define C_ACCENT  OS_C_LINK
#define C_CHIP_ON OS_C_BLUE
#define C_YELLOW  0xffd60a

/* How tall one waterfall row is drawn, and the tallest canvas we will need.
 *
 * THE CANVAS IS NEVER STRETCHED BY A FRACTION. Stretching N data rows onto a
 * plot of some other height gives some rows one pixel and their neighbours
 * two, which turned a legible band into a mush of speckle in the simulator. A
 * row is WF_ROW_PX tall and a column a whole number of pixels wide. */
#define WF_ROW_PX 4
#define WF_MAX_H  640

extern const uint32_t ESP_THERMAL[9];

const char *esp_T(int id);
void esp_draw_text(lv_layer_t *layer, const char *txt, int32_t x, int32_t y, uint32_t colour,
    const lv_font_t *font, lv_text_align_t align);
void esp_fill(
    lv_layer_t *layer, int32_t x1, int32_t y1, int32_t x2, int32_t y2, uint32_t colour, lv_opa_t opa);
lv_obj_t *esp_card(lv_obj_t *parent);
lv_obj_t *esp_icon_chip(lv_obj_t *parent, const char *sym);
lv_obj_t *esp_stat_col(lv_obj_t *parent, bool grow);
void esp_stat_tag(lv_obj_t *parent, const char *txt);
/* The dot and the chip's name at the end of the telemetry strip. */
lv_obj_t *esp_status(lv_obj_t *tel, const char *chip);

/* --- the sub-GHz half ------------------------------------------------------ */

/* Bands. The value is what NVS stores, so new ones go at the end; the order
 * the picker shows is sg_bands()'. ESP_BAND_24 is 2.4 GHz occupancy -- on the
 * nRF24, or on the LR2021 when there is no keyboard -- and the only one
 * app_espectro.c draws itself; every other band is this half's, on the CC1101
 * or the LR2021. */
enum {
    ESP_BAND_24 = 0,
    ESP_BAND_315,
    ESP_BAND_433,
    ESP_BAND_868,
    ESP_BAND_915,
    ESP_BAND_PANORAMA,      /* the CC1101's three-segment panorama */
    ESP_BAND_LR24,          /* 2.4 GHz in dBm, LR2021 */
    ESP_BAND_LRSUB,         /* 87.5-1500 MHz unbroken, the LR2021's LF path */
    ESP_BAND_LRHF,          /* 1.5-2.74 GHz, the LR2021's HF path */
    ESP_BAND_SXSUB,         /* 100-1100 MHz, V1's SX1262 */
    ESP_BAND_SDR,           /* the co-processor's receiver, in dBFS */
    ESP_BAND_COUNT,
};

/* Which radio measures a band on the hardware that is here. THE KEYBOARD'S
 * RADIOS COME FIRST where both could: they leave Meshtastic listening, and the
 * LoRa chip -- an LR2021, or V1's SX1262 -- is Meshtastic's radio. It serves
 * the bands nothing on the keyboard can, and every sub-GHz band when there is
 * no keyboard. */
typedef enum {
    ESP_SRC_NONE = 0,
    ESP_SRC_NRF24,
    ESP_SRC_CC1101,
    ESP_SRC_LORA,
    ESP_SRC_SDR,     /* the co-processor's own receiver (svc_sdr) */
} esp_src_t;
esp_src_t sg_band_source(int band);
/* The bands this hardware offers, in the picker's order; returns how many. */
int sg_bands(int *out, int cap);
/* The picker's row for a band: 0 single sub-GHz bands, 1 wide sweeps, 2 2.4 GHz. */
int sg_band_row(int band);
/* Where to go when the remembered band is not on offer. */
int sg_band_default(void);

const char *sg_band_label(int band);
/* The LoRa chip's name, for the status bar: "LR2021" or "SX1262". */
const char *esp_lora_name(void);

bool sg_start(int band);
void sg_stop(void);
/* The band running and the radio measuring it; -1 / ESP_SRC_NONE when off. */
int sg_band(void);
esp_src_t sg_source(void);

/* Build the telemetry strip and the plot inside `body`. */
void sg_build(lv_obj_t *body, bool wide, int view, bool paused);
void sg_tick(bool paused);
void sg_set_view(int view);
/* The Wi-Fi layer was switched (esp_nets_set): only the LR2021's 2.4 GHz
 * draws it on this half. */
void sg_nets_changed(void);
/* Forget every object pointer: the face is being torn down. */
void sg_forget(void);
void sg_free(void);

/* Where a zoom into the running band should be centred, 0 when none runs. */
uint32_t sg_focus_hz(void);

/* How long the maximum is held, the one sub-GHz setting. */
uint8_t sg_hold(void);
void sg_set_hold(uint8_t idx);

/* The co-processor SDR's two settings: the capture width (svc_sdr_view_t)
 * and the stretch swept (SDR_RANGE_*). Changing either is a restart of the
 * band. */
enum {
    SDR_RANGE_FULL = 0,  /* the receiver's lower band: 1850-2700 MHz, 2095-2700 on a C5 */
    SDR_RANGE_ISM,       /* 2400-2483.5 */
    SDR_RANGE_B1,        /* 2110-2170, the LTE 2100 downlink */
    SDR_RANGE_B7,        /* 2620-2690, the LTE 2600 downlink */
    SDR_RANGE_WIFI5,     /* 5150-5895, the 5 GHz Wi-Fi channels: a C5 only */
    SDR_RANGE_HIGH,      /* 4720-6200, the whole of the C5's upper band */
    SDR_RANGE_COUNT
};
uint8_t sg_sdr_width(void);
void sg_sdr_set_width(uint8_t w);
uint8_t sg_sdr_range(void);
void sg_sdr_set_range(uint8_t r);
/* How many of them the board's co-processor has: the first ones. */
int sg_sdr_ranges(void);

/* The occupancy view's colour-scale top as drawn, per-mille. */
uint16_t esp_occ_top_permille(void);

/* --- the Wi-Fi layer (espectro_nets.c) ------------------------------------ */

/* The lane above a 2.4 GHz plot: two rows of brackets. */
#define ESP_NETS_LANE_ROW 26
#define ESP_NETS_LANE_H   (2 * ESP_NETS_LANE_ROW + 6)
#define ESP_C_NET         0x8fb4ff   /* a bracket's label            */
#define ESP_C_NET_HOT     0xcfe0ff   /* ...when it covers the cursor */

/* Where a plot puts its channels (2400 MHz + n): the left edge of channel
 * `ch`; `ch` may be one past the last drawn, for the right edge. */
typedef struct {
    int32_t (*x_of)(void *ctx, int ch);
    void *ctx;
    int lo, hi;              /* channels drawn */
    int32_t py1, py2;        /* the plot; the lane is the ESP_NETS_LANE_H above py1 */
} esp_nets_axis_t;

bool esp_nets_on(void);
void esp_nets_set(bool on);
/* Re-read svc_scan's table. Paused views do not call it: bars from one
 * moment under networks from another would be a picture of nothing. */
void esp_nets_collect(void);
void esp_nets_forget(void);
/* The lane is there only while there is something to put in it. */
bool esp_nets_lane(void);
/* Brackets in the lane and, with `wash`, a faint band behind the bars. */
void esp_nets_draw(lv_layer_t *layer, const esp_nets_axis_t *ax, int cursor, bool wash);
/* Who covers channel `ch`, for the telemetry. */
void esp_nets_text(int ch, char *out, size_t cap);

/* --- the zoom (espectro_zoom.c) ------------------------------------------- */

/* A narrow window transformed by the LR2021 itself (board_lora_fft_*). It is
 * offered on every sub-GHz band when the LR2021 is here, whichever radio
 * sweeps the band: the wide view finds a signal, the zoom looks at it. */
bool zm_available(int band);
bool zm_start(uint32_t centre_hz);
void zm_stop(void);
bool zm_running(void);
uint32_t zm_centre(void);
void zm_set_centre(uint32_t hz);
/* 0: ±125 kHz (250 kS/s), 1: ±62.5 kHz (125 kS/s). */
uint8_t zm_span(void);
void zm_set_span(uint8_t idx);
const char *zm_span_label(void);
/* Move by the filter's half-width, -1 down, +1 up. */
void zm_step(int dir);
void zm_build(lv_obj_t *body, bool wide);
void zm_tick(bool paused);
void zm_forget(void);
void zm_free(void);

#ifdef __cplusplus
}
#endif
