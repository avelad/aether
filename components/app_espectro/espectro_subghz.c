/*
 * Espectro, sub-GHz: the CC1101 as a swept receiver.
 *
 * WHAT IS DIFFERENT FROM THE 2.4 GHz HALF, AND WHY THE SCREEN SAYS SO. The
 * nRF24 gives one bit per channel, so that view draws occupancy and never
 * power. The CC1101 gives an RSSI in dBm for every step, so this one has a real
 * power axis -- and three readings on it: the last sweep (bars), the maximum
 * held over a few seconds (a white mark: a remote is a burst a sweep can miss),
 * and the floor each step has learned (a dashed mark: a cellular downlink is
 * the floor of its step, not a signal). components/spec_acc keeps them.
 *
 * STEP AND FILTER FOLLOW MEASURED SETTLING (V1;
 * docs/apps/ESPECTRO.md):
 * a step costs ~250 us of SPI and settling plus a dwell the receive filter
 * dictates -- 812 kHz ~200 us, 203 kHz ~400, 101 kHz ~600, 58 kHz ~800 --
 * once the data rate stops being the bottleneck (flipper_subghz_chip.c). Each
 * band's step and filter follow from how wide it is and how often it should
 * refresh: 433 ISM at 25 kHz steps sweeps 13 times a second.
 *
 * THE PANORAMA USES FLIPPER'S EXTENDED SOFTWARE BANDS: 281-361, 378-481
 * and 749-962 MHz (Momentum/Unleashed furi_hal_subghz_is_frequency_valid).
 * These limits are not a measurement of this module's sensitivity. The
 * excluded 361-378 and 481-749 MHz intervals are hatched. A linear axis
 * would give half the plot to the 315 MHz hole and leave the 433 band five
 * pixels wide, so the axis is BROKEN: each hole is a hatched strip of fixed
 * width, and tapping it identifies an interval outside the sweep.
 *
 * THE LR2021 DRAWS ON THE SAME AXIS. It is Meshtastic's LoRa chip, not the
 * keyboard's, and it reads an RSSI in dBm per step too (board_lora_spectrum_*,
 * the same snapshot): so the same half draws it. It adds what the keyboard
 * cannot -- 87.5-1500 MHz in ONE segment on its LF path, 1.5-2.74 GHz on its HF
 * path (lr2021-sdr measured both well past the datasheet's 150-960 MHz and
 * 1.5-2.5 GHz, and so did V1, ESPECTRO §8.1) and 2.4 GHz in dBm rather than
 * the nRF24's one bit -- and, with no keyboard,
 * it takes the fine bands as well. Where both radios could measure a band the
 * keyboard's wins (sg_band_source), because borrowing the LR2021 stops
 * Meshtastic for as long as the band is open, and the telemetry says so.
 */
#include "espectro_priv.h"

#include <stdio.h>
#include <string.h>

#include "aether_font.h"
#include "board.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "os_i18n.h"
#include "os_ui.h"
#include "spec_acc.h"
#include "svc_sdr.h"

#include "app_espectro_i18n_T.inc"

static const char *T(int id)
{
    const char *s = T_STR[os_i18n_lang()][id];
    return s ? s : T_STR[OS_LANG_EN][id];
}

/* ------------------------------------------------------------------ bands */

typedef struct {
    uint32_t lo_khz, hi_khz;
} seg_t;

typedef struct {
    uint8_t nseg;
    seg_t seg[3];
    uint32_t step_khz;
    uint8_t chanbw;       /* MDMCFG4 top nibble: the receive filter */
    uint16_t rbw_khz;      /* the same, for the screen */
    uint16_t dwell_us;
    uint8_t row_sweeps;
    /* The same band on the LR2021: its filter (one of the chip's own, in kHz,
     * so what the screen says is what the chip uses) and the wait before the
     * first read. 0 = the LR2021 does not measure this band. */
    uint16_t lr_rbw_khz;
    uint16_t lr_dwell_us;
    uint8_t marks;        /* MARKS_*: what is labelled under a one-segment axis */
    /* The same band on V1's SX1262: its filter in hertz, one of the chip's
     * own, and the wait before the first read. 0 = it does not measure it. */
    uint32_t sx_rbw_hz;
    uint16_t sx_dwell_us;
} band_t;

enum {
    MARKS_NONE = 0,
    MARKS_LF,
    MARKS_WIFI,
    MARKS_HF
};

/* Index = ESP_BAND_*; ESP_BAND_24 is the nRF24's and has no row here. Rates on
 * V1: 433 12.9 Hz, 868 7.8, 915 10.7; the 532-step panorama 3.7 Hz
 * (300-320 swept 13.9; the 315 band starts at 281 with the panorama, for the
 * Spanish gate remotes below the datasheet's floor). Rows are kept at about four a
 * second. */
/* The LR2021's filters are the nearest of its own at or above the CC1101's.
 * Its dwell is a floor: a step that has not settled reads again (board.cpp),
 * so too short a dwell costs time, never a wrong reading. 2.4 GHz is 101 steps
 * of 1 MHz under a 1.1 MHz filter; 87.5-1500 is 566 of 2.5 MHz and 1.5-2.74 GHz
 * 497 under 2.67 MHz, so the steps touch, nothing between them goes unheard,
 * and both fit BOARD_SPECTRUM_STEPS_MAX. */
/* Not const: the SDR's row is filled in from its settings at each start
 * (sdr_band_fill). The others never change. */
static band_t BANDS[ESP_BAND_COUNT] = {
    [ESP_BAND_315] = {1, {{281000, 320000}}, 200, 0x80, 203, 400, 2, 222, 100, 0, 234300, 0},
    [ESP_BAND_433] = {1, {{433050, 434775}}, 25, 0xF0, 58, 800, 3, 59, 150, 0, 58600, 100},
    [ESP_BAND_868] = {1, {{863000, 870000}}, 50, 0xC0, 101, 600, 2, 111, 100, 0, 117300, 0},
    [ESP_BAND_915] = {1, {{902000, 928000}}, 200, 0x80, 203, 400, 3, 222, 100, 0, 234300, 0},
    [ESP_BAND_PANORAMA] = {3, {{281000, 361000}, {378000, 481000}, {749000, 962000}}, 750, 0x00, 812, 200, 1,
        0, 0, 0},
    [ESP_BAND_LR24] = {1, {{2400000, 2500000}}, 1000, 0, 0, 0, 4, 1111, 100, MARKS_WIFI},
    /* The LF path from 87.5 MHz, just above where the synthesizer locks under
     * this filter (86.7 MHz on V1; a narrow one reaches 84.3), to 1.5 GHz, where the HF path
     * takes over; the HF path to 2.74 GHz, the last frequency its synthesiser
     * locks on (lr2021-sdr, research/rx-range-and-gain). */
    [ESP_BAND_LRSUB] = {1, {{87500, 1500000}}, 2500, 0, 0, 0, 1, 2666, 100, MARKS_LF},
    [ESP_BAND_LRHF] = {1, {{1500000, 2740000}}, 2500, 0, 0, 0, 1, 2666, 100, MARKS_HF},
    /* V1's SX1262: 100-1100 MHz, measured to lock and hear past its
     * datasheet's 150-960 (ESPECTRO §8.6). Its widest filter is 467 kHz, so
     * 2.5 MHz steps leave gaps -- a fifth of the band is heard -- for ~7 sweeps
     * a second; touching steps would be 2,100 of them, past the snapshot. */
    [ESP_BAND_SXSUB] = {1, {{100000, 1100000}}, 2500, 0, 0, 0, 1, 0, 0, MARKS_LF, 467000, 0},
    /* The co-processor's receiver (ESPECTRO §10): its stretch and step come
     * from the range setting, its filter is the step itself -- a step is the
     * sum of the FFT bins inside it. */
    [ESP_BAND_SDR] = {1, {{1850000, 2700000}}, 2000, 0, 2000, 0, 1, 0, 0, MARKS_HF},
};

/* ------------------------------------------------------------- the SDR */

#define SDR_GAIN 60 /* a receiver gain index (svc_sdr_start) */

static uint8_t s_sdr_width = SVC_SDR_VIEW_40;
static uint8_t s_sdr_range = SDR_RANGE_FULL;

uint8_t sg_sdr_width(void)
{
    return s_sdr_width;
}
void sg_sdr_set_width(uint8_t w)
{
    s_sdr_width = w < SVC_SDR_VIEW_COUNT ? w : SVC_SDR_VIEW_40;
}
uint8_t sg_sdr_range(void)
{
    return s_sdr_range;
}
void sg_sdr_set_range(uint8_t r)
{
    s_sdr_range = r < SDR_RANGE_COUNT ? r : SDR_RANGE_FULL;
}

/* The whole range in 2 MHz steps is 426 of them; a downlink or the ISM band
 * in 250 kHz steps is 241 to 335. A step narrower than the FFT's bin would
 * repeat a bin, so the 10 MHz view's 7.8 kHz bins and the 40 MHz view's
 * 39 kHz both sit well inside either. */
static void sdr_band_fill(void)
{
    static const struct {
        uint32_t lo, hi, step;
        uint8_t marks;
    } R[SDR_RANGE_COUNT] = {
        [SDR_RANGE_FULL] = {1850000, 2700000, 2000, MARKS_HF},
        [SDR_RANGE_ISM] = {2400000, 2483500, 250, MARKS_WIFI},
        [SDR_RANGE_B1] = {2110000, 2170000, 250, MARKS_NONE},
        [SDR_RANGE_B7] = {2620000, 2690000, 250, MARKS_NONE},
    };
    band_t *b = &BANDS[ESP_BAND_SDR];
    b->seg[0].lo_khz = R[s_sdr_range].lo;
    b->seg[0].hi_khz = R[s_sdr_range].hi;
    b->step_khz = R[s_sdr_range].step;
    b->rbw_khz = (uint16_t)R[s_sdr_range].step;
    b->marks = R[s_sdr_range].marks;
}

typedef struct {
    uint32_t khz;
    const char *tag;
} landmark_t;

/* Where an antenna path is matched, marked under the panorama's axis. */
static const landmark_t ANT[4] = {
    {315000, "315"},
    {433920, "433"},
    {868300, "868"},
    {915000, "915"},
};

/* The LoRa chip's wide sweep: the matched antenna paths and Mode S's
 * 1090 MHz, where the ADS-B app listens on the same chip. */
static const landmark_t LF_MARKS[5] = {
    {315000, "315"},
    {433920, "433"},
    {868300, "868"},
    {915000, "915"},
    {1090000, "ADS-B"},
};

/* The Wi-Fi channels the nRF24's view marks, under the 2.4 GHz dBm axis. */
static const landmark_t WIFI_MARKS[3] = {
    {2412000, "W1"},
    {2437000, "W6"},
    {2462000, "W11"},
};

/* Landmarks of 1.5-2.74 GHz: GNSS L1, the LTE 1800, 2100 and 2600 downlinks
 * (bands 3, 1 and 7, centres), and the 2.4 GHz ISM band's middle. */
static const landmark_t HF_MARKS[5] = {
    {1575420, "L1"},
    {1842500, "B3"},
    {2140000, "B1"},
    {2441750, "ISM"},
    {2655000, "B7"},
};

esp_src_t sg_band_source(int band)
{
    const bool kbd = board_keyboard_present();
    const bool lr = board_lora_spectrum_available();      /* an LR2021 */
    const bool sx = !lr && board_lora_sweep_available(); /* V1's SX1262 */
    switch (band) {
    case ESP_BAND_24:
            /* Occupancy: the RPD's bit, or the LR2021's dBm over a threshold. */
        if (kbd) {
            return ESP_SRC_NRF24;
        }
        if (lr) {
            return ESP_SRC_LORA;
        }
        return ESP_SRC_NONE;
    case ESP_BAND_PANORAMA:
        return kbd ? ESP_SRC_CC1101 : ESP_SRC_NONE;
    case ESP_BAND_315:
    case ESP_BAND_433:
    case ESP_BAND_868:
    case ESP_BAND_915:
        if (kbd) {
            return ESP_SRC_CC1101;
        }
        return lr || sx ? ESP_SRC_LORA : ESP_SRC_NONE;
    case ESP_BAND_SXSUB:
        return sx ? ESP_SRC_LORA : ESP_SRC_NONE;
    case ESP_BAND_LR24:
    case ESP_BAND_LRSUB:
    case ESP_BAND_LRHF:
        return lr ? ESP_SRC_LORA : ESP_SRC_NONE;
    case ESP_BAND_SDR:
        return svc_sdr_supported() ? ESP_SRC_SDR : ESP_SRC_NONE;
    default:
        return ESP_SRC_NONE;
    }
}

int sg_bands(int *out, int cap)
{
    /* By frequency, in three rows (sg_band_row()): the single bands, the wide
     * sweeps, 2.4 GHz. Where both radios offer a view the keyboard's comes
     * first, as sg_band_source() prefers it. */
    static const int ORDER[] = {
        ESP_BAND_315,
        ESP_BAND_433,
        ESP_BAND_868,
        ESP_BAND_915,
        ESP_BAND_PANORAMA,
        ESP_BAND_LRSUB,
        ESP_BAND_SXSUB,
        ESP_BAND_LRHF,
        ESP_BAND_SDR,
        ESP_BAND_24,
        ESP_BAND_LR24,
    };
    int n = 0;
    for (unsigned i = 0; i < sizeof ORDER / sizeof ORDER[0] && n < cap; i++) {
        if (sg_band_source(ORDER[i]) != ESP_SRC_NONE) {
            out[n++] = ORDER[i];
        }
    }
    return n;
}

int sg_band_row(int band)
{
    switch (band) {
    case ESP_BAND_315:
    case ESP_BAND_433:
    case ESP_BAND_868:
    case ESP_BAND_915:
        return 0;
    case ESP_BAND_PANORAMA:
    case ESP_BAND_LRSUB:
    case ESP_BAND_SXSUB:
    case ESP_BAND_LRHF:
    case ESP_BAND_SDR:
        return 1;
    default:
        return 2;
    }
}

int sg_band_default(void)
{
    /* 2.4 GHz occupancy where something measures it; V1's SX1262 alone has
     * no 2.4 GHz, and opens on its wide sweep. */
    if (sg_band_source(ESP_BAND_24) != ESP_SRC_NONE || sg_band_source(ESP_BAND_SXSUB) == ESP_SRC_NONE) {
        return ESP_BAND_24;
    }
    return ESP_BAND_SXSUB;
}

const char *esp_lora_name(void)
{
    return board_lora_kind() == BOARD_LORA_SX1262 ? "SX1262" : "LR2021";
}

const char *sg_band_label(int band)
{
    /* With the keyboard the LR2021's views stand beside its own and have to
     * say which is which; alone they are simply the panorama. 2.4 GHz in dBm
     * always says so: occupancy is "2.4 GHz" on either radio. */
    const bool kbd = board_keyboard_present();
    switch (band) {
    case ESP_BAND_24:
        return T(T_BAND_24);
    case ESP_BAND_315:
        return "315 MHz";
    case ESP_BAND_433:
        return "433 MHz";
    case ESP_BAND_868:
        return "868 MHz";
    case ESP_BAND_915:
        return "915 MHz";
    case ESP_BAND_PANORAMA:
        return T(T_PANORAMA);
    case ESP_BAND_LR24:
        return T(T_BAND_24_DB);
    case ESP_BAND_LRSUB:
        return kbd ? "87.5–1500 MHz" : T(T_PANORAMA);
    case ESP_BAND_SXSUB:
        return kbd ? "100–1100 MHz" : T(T_PANORAMA);
    case ESP_BAND_LRHF:
        return T(T_BAND_HF);
    case ESP_BAND_SDR:
        return T(T_BAND_SDR);
    default:
        return "";
    }
}

/* ------------------------------------------------------------------ state */

enum {
    VIEW_BARS = 0,
    VIEW_WATERFALL = 1
};

static int s_band = -1;
static esp_src_t s_src;                    /* the radio measuring s_band */
static uint16_t s_n;                       /* steps */
EXT_RAM_BSS_ATTR static uint32_t s_freq[BOARD_SPECTRUM_STEPS_MAX];
static uint8_t s_seg_of[BOARD_SPECTRUM_STEPS_MAX];
static uint16_t s_seg_first[3];            /* first step of each segment */
static uint8_t s_hold = 1;                /* 1 s / 3 s / 10 s */

EXT_RAM_BSS_ATTR static board_spectrum_snapshot_t s_snap;
static int8_t *s_rows;                    /* WF rows * s_n, PSRAM */
static uint8_t *s_cvbuf;
static uint32_t s_seen_rows;
static bool s_wf_dirty;
/* The sweep count the plot was last invalidated for: a tick with nothing new
 * -- paused, or between the panorama's five sweeps a second -- redraws
 * nothing (a redraw of the plot is ~50 ms of the LVGL task on V1). */
static uint32_t s_drawn_sweeps = UINT32_MAX;

static bool s_wide;
static int s_view;
/* What the telemetry reads: a step, a hole (-2 - hole index), or -1 for the
 * peak. */
static int s_cursor = -1;

static lv_obj_t *s_stage, *s_canvas;
static lv_obj_t *s_big, *s_sub;            /* s_sub: portrait only */
static lv_obj_t *s_now, *s_max, *s_floor;  /* landscape only */
static lv_obj_t *s_now_col, *s_max_col, *s_floor_col;
static lv_obj_t *s_note_col, *s_note;      /* the hole's explanation */
static lv_obj_t *s_rate, *s_dot;
static lv_obj_t *s_net_col, *s_net;        /* the Wi-Fi layer's networks */
static lv_obj_t *s_spring;                 /* gives way to s_net_col */

uint8_t sg_hold(void)
{
    return s_hold;
}
void sg_set_hold(uint8_t idx)
{
    s_hold = idx > 2 ? 2 : idx;
}

/* The window of the maximum, in waterfall rows, from the rate actually being
 * measured -- a nominal one would make "3 s" mean something else on every
 * band. */
static uint16_t win_rows(void)
{
    static const uint8_t SECS[3] = {1, 3, 10};
    const band_t *b = &BANDS[s_band];
    uint32_t rate_x10 = s_snap.rate_x10 ? s_snap.rate_x10 : 50;
    uint32_t rows = (uint32_t)SECS[s_hold] * rate_x10 / (10u * b->row_sweeps);
    return (uint16_t)(rows ? rows : 1);
}

/* ---------------------------------------------------------------- radio */

static bool sx_sweeps(void)
{
    return s_src == ESP_SRC_LORA && board_lora_kind() == BOARD_LORA_SX1262;
}

static uint16_t rbw_khz_of(const band_t *b)
{
    if (sx_sweeps()) {
        return (uint16_t)((b->sx_rbw_hz + 500u) / 1000u);
    }
    return s_src == ESP_SRC_LORA ? b->lr_rbw_khz : b->rbw_khz; /* the SDR's is its step */
}

bool sg_start(int band)
{
    if (band <= ESP_BAND_24 || band >= ESP_BAND_COUNT) {
        return false;
    }
    const esp_src_t src = sg_band_source(band);
    if (src != ESP_SRC_CC1101 && src != ESP_SRC_LORA && src != ESP_SRC_SDR) {
        return false;
    }
    if (band == ESP_BAND_SDR) {
        sdr_band_fill();
    }
    const band_t *b = &BANDS[band];
    s_band = band;
    s_src = src;
    s_n = 0;
    for (uint8_t sgi = 0; sgi < b->nseg; sgi++) {
        s_seg_first[sgi] = s_n;
        for (uint32_t k = b->seg[sgi].lo_khz; k <= b->seg[sgi].hi_khz; k += b->step_khz) {
            if (s_n == BOARD_SPECTRUM_STEPS_MAX) {
                return false;
            }
            s_freq[s_n] = k * 1000u;
            s_seg_of[s_n] = sgi;
            s_n++;
        }
        /* Include the upper edge even when it is between regular steps. */
        if (s_freq[s_n - 1] != b->seg[sgi].hi_khz * 1000u) {
            if (s_n == BOARD_SPECTRUM_STEPS_MAX) {
                return false;
            }
            s_freq[s_n] = b->seg[sgi].hi_khz * 1000u;
            s_seg_of[s_n++] = sgi;
        }
    }
    s_cursor = -1;
    s_seen_rows = 0;
    s_drawn_sweeps = UINT32_MAX;
    memset(&s_snap, 0, sizeof s_snap);

    if (!s_rows) {
        s_rows =
            heap_caps_malloc((size_t)(WF_MAX_H / WF_ROW_PX) * BOARD_SPECTRUM_STEPS_MAX, MALLOC_CAP_SPIRAM);
    }
    if (s_src == ESP_SRC_SDR) {
        /* A FIXED GAIN, NOT THE AGC. The AGC settles per burst on whatever is
         * strongest in it, so the floor jumped up to 15 dB from one burst to
         * the next across a sweep; index 60 kept it within a few dB, read B1
         * 36 dB over it and clipped nothing with a 0 dBm carrier on the same
         * board (V1, ESPECTRO §10.3). */
        return svc_sdr_start(s_freq, s_n, (svc_sdr_view_t)s_sdr_width, SDR_GAIN, b->row_sweeps);
    }
    if (sx_sweeps()) {
        return board_lora_spectrum_start(s_freq, s_n, b->sx_rbw_hz, b->sx_dwell_us, b->row_sweeps);
    }
    if (s_src == ESP_SRC_LORA) {
        return board_lora_spectrum_start(
            s_freq, s_n, (uint32_t)b->lr_rbw_khz * 1000u, b->lr_dwell_us, b->row_sweeps);
    }
    return board_subghz_spectrum_start(s_freq, s_n, b->chanbw, b->dwell_us, b->row_sweeps);
}

void sg_stop(void)
{
    /* Both: stopping one that is not running costs nothing, and the source a
     * band had may not be the one it has now (the keyboard came or went). */
    board_subghz_spectrum_stop();
    board_lora_spectrum_stop();
    svc_sdr_stop();
    s_band = -1;
    s_src = ESP_SRC_NONE;
}

int sg_band(void)
{
    return s_band;
}

/* Where the zoom should look: the pinned step, else the sweep's peak, else
 * the middle of the band. */
uint32_t sg_focus_hz(void)
{
    if (s_band <= ESP_BAND_24 || !s_n) {
        return 0;
    }
    if (s_cursor >= 0 && s_cursor < s_n) {
        return s_freq[s_cursor];
    }
    if (s_snap.n && s_snap.peak < s_n && s_snap.max[s_snap.peak] > -128) {
        return s_freq[s_snap.peak];
    }
    return s_freq[s_n / 2];
}
esp_src_t sg_source(void)
{
    return s_src;
}

void sg_free(void)
{
    free(s_rows);
    s_rows = NULL;
    free(s_cvbuf);
    s_cvbuf = NULL;
}

/* -------------------------------------------------------------- geometry */

#define GUT_LEFT       58
#define GUT_BOTTOM     46
#define LANDMARK_GAP   8
#define LANDMARK_ROW_H 22
#define LANDMARK_MAX   5
#define UNIT_HEADER_H  22
#define DB_TOP         (-30)
#define DB_BOTTOM      (-115)

typedef struct {
    int32_t px1, py1, px2, py2;
    int pitch, bw;
    int gap;          /* pixels per hole */
    int gap_cols;     /* the same, in canvas columns */
    int ncols;
    int seg_col_first[3], seg_cols[3];
    int landmark_count, landmark_rows;
    struct {
        const char *tag;
        int32_t x, left;
        int row;
    } landmark[LANDMARK_MAX];
} geom_t;

static void layout_landmarks(geom_t *g);

/* The Wi-Fi layer, on the LR2021's 2.4 GHz alone: its steps are 2400 MHz + n,
 * the channels espectro_nets.c speaks in. */
static bool lane_on(void)
{
    return s_band == ESP_BAND_LR24 && esp_nets_lane();
}

static int nholes(void)
{
    return s_band > ESP_BAND_24 ? BANDS[s_band].nseg - 1 : 0;
}

static bool geom_of(geom_t *g)
{
    if (!s_stage || s_n == 0) {
        return false;
    }
    lv_area_t a;
    lv_obj_get_content_coords(s_stage, &a);
    g->px1 = a.x1 + GUT_LEFT;
    g->py1 = a.y1 + 10;
    g->py2 = a.y2 - GUT_BOTTOM;
    const int32_t avail = (a.x2 - 8) - g->px1;
    const int holes = nholes();
    if (g->py2 - g->py1 < 40) {
        return false;
    }

    /* All frequencies are measured. A narrow display combines adjacent
     * readings into columns, keeping their maximum rather than dropping
     * steps. The three segments never share a column across a gap. */
    int pitch = (int)((avail - holes * 48) / s_n);
    if (pitch < 1) {
        pitch = 1;
    }
    if (holes && s_wide && pitch < 2) {
        pitch = 2;
    }
    /* One segment and whole pixels can leave a fifth of the plot empty (406
     * steps at 2 px in ~1000). A wider pitch then folds a few steps per column,
     * as a narrow screen already does, rather than painting nothing there. */
    if (!holes && (int32_t)pitch * s_n < avail * 9 / 10 && avail / (pitch + 1) >= s_n * 2 / 3) {
        pitch++;
    }
    g->ncols = s_n;
    const int capacity = (avail - holes * 24) / pitch;
    if (capacity < g->ncols) {
        g->ncols = capacity;
    }
    if (g->ncols < BANDS[s_band].nseg) {
        return false;
    }
    for (int sgi = 0; sgi < BANDS[s_band].nseg; sgi++) {
        const int end = sgi + 1 < BANDS[s_band].nseg ? s_seg_first[sgi + 1] : s_n;
        g->seg_col_first[sgi] = (int32_t)s_seg_first[sgi] * g->ncols / s_n;
        g->seg_cols[sgi] = (int32_t)end * g->ncols / s_n - g->seg_col_first[sgi];
        if (g->seg_cols[sgi] == 0) {
            return false;
        }
    }
    int gap = holes ? (int)((avail - (int32_t)pitch * g->ncols) / holes) : 0;
    if (gap > 64) {
        gap = 64;
    }
    if (holes && gap < 12) {
        return false;
    }
    g->pitch = pitch;
    g->gap_cols = holes ? gap / pitch : 0;
    g->gap = g->gap_cols * pitch;
    g->bw = pitch > 2 ? pitch - 1 : pitch;
    g->px2 = g->px1 + (int32_t)pitch * g->ncols + holes * g->gap;
    if (lane_on()) {
        g->py1 += ESP_NETS_LANE_H;
    }
    layout_landmarks(g);
    if (g->landmark_count) {
        /* Keep the unit in its own header, away from the references. */
        g->py1 += UNIT_HEADER_H;
        g->py2 -= (g->landmark_rows - 1) * LANDMARK_ROW_H;
    }
    return g->py2 - g->py1 >= 40;
}

static int segment_steps(int sgi)
{
    return (sgi + 1 < BANDS[s_band].nseg ? s_seg_first[sgi + 1] : s_n) - s_seg_first[sgi];
}

static int column_segment(const geom_t *g, int col)
{
    int sgi = 0;
    while (sgi + 1 < BANDS[s_band].nseg && col >= g->seg_col_first[sgi + 1]) {
        sgi++;
    }
    return sgi;
}

static int column_first(const geom_t *g, int col)
{
    const int sgi = column_segment(g, col);
    return s_seg_first[sgi] + (int32_t)(col - g->seg_col_first[sgi]) * segment_steps(sgi) / g->seg_cols[sgi];
}

static int column_end(const geom_t *g, int col)
{
    const int sgi = column_segment(g, col);
    return s_seg_first[sgi] +
           (int32_t)(col - g->seg_col_first[sgi] + 1) * segment_steps(sgi) / g->seg_cols[sgi];
}

static int32_t column_x(const geom_t *g, int col)
{
    return g->px1 + (int32_t)col * g->pitch + column_segment(g, col) * g->gap;
}

static int32_t step_x(const geom_t *g, int i)
{
    const int sgi = s_seg_of[i];
    const int col = g->seg_col_first[sgi] +
                    ((int32_t)(i - s_seg_first[sgi] + 1) * g->seg_cols[sgi] - 1) / segment_steps(sgi);
    return column_x(g, col);
}

/* A channel's left edge for the Wi-Fi lane; one past the last step is the
 * plot's right edge. */
static int32_t lane_x_cb(void *ctx, int ch)
{
    const geom_t *g = (const geom_t *)ctx;
    if (ch <= 0) {
        return step_x(g, 0);
    }
    if (ch >= s_n) {
        return step_x(g, s_n - 1) + g->pitch;
    }
    return step_x(g, ch);
}

/* Public text metrics use the same face and spacing as esp_draw_text(). */
static int32_t axis_text_width(const char *text)
{
    lv_point_t size;
    lv_text_get_size(&size, text, &aether_font_16, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return size.x;
}

static int32_t axis_text_left(const geom_t *g, int32_t x, int32_t width)
{
    int32_t left = x - width / 2;
    if (left + width > g->px2) {
        left = g->px2 - width;
    }
    if (left < g->px1) {
        left = g->px1;
    }
    return left;
}

static void layout_landmarks(geom_t *g)
{
    const band_t *b = &BANDS[s_band];
    const landmark_t *marks = NULL;
    int count = 0;
    if (nholes()) {
        marks = ANT;
        count = sizeof ANT / sizeof ANT[0];
    } else if (b->marks == MARKS_LF) {
        marks = LF_MARKS;
        count = sizeof LF_MARKS / sizeof LF_MARKS[0];
    }
    /* The fixed W1/W6/W11 only when no real network is drawn: a guide
     * beside the real thing would be two answers to one question. */
    else if (b->marks == MARKS_WIFI && !lane_on()) {
        marks = WIFI_MARKS;
        count = sizeof WIFI_MARKS / sizeof WIFI_MARKS[0];
    } else if (b->marks == MARKS_HF) {
        marks = HF_MARKS;
        count = sizeof HF_MARKS / sizeof HF_MARKS[0];
    }
    int32_t row_end[LANDMARK_MAX];
    for (int row = 0; row < LANDMARK_MAX; row++) {
        row_end[row] = g->px1 - LANDMARK_GAP;
    }
    g->landmark_count = 0;
    g->landmark_rows = 1;
    /* Tables are ordered by frequency. First available row keeps placement
     * stable across sweeps; neither RSSI nor the selected cursor affects it. */
    for (int k = 0; k < count; k++) {
        for (int i = 0; i + 1 < s_n; i++) {
            if (s_freq[i] / 1000u > marks[k].khz || s_freq[i + 1] / 1000u <= marks[k].khz ||
                s_seg_of[i] != s_seg_of[i + 1]) {
                continue;
            }
            const int32_t x = step_x(g, i);
            const int32_t width = axis_text_width(marks[k].tag);
            const int32_t left = axis_text_left(g, x, width);
            int row = 0;
            while (row + 1 < LANDMARK_MAX && left < row_end[row] + LANDMARK_GAP) {
                row++;
            }
            row_end[row] = left + width;
            const int at = g->landmark_count++;
            g->landmark[at].tag = marks[k].tag;
            g->landmark[at].x = x;
            g->landmark[at].left = left;
            g->landmark[at].row = row;
            if (row + 1 > g->landmark_rows) {
                g->landmark_rows = row + 1;
            }
            break;
        }
    }
}

/* Left edge of hole h (between segment h and h + 1). */
static inline int32_t hole_x(const geom_t *g, int h)
{
    return step_x(g, s_seg_first[h + 1]) - g->gap;
}

/* THE SDR READS dBFS. Its axis is the same height, slid up so 0 dBFS -- a
 * full-scale carrier -- is the top: what it shows is relative to its
 * converter, and every place that turns a level into a position or a colour
 * goes through this. The labels say the unit. */
#define SDR_DB_SHIFT 30
static int axis_db(int v)
{
    return s_src == ESP_SRC_SDR && v > -128 ? v - SDR_DB_SHIFT : v;
}
static const char *db_unit(void)
{
    return s_src == ESP_SRC_SDR ? "dBFS" : "dBm";
}

static inline int32_t db_y(const geom_t *g, int dbm)
{
    dbm = axis_db(dbm);
    if (dbm < DB_BOTTOM) {
        dbm = DB_BOTTOM;
    }
    if (dbm > DB_TOP) {
        dbm = DB_TOP;
    }
    return g->py2 - (int32_t)(dbm - DB_BOTTOM) * (g->py2 - g->py1) / (DB_TOP - DB_BOTTOM);
}

/* ---------------------------------------------------------------- colours */

/* Absolute, from what the bench showed: clean steps read -91 to -105 dBm
 * depending on the filter, the cellular downlink -55 to -80, a remote a metre
 * away -40 and up. White is the held maximum's, never a bar's. */
static uint32_t db_colour(int dbm)
{
    dbm = axis_db(dbm);
    if (dbm > -55) {
        return C_RED;
    }
    if (dbm > -75) {
        return C_YELLOW;
    }
    if (dbm > -90) {
        return C_GREEN;
    }
    return 0x1668c0;
}

static uint32_t db_thermal(int dbm)
{
    if (dbm <= -128) {
        return C_CARD;
    }
    dbm = axis_db(dbm);
    /* -100 -> 0, -40 -> 8. The bottom sits just under the clean floor
     * (-91 with the wide filters) so the noise is near black and anything
     * above it shows: at -110 the floor was the ramp's third step and the
     * whole waterfall came out a flat mid blue in the simulator. */
    int l = (dbm + 100) * 8 / 60;
    if (l < 0) {
        l = 0;
    }
    if (l > 8) {
        l = 8;
    }
    return ESP_THERMAL[l];
}

/* ----------------------------------------------------------------- format */

static void fmt_freq(char *out, size_t cap, uint32_t hz)
{
    const uint32_t khz = hz / 1000u;
    snprintf(out, cap, "%u.%03u MHz", (unsigned)(khz / 1000u), (unsigned)(khz % 1000u));
}

/* An axis label: MHz with only the decimals it needs -- 433.25, 433.5, 434. */
static void fmt_mhz(char *out, size_t cap, uint32_t khz)
{
    unsigned frac = (unsigned)(khz % 1000u);
    unsigned digits = 3;
    if (frac == 0) {
        snprintf(out, cap, "%u", (unsigned)(khz / 1000u));
        return;
    }
    while (frac % 10u == 0) {
        frac /= 10u;
        digits--;
    }
    snprintf(out, cap, "%u.%0*u", (unsigned)(khz / 1000u), (int)digits, frac);
}

static void fmt_db(char *out, size_t cap, int dbm)
{
    if (dbm <= -128) {
        snprintf(out, cap, "—");
    } else {
        snprintf(out, cap, "%d %s", dbm, db_unit());
    }
}

/* ----------------------------------------------------------------- drawing */

/* Diagonal hatching from short dashes: LVGL draws no clipped line, and a hole
 * must not look like a quiet band. */
static void hatch(lv_layer_t *layer, int32_t x1, int32_t y1, int32_t x2, int32_t y2)
{
    esp_fill(layer, x1, y1, x2, y2, 0x11151b, LV_OPA_COVER);
    for (int32_t y = y1; y <= y2; y += 3) {
        for (int32_t x = x1 + (int32_t)((y - y1) % 12); x <= x2; x += 12) {
            esp_fill(layer, x, y, x + 2 > x2 ? x2 : x + 2, y + 1 > y2 ? y2 : y + 1, C_BORDER, LV_OPA_COVER);
        }
    }
}

/* The dBm grid and its labels. */
static void bars_scale_draw(lv_layer_t *layer, const geom_t *g)
{
    char buf[48];
    for (int d = -40; d >= -100; d -= 20) {
        /* The same four lines on either axis, labelled in the source's unit. */
        const int v = s_src == ESP_SRC_SDR ? d + SDR_DB_SHIFT : d;
        esp_fill(layer, g->px1, db_y(g, v), g->px2, db_y(g, v), C_GRID, LV_OPA_COVER);
        snprintf(buf, sizeof buf, "%d", v);
        esp_draw_text(layer, buf, g->px1 - 8, db_y(g, v) - 10, C_DIM, &aether_font_16, LV_TEXT_ALIGN_RIGHT);
    }
    /* With the Wi-Fi lane the unit sits in the gutter beside it, clear of
     * the -40 tick and of the brackets (which start at px1). */
    int32_t unit_y;
    if (g->landmark_count) {
        unit_y = g->py1 - UNIT_HEADER_H;
    } else if (lane_on()) {
        unit_y = g->py1 - 26;
    } else {
        unit_y = g->py1 - 4;
    }
    esp_draw_text(layer, db_unit(), g->px1 - 8, unit_y, C_DIM, &aether_font_16, LV_TEXT_ALIGN_RIGHT);
}

/* One column of bars: the last sweep, the floor and the held maximum. */
static void column_draw(lv_layer_t *layer, const geom_t *g, int col)
{
    const int32_t x = column_x(g, col);
    int last = SPEC_NONE;
    int floor = SPEC_NONE;
    int maximum = SPEC_NONE;
    for (int i = column_first(g, col); i < column_end(g, col) && i < s_snap.n; i++) {
        if (s_snap.last[i] > last) {
            last = s_snap.last[i];
        }
        if (s_snap.floor[i] > floor) {
            floor = s_snap.floor[i];
        }
        if (s_snap.floor[i] > SPEC_NONE && s_snap.max[i] - s_snap.floor[i] > (int)SPEC_MARGIN_DB &&
            s_snap.max[i] > maximum) {
            maximum = s_snap.max[i];
        }
    }
    if (last > -128) {
        const int32_t y = db_y(g, last);
        esp_fill(layer, x, y, x + g->bw - 1, g->py2, db_colour(last), LV_OPA_COVER);
    }
    /* The floor every other step, so it reads as a dashed line. */
    if (floor > SPEC_NONE && (col & 1) == 0) {
        const int32_t y = db_y(g, floor);
        esp_fill(layer, x, y, x + g->bw - 1, y + 1, C_MUTED, LV_OPA_COVER);
    }
    /* The held maximum only where it stands out from the floor --
     * spec_acc's own margin. Over plain noise it sits a few dB above
     * the last sweep on every step, and drawn there it was a white
     * stipple across the whole band that meant nothing. */
    if (maximum > last) {
        const int32_t y = db_y(g, maximum);
        esp_fill(layer, x, y, x + g->bw - 1, y + 1, C_WHITE, 220);
    }
}

static void waterfall_clock_draw(lv_layer_t *layer, const geom_t *g)
{
    char buf[48];
    /* The waterfall's gutter is a clock. */
    const uint16_t rate = s_snap.rate_x10 ? s_snap.rate_x10 : 50;
    const int visible = (int)((g->py2 - g->py1) / WF_ROW_PX);
    const int span_s = (int)((uint32_t)visible * BANDS[s_band].row_sweeps * 10u / rate);
    for (int q = 0; q <= 4; q++) {
        if (q == 0) {
            snprintf(buf, sizeof buf, "%s", T(T_NOW));
        } else {
            snprintf(buf, sizeof buf, "-%ds", span_s * q / 4);
        }
        esp_draw_text(layer, buf, g->px1 - 8, g->py1 + (g->py2 - g->py1) * q / 4 - (q ? 10 : 0),
            q ? C_DIM : C_TEXT, &aether_font_16, LV_TEXT_ALIGN_RIGHT);
    }
}

static void segment_labels_draw(lv_layer_t *layer, const geom_t *g, const band_t *b)
{
    char buf[48];
    for (int sgi = 0; sgi < b->nseg; sgi++) {
        const int first = s_seg_first[sgi];
        const int last = sgi + 1 < b->nseg ? s_seg_first[sgi + 1] - 1 : s_n - 1;
        snprintf(buf, sizeof buf, "%u", (unsigned)(b->seg[sgi].lo_khz / 1000u));
        esp_draw_text(layer, buf, step_x(g, first), g->py2 + 6, C_DIM, &aether_font_16, LV_TEXT_ALIGN_LEFT);
        snprintf(buf, sizeof buf, "%u", (unsigned)(b->seg[sgi].hi_khz / 1000u));
        esp_draw_text(
            layer, buf, step_x(g, last) + g->pitch, g->py2 + 6, C_DIM, &aether_font_16, LV_TEXT_ALIGN_RIGHT);
    }
}

static void fine_ticks_draw(lv_layer_t *layer, const geom_t *g, const band_t *b)
{
    /* 48: "paso 1000 kHz · filtro 1111 kHz" is 32 bytes before its NUL. */
    char buf[48];
    /* A fine span: round-number ticks, as many as fit. */
    static const uint32_t TICK_KHZ[] = {
        100, 250, 500, 1000, 2000, 5000, 10000, 20000, 50000, 100000, 200000, 500000};
    const uint32_t span = b->seg[0].hi_khz - b->seg[0].lo_khz;
    uint32_t tick = TICK_KHZ[0];
    for (unsigned t = 0; t < sizeof TICK_KHZ / sizeof TICK_KHZ[0]; t++) {
        tick = TICK_KHZ[t];
        if (span / tick <= (s_wide ? 7u : 4u)) {
            break;
        }
    }
    for (uint32_t k = (b->seg[0].lo_khz + tick - 1) / tick * tick; k <= b->seg[0].hi_khz; k += tick) {
        const int i = (int)((k - b->seg[0].lo_khz) / b->step_khz);
        if (i >= s_n) {
            break;
        }
        const int32_t x = step_x(g, i);
        esp_fill(layer, x, g->py2 + 1, x, g->py2 + 5, C_AXIS, LV_OPA_COVER);
        fmt_mhz(buf, sizeof buf, k);
        esp_draw_text(layer, buf, axis_text_left(g, x, axis_text_width(buf)), g->py2 + 6, C_DIM,
            &aether_font_16, LV_TEXT_ALIGN_LEFT);
    }
    if (!g->landmark_count) {
        /* Step and filter, because they change what one bar means. */
        snprintf(buf, sizeof buf, T(T_STEP_RBW), (unsigned)b->step_khz, (unsigned)rbw_khz_of(b));
        esp_draw_text(layer, buf, g->px1, g->py2 + 26, 0x4a525e, &aether_font_16, LV_TEXT_ALIGN_LEFT);
        esp_draw_text(layer, "MHz", g->px2, g->py2 + 26, 0x4a525e, &aether_font_16, LV_TEXT_ALIGN_RIGHT);
    }
}

/* The landmarks under the axis, and the unit above the stage. */
static void landmarks_draw(lv_layer_t *layer, const geom_t *g)
{
    if (g->landmark_count) {
        esp_draw_text(
            layer, "MHz", g->px2, g->py1 - UNIT_HEADER_H, C_DIM, &aether_font_16, LV_TEXT_ALIGN_RIGHT);
        for (int k = 0; k < g->landmark_count; k++) {
            const int32_t x = g->landmark[k].x;
            const int32_t y = g->py2 + 24 + g->landmark[k].row * LANDMARK_ROW_H;
            esp_fill(layer, x, g->py2 + 1, x + 1, g->py2 + 5, C_ACCENT, LV_OPA_COVER);
            if (g->landmark[k].row) {
                esp_fill(layer, x, y - 6, x, y - 2, C_ACCENT, LV_OPA_COVER);
            }
            esp_draw_text(layer, g->landmark[k].tag, g->landmark[k].left, y, 0x8fb4ff, &aether_font_16,
                LV_TEXT_ALIGN_LEFT);
        }
    }
}

static void stage_draw(lv_event_t *ev)
{
    lv_layer_t *layer = lv_event_get_layer(ev);
    geom_t g;
    if (!geom_of(&g)) {
        return;
    }
    const int holes = nholes();

    if (s_view == VIEW_BARS) {
        bars_scale_draw(layer, &g);

        for (int col = 0; col < g.ncols; col++) {
            column_draw(layer, &g, col);
        }
    } else {
        waterfall_clock_draw(layer, &g);
    }

    if (lane_on()) {
        const esp_nets_axis_t ax = {lane_x_cb, &g, 0, s_n - 1, g.py1, g.py2};
        esp_nets_draw(layer, &ax, s_cursor, s_view == VIEW_BARS);
    }

    for (int h = 0; h < holes; h++) {
        const int32_t x = hole_x(&g, h);
        hatch(layer, x + 1, g.py1, x + g.gap - 2, g.py2);
        if (s_cursor == -2 - h) {
            esp_fill(layer, x, g.py1, x + g.gap - 1, g.py1 + 1, C_WHITE, LV_OPA_COVER);
            esp_fill(layer, x, g.py1, x, g.py2, C_WHITE, 200);
            esp_fill(layer, x + g.gap - 1, g.py1, x + g.gap - 1, g.py2, C_WHITE, 200);
        }
    }

    /* The axis: a baseline per segment, so the holes read as breaks. */
    const band_t *b = &BANDS[s_band];
    for (int sgi = 0; sgi < b->nseg; sgi++) {
        const int first = s_seg_first[sgi];
        const int last = sgi + 1 < b->nseg ? s_seg_first[sgi + 1] - 1 : s_n - 1;
        esp_fill(
            layer, step_x(&g, first), g.py2, step_x(&g, last) + g.pitch - 1, g.py2, C_AXIS, LV_OPA_COVER);
    }

    if (holes) {
        /* Segment edges in MHz, and where the antenna is matched. */
        segment_labels_draw(layer, &g, b);
    } else {
        fine_ticks_draw(layer, &g, b);
    }

    landmarks_draw(layer, &g);

    if (s_cursor >= 0 && s_cursor < s_n) {
        const int32_t x = step_x(&g, s_cursor);
        esp_fill(layer, x - 1, g.py1, x + g.bw, g.py1 + 1, C_WHITE, LV_OPA_COVER);
        esp_fill(layer, x - 1, g.py1, x - 1, g.py2, C_WHITE, 200);
        esp_fill(layer, x + g.bw, g.py1, x + g.bw, g.py2, C_WHITE, 200);
    }
}

/* ---------------------------------------------------------------- waterfall */

static int canvas_cols(const geom_t *g)
{
    return g->ncols + nholes() * g->gap_cols;
}
static void wf_place(void);

/* WRITTEN INTO THE BUFFER, AND ONLY THE NEW ROWS. lv_canvas_set_px per pixel,
 * with the column's step range worked out again for every one, repainted the
 * whole picture on every new row: up to 501 x 70 calls, and 65-187 ms LVGL
 * passes with the waterfall open on V1. Now the columns' step
 * ranges and the palette are computed once per paint, the picture moves down
 * by the rows that arrived (one memmove), and only those are drawn. `fresh` is
 * how many arrived; 0 repaints everything. */
EXT_RAM_BSS_ATTR static uint16_t s_col_first[BOARD_SPECTRUM_STEPS_MAX];
EXT_RAM_BSS_ATTR static uint16_t s_col_end[BOARD_SPECTRUM_STEPS_MAX];

/* The waterfall's colours, as canvas pixels. */
typedef struct {
    uint16_t pal[9];
    uint16_t card;
    uint16_t hatch_line;
    uint16_t hatch_bg;
} wf_colours_t;

/* Fills the hatched gap before column `col` when a segment starts there;
 * `*c` is the pixel the gap begins at and moves past it. */
static void wf_gap(const geom_t *g, uint16_t *px, int r, int col, int *c, const wf_colours_t *k)
{
    if (col == 0 || column_segment(g, col) == column_segment(g, col - 1)) {
        return;
    }
    for (int n = 0; n < g->gap_cols; n++, (*c)++) {
        px[*c] = ((*c + r) % 4) == 0 ? k->hatch_line : k->hatch_bg;
    }
}

/* The thermal colour of the strongest step in column `col` of `row`. */
static uint16_t wf_column_colour(const int8_t *row, int col, const wf_colours_t *k)
{
    int peak = SPEC_NONE;
    for (int i = s_col_first[col]; i < s_col_end[col]; i++) {
        if (row[i] > peak) {
            peak = row[i];
        }
    }
    const uint32_t hex = db_thermal(peak);
    int l = 0;
    while (l < 9 && ESP_THERMAL[l] != hex) {
        l++;
    }
    return l < 9 ? k->pal[l] : k->card;
}

/* One canvas row: `row` when the sweep delivered it (`have`), card otherwise. */
static void wf_row(const geom_t *g, uint16_t *px, const int8_t *row, int r, bool have, const wf_colours_t *k)
{
    int c = 0;
    for (int col = 0; col < g->ncols; col++) {
        wf_gap(g, px, r, col, &c, k);
        px[c++] = have ? wf_column_colour(row, col, k) : k->card;
    }
}

static void wf_paint(int fresh)
{
    geom_t g;
    if (!s_canvas || !s_rows || !geom_of(&g)) {
        return;
    }
    int rows = (int)((g.py2 - g.py1) / WF_ROW_PX);
    if (rows > WF_MAX_H / WF_ROW_PX) {
        rows = WF_MAX_H / WF_ROW_PX;
    }
    if (rows <= 0) {
        return;
    }
    /* Rotation can build the face before its final flex sizes settle. Bind
     * the canvas on the next timer pass as well, after that layout is ready. */
    const lv_image_dsc_t *image = lv_canvas_get_image(s_canvas);
    if (!image || image->header.w != (uint32_t)canvas_cols(&g) || image->header.h != (uint32_t)rows) {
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
    const uint32_t stride = db->header.stride;
    uint8_t *data = db->data;

    const int paint = fresh > 0 && fresh < rows ? fresh : rows;
    size_t got;
    if (s_src == ESP_SRC_SDR) {
        got = svc_sdr_rows(s_rows, (size_t)paint);
    } else if (s_src == ESP_SRC_LORA) {
        got = board_lora_spectrum_rows(s_rows, (size_t)paint);
    } else {
        got = board_subghz_spectrum_rows(s_rows, (size_t)paint);
    }
    if (paint < rows) {
        memmove(data + (size_t)paint * stride, data, (size_t)(rows - paint) * stride);
    }

    wf_colours_t k;
    for (int l = 0; l < 9; l++) {
        k.pal[l] = lv_color_to_u16(lv_color_hex(ESP_THERMAL[l]));
    }
    k.card = lv_color_to_u16(lv_color_hex(C_CARD));
    k.hatch_line = lv_color_to_u16(lv_color_hex(C_BORDER));
    k.hatch_bg = lv_color_to_u16(lv_color_hex(0x11151b));
    for (int col = 0; col < g.ncols; col++) {
        s_col_first[col] = (uint16_t)column_first(&g, col);
        s_col_end[col] = (uint16_t)column_end(&g, col);
    }

    for (int r = 0; r < paint; r++) {
        uint16_t *px = (uint16_t *)(data + (size_t)r * stride);
        wf_row(&g, px, s_rows + (size_t)r * s_n, r, r < (int)got, &k);
    }
    /* The hatch's diagonal is drawn against the row it is on: after a move it
     * would no longer line up, so the gaps are redrawn on every row. */
    if (paint < rows && nholes()) {
        for (int r = paint; r < rows; r++) {
            uint16_t *px = (uint16_t *)(data + (size_t)r * stride);
            int c = 0;
            for (int col = 0; col < g.ncols; col++) {
                wf_gap(&g, px, r, col, &c, &k);
                c++;
            }
        }
    }
    lv_obj_invalidate(s_canvas);
}

/* One canvas pixel per display column, one per row, stretched by whole
 * numbers. Compressed columns retain the strongest reading. */
static void wf_place(void)
{
    geom_t g;
    if (!s_canvas || !geom_of(&g)) {
        return;
    }
    int rows = (int)((g.py2 - g.py1) / WF_ROW_PX);
    if (rows > WF_MAX_H / WF_ROW_PX) {
        rows = WF_MAX_H / WF_ROW_PX;
    }
    const int cols = canvas_cols(&g);
    if (!s_cvbuf) {
        /* LV_CANVAS_BUF_SIZE does not parenthesise its width argument. */
        s_cvbuf = heap_caps_malloc(
            LV_CANVAS_BUF_SIZE((BOARD_SPECTRUM_STEPS_MAX + 2 * 64), WF_MAX_H / WF_ROW_PX, 16, 64),
            MALLOC_CAP_SPIRAM);
        if (!s_cvbuf) {
            return;
        }
    }
    lv_area_t a;
    lv_obj_get_content_coords(s_stage, &a);
    lv_canvas_set_buffer(s_canvas, s_cvbuf, cols, rows, LV_COLOR_FORMAT_RGB565);
    lv_obj_set_pos(s_canvas, g.px1 - a.x1, g.py1 - a.y1);
    lv_obj_set_size(s_canvas, cols * g.pitch, rows * WF_ROW_PX);
    lv_image_set_inner_align(s_canvas, LV_IMAGE_ALIGN_STRETCH);
    lv_image_set_antialias(s_canvas, false);
    s_wf_dirty = true;
}

void sg_set_view(int view)
{
    s_view = view;
    if (s_canvas) {
        lv_obj_set_hidden(s_canvas, view != VIEW_WATERFALL);
        if (view == VIEW_WATERFALL) {
            s_wf_dirty = true;
            wf_place();
        }
    }
    if (s_stage) {
        lv_obj_invalidate(s_stage);
    }
}

/* The networks reading follows the layer's switch; sideways it takes the
 * slack the spring held, so a long SSID scrolls instead of pushing the rate
 * off the strip. */
static void net_col_show(void)
{
    const bool on = s_band == ESP_BAND_LR24 && esp_nets_on();
    if (s_net_col) {
        lv_obj_set_hidden(s_net_col, !on);
    } else if (s_net) {
        lv_obj_set_hidden(s_net, !on);
    }
    if (s_spring) {
        lv_obj_set_hidden(s_spring, on && s_net_col);
    }
}

void sg_nets_changed(void)
{
    net_col_show();
    if (s_view == VIEW_WATERFALL) {
        wf_place();
    }
    s_drawn_sweeps = UINT32_MAX;
    if (s_stage) {
        lv_obj_invalidate(s_stage);
    }
}

/* ---------------------------------------------------------------- telemetry */

static void set_text(lv_obj_t *l, const char *txt)
{
    /* Scrolling labels restart their marquee on every set; ten a second would
     * keep a long one at its first letters. */
    if (l && strcmp(lv_label_get_text(l), txt) != 0) {
        lv_label_set_text(l, txt);
    }
}

/* The step the readout describes: the cursor's, else the peak's. */
static int telemetry_step(void)
{
    if (s_cursor >= 0) {
        return s_cursor;
    }
    return s_snap.n ? s_snap.peak : 0;
}

static void set_text_if(lv_obj_t *label, const char *text)
{
    if (label) {
        set_text(label, text);
    }
}

static void set_hidden_if(lv_obj_t *obj, bool hidden)
{
    if (obj) {
        lv_obj_set_hidden(obj, hidden);
    }
}

/* The readout over a gap between segments: its edges, and that it cannot be tuned. */
static void telemetry_hole(void)
{
    char big[48];
    const int h = -2 - s_cursor;
    const band_t *bd = &BANDS[s_band];
    snprintf(big, sizeof big, "%u – %u MHz", (unsigned)(bd->seg[h].hi_khz / 1000u),
        (unsigned)(bd->seg[h + 1].lo_khz / 1000u));
    set_text(s_big, big);
    lv_obj_set_style_text_color(s_big, lv_color_hex(C_MUTED), LV_PART_MAIN);
    set_text_if(s_note, T(T_NO_TUNE));
    set_text_if(s_sub, T(T_NO_TUNE));
}

/* The readout over a step: its frequency and its last, held and floor levels. */
static void telemetry_step_paint(void)
{
    char big[48];
    char a[24];
    char b[24];
    char c[24];
    char sub[96];
    const int i = telemetry_step();
    if (i < s_n) {
        fmt_freq(big, sizeof big, s_freq[i]);
    } else {
        snprintf(big, sizeof big, "—");
    }
    set_text(s_big, big);
    const int last = i < s_snap.n ? s_snap.last[i] : -128;
    const int mx = i < s_snap.n ? s_snap.max[i] : -128;
    const int fl = i < s_snap.n ? s_snap.floor[i] : -128;
    lv_obj_set_style_text_color(
        s_big, lv_color_hex(s_cursor >= 0 || mx <= -128 ? C_TEXT : db_colour(mx)), LV_PART_MAIN);
    fmt_db(a, sizeof a, last);
    fmt_db(b, sizeof b, mx);
    fmt_db(c, sizeof c, fl);
    set_text_if(s_now, a);
    set_text_if(s_max, b);
    set_text_if(s_floor, c);
    if (s_sub) {
        snprintf(sub, sizeof sub, "%s · %s %s · %s %s", a, T(T_MAX), b, T(T_FLOOR), c);
        set_text(s_sub, sub);
    }
}

/* Why the SDR is not sweeping, when it was refused; NULL otherwise. */
static const char *sdr_refusal(void)
{
    if (s_src != ESP_SRC_SDR) {
        return NULL;
    }
    switch (svc_sdr_state()) {
    case SVC_SDR_NO_WIFI:
        return T(T_SDR_NO_WIFI);
    case SVC_SDR_NO_CHIP:
        return T(T_SDR_NO_CHIP);
    case SVC_SDR_FAILED:
        return T(T_SDR_FAILED);
    default:
        return NULL;
    }
}

static void telemetry_paint(void)
{
    if (!s_big) {
        return;
    }
    const bool in_hole = s_cursor <= -2;
    const char *refused = sdr_refusal();
    if (refused) {
        set_text(s_big, refused);
        lv_obj_set_style_text_color(s_big, lv_color_hex(C_MUTED), LV_PART_MAIN);
        set_text_if(s_sub, "");
    } else if (in_hole) {
        telemetry_hole();
    } else {
        telemetry_step_paint();
    }
    if (s_net) {
        char nets[80];
        esp_nets_text(telemetry_step(), nets, sizeof nets);
        set_text(s_net, nets);
    }
    set_hidden_if(s_now_col, in_hole);
    set_hidden_if(s_max_col, in_hole);
    set_hidden_if(s_floor_col, in_hole);
    set_hidden_if(s_note_col, !in_hole);

    if (s_rate) {
        char r[24];
        if (s_snap.running && s_snap.rate_x10) {
            snprintf(
                r, sizeof r, "%u.%u Hz", (unsigned)(s_snap.rate_x10 / 10), (unsigned)(s_snap.rate_x10 % 10));
        } else {
            snprintf(r, sizeof r, "—");
        }
        set_text(s_rate, r);
    }
    if (s_dot) {
        lv_obj_set_style_bg_color(s_dot, lv_color_hex(s_snap.running ? C_GREEN : C_DIM), LV_PART_MAIN);
    }
}

void sg_tick(bool paused)
{
    if (s_band <= ESP_BAND_24) {
        return;
    }
    if (!paused) {
        if (s_src == ESP_SRC_SDR) {
            svc_sdr_read(&s_snap, win_rows());
        } else if (s_src == ESP_SRC_LORA) {
            board_lora_spectrum_read(&s_snap, win_rows());
        } else {
            board_subghz_spectrum_read(&s_snap, win_rows());
        }
        if (s_band == ESP_BAND_LR24) {
            /* Paused freezes both layers, as on the occupancy view. The lane
             * coming or going moves the plot's top edge. */
            const bool had = lane_on();
            esp_nets_collect();
            if (had != lane_on()) {
                if (s_view == VIEW_WATERFALL) {
                    wf_place();
                }
                s_drawn_sweeps = UINT32_MAX;
            }
        }
    }

    if (s_view == VIEW_WATERFALL) {
        const uint32_t rows = s_snap.sweeps / BANDS[s_band].row_sweeps;
        if (s_wf_dirty || rows != s_seen_rows) {
            const int fresh = s_wf_dirty || rows < s_seen_rows ? 0 : (int)(rows - s_seen_rows);
            s_seen_rows = rows;
            s_wf_dirty = false;
            wf_paint(fresh);
        }
    }
    telemetry_paint();
    if (s_stage && s_snap.sweeps != s_drawn_sweeps) {
        s_drawn_sweeps = s_snap.sweeps;
        lv_obj_invalidate(s_stage);
    }
}

/* ------------------------------------------------------------------- input */

/* A tap pins a step, or a hole; tapping it again lets go. */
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
    /* The lane counts as the plot: a bracket pins the channel under it. */
    const int32_t top = lane_on() ? g.py1 - ESP_NETS_LANE_H : g.py1;
    if (p.x < g.px1 || p.x >= g.px2 || p.y < top || p.y > g.py2 + 30) {
        return;
    }

    int pick = -1;
    for (int h = 0; h < nholes(); h++) {
        const int32_t x = hole_x(&g, h);
        if (p.x >= x && p.x < x + g.gap) {
            pick = -2 - h;
        }
    }
    if (pick == -1) {
        /* A compressed column selects the strongest measured frequency. */
        for (int col = 0; col < g.ncols; col++) {
            const int32_t x = column_x(&g, col);
            if (p.x < x || p.x >= x + g.pitch) {
                continue;
            }
            pick = column_first(&g, col);
            for (int i = pick + 1; i < column_end(&g, col) && i < s_snap.n; i++) {
                if (s_snap.max[i] > s_snap.max[pick]) {
                    pick = i;
                }
            }
            break;
        }
    }
    s_cursor = (pick == s_cursor) ? -1 : pick;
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

void sg_forget(void)
{
    s_stage = s_canvas = NULL;
    s_big = s_sub = s_now = s_max = s_floor = NULL;
    s_now_col = s_max_col = s_floor_col = s_note_col = s_note = NULL;
    s_rate = s_dot = NULL;
    s_net_col = s_net = s_spring = NULL;
}

void sg_build(lv_obj_t *body, bool wide, int view, bool paused)
{
    (void)paused;
    sg_forget();
    s_wide = wide;
    s_view = view;

    lv_obj_t *tel = esp_card(body);
    lv_obj_set_height(tel, wide ? 88 : 150);
    lv_obj_set_style_pad_all(tel, wide ? 12 : 20, LV_PART_MAIN);
    lv_obj_set_flex_flow(tel, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(tel, wide ? 16 : 20, LV_PART_MAIN);
    lv_obj_set_flex_align(tel, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *left = esp_stat_col(tel, !wide);
    esp_stat_tag(left, T(T_PEAK));
    s_big = value_label(left, wide ? &aether_font_26 : &aether_font_32);
    if (!wide) {
        s_sub = lv_label_create(left);
        lv_label_set_text(s_sub, "");
        os_ui_label_scroll_circular(s_sub);
        lv_obj_set_width(s_sub, LV_PCT(100));
        lv_obj_set_style_text_font(s_sub, &aether_font_20, LV_PART_MAIN);
        lv_obj_set_style_text_color(s_sub, lv_color_hex(C_MUTED), LV_PART_MAIN);
        if (s_band == ESP_BAND_LR24) {
            s_net = lv_label_create(left);
            lv_label_set_text(s_net, "");
            os_ui_label_scroll_circular(s_net);
            lv_obj_set_width(s_net, LV_PCT(100));
            lv_obj_set_style_text_font(s_net, &aether_font_20, LV_PART_MAIN);
            lv_obj_set_style_text_color(s_net, lv_color_hex(ESP_C_NET), LV_PART_MAIN);
        }
    } else {
        s_now_col = esp_stat_col(tel, false);
        esp_stat_tag(s_now_col, T(T_NOW_DB));
        s_now = value_label(s_now_col, &aether_font_26);
        s_max_col = esp_stat_col(tel, false);
        esp_stat_tag(s_max_col, T(T_MAX));
        s_max = value_label(s_max_col, &aether_font_26);
        s_floor_col = esp_stat_col(tel, false);
        esp_stat_tag(s_floor_col, T(T_FLOOR));
        s_floor = value_label(s_floor_col, &aether_font_26);
        lv_obj_set_style_text_color(s_floor, lv_color_hex(C_MUTED), LV_PART_MAIN);

        s_note_col = esp_stat_col(tel, true);
        esp_stat_tag(s_note_col, T(T_NO_COVER));
        s_note = lv_label_create(s_note_col);
        lv_label_set_text(s_note, "");
        os_ui_label_scroll_circular(s_note);
        lv_obj_set_width(s_note, LV_PCT(100));
        lv_obj_set_style_text_font(s_note, &aether_font_20, LV_PART_MAIN);
        lv_obj_set_style_text_color(s_note, lv_color_hex(C_TEXT), LV_PART_MAIN);
        lv_obj_set_hidden(s_note_col, true);

        /* What is left of the strip goes before the rate, so the rate and the
         * chip stay at the right edge whatever the readings' widths. */
        if (s_band == ESP_BAND_LR24) {
            s_net_col = esp_stat_col(tel, true);
            esp_stat_tag(s_net_col, T(T_NETS_HERE));
            s_net = lv_label_create(s_net_col);
            lv_label_set_text(s_net, "");
            os_ui_label_scroll_circular(s_net);
            lv_obj_set_width(s_net, LV_PCT(100));
            lv_obj_set_style_text_font(s_net, &aether_font_26, LV_PART_MAIN);
            lv_obj_set_style_text_color(s_net, lv_color_hex(ESP_C_NET_HOT), LV_PART_MAIN);
        }
        lv_obj_t *spring = lv_obj_create(tel);
        lv_obj_set_style_bg_opa(spring, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_border_width(spring, 0, LV_PART_MAIN);
        lv_obj_set_size(spring, 1, 1);
        lv_obj_set_flex_grow(spring, 1);
        s_spring = spring;
    }

    lv_obj_t *right = esp_stat_col(tel, false);
    esp_stat_tag(right, T(T_SWEEPS));
    s_rate = value_label(right, &aether_font_26);
    const char *chip = "CC1101";
    if (s_src == ESP_SRC_SDR) {
        chip = "C6";
    } else if (s_src == ESP_SRC_LORA) {
        chip = esp_lora_name();
    }
    s_dot = esp_status(tel, chip);

    lv_obj_t *plot = esp_card(body);
    lv_obj_set_flex_grow(plot, 1);
    lv_obj_set_style_pad_all(plot, 12, LV_PART_MAIN);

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

    net_col_show();
    lv_obj_update_layout(lv_obj_get_parent(body));
    sg_set_view(view);
    telemetry_paint();
}
