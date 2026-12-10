/* Sub-GHz: integrated remote library, guided/manual capture and signal files.
 * Landscape actions stay outside scrolling content. Radio operations and file
 * formats are shared with the existing board and workbench backends. */
#include "app_subghz.h"
#include "subghz_workbench.h"
#include "subghz_ui.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "aether_font.h"
#include "aether_icons.h"
#include "board.h"
#include "esp_attr.h"   /* EXT_RAM_BSS_ATTR: see the note on the buffers below */
#include "lvgl.h"
#include "os_core.h"
#include "os_empty.h"
#include "os_haptic.h"
#include "os_i18n.h"
#include "os_power.h"
#include "os_metrics.h"
#include "os_modal.h"
#include "os_swipe.h"

#define SUBGHZ_DIR "/sdcard/subghz"
/* One recording's worth of runs. Matches board_subghz's own ceiling; a signal
 * longer than this is not a remote, it is a transmitter left keyed down. */
#define PULSES_MAX 16384

/* --- string table: the enum and T_STR are both generated from the JSON. -- */
#include "app_subghz_i18n_T.inc"
static const char *T(int id)
{
    const char *s = T_STR[os_i18n_lang()][id];
    return s ? s : T_STR[OS_LANG_EN][id];
}

/* The frequencies worth offering. Not every channel the synthesiser can reach
 * -- the ones remotes actually use, grouped by the three antenna paths the
 * module filters for (315 / 434 / 868-915), because a frequency on the wrong
 * path is a frequency nobody hears.
 *
 * THE LOW END GOES BELOW WHAT TI SPECIFIES, on purpose. The CC1101 datasheet
 * claims 300-348 MHz; the synthesiser tunes lower, and Flipper's own firmware
 * exposes down to 281 MHz. That range is not academic here: the Spanish and
 * French gate remotes of the Clemsa / Pujol / Celinsa families sit at 287.8 and
 * 290 MHz, and a CLEMSA MTH 2 duplicator covers 287.8 to 433.92. With 300 MHz
 * as the floor those remotes were invisible -- not undecoded, INVISIBLE, which
 * looks exactly like a broken radio. Sensitivity below 300 is worse than in
 * band and the picker says so. */
typedef struct {
    uint32_t hz;
} freq_t;

static const freq_t FREQS[] = {
    /* Below the datasheet's floor; see above. */
    {287800000u},
    {290000000u},
    {296000000u},
    {300000000u},
    {303875000u},
    {306000000u},
    {310000000u},
    {315000000u},
    {318000000u},
    {330000000u},
    {345000000u},
    {390000000u},
    {418000000u},
    {433075000u},
    {433420000u},
    {433920000u},
    {434420000u},
    {434775000u},
    {438900000u},
    {868350000u},
    {915000000u},
    {925000000u},
};
#define FREQ_COUNT ((int)(sizeof(FREQS) / sizeof(FREQS[0])))
/* Where the datasheet's specified band begins; below it the app warns. */
#define FREQ_IN_BAND_MIN 300000000u

/* Megahertz with two decimals, from Hz. Generated rather than tabulated so an
 * ad-hoc frequency picked out of the analyser prints like every other one. */
static void freq_label(uint32_t hz, char *out, size_t cap)
{
    snprintf(
        out, cap, "%lu.%02lu", (unsigned long)(hz / 1000000u), (unsigned long)((hz % 1000000u) / 10000u));
}

/* 433.92 found by value, not by counting rows: the list grows from both ends
 * and a magic index is a silent way to boot on the wrong band. */
#define FREQ_DEFAULT_HZ 433920000u

/* The preset names are the modulation, and a modulation is not translated --
 * "AM650" is what it is called in every tool that speaks to these radios,
 * including the one a person may be comparing against. */
static const char *const PRESETS[] = {"AM650", "AM270", "FM238", "FM476"};
#define PRESET_COUNT 4

typedef enum {
    MODE_REMOTES,
    MODE_CAPTURE,
    MODE_LISTEN,
    MODE_RECORD,
    MODE_SAVED,
    MODE_ANALYSE
} subghz_mode_t;
#define MODE_COUNT 3

static lv_obj_t *s_root;
static lv_obj_t *s_body;
static lv_obj_t *s_bar, *s_segments, *s_tuning_row;
static bool s_relayout_pending;
static lv_obj_t *s_seg[MODE_COUNT];
static lv_obj_t *s_freq_chip;
static lv_timer_t *s_tick;
static subghz_mode_t s_mode;
static int s_next_mode = -1;
static bool s_was_wide;
static bool s_workbench_active;

/* The frequency the radio is on. Authoritative, because the analyser can hand
 * over a channel the picker does not list; s_freq_idx only says which picker
 * chip to highlight, and is -1 when the answer is "none of them". */
static uint32_t s_freq_hz = FREQ_DEFAULT_HZ;
static int s_freq_idx = -1;

static void freq_set(uint32_t hz)
{
    s_freq_hz = hz;
    s_freq_idx = -1;
    for (int i = 0; i < FREQ_COUNT; i++) {
        if (FREQS[i].hz == hz) {
            s_freq_idx = i;
            break;
        }
    }
}
static int s_preset = 0;

/* LISTEN */
static lv_obj_t *s_list;
static lv_obj_t *s_rssi_bar, *s_rssi_lbl, *s_status_lbl, *s_count_lbl, *s_live_trace, *s_review_btn;
/* EXT_RAM_BSS_ATTR ON EVERY BUFFER OVER A KILOBYTE HERE, and it is not an
 * optimisation: a signal carries the decoder's 192-byte rendering and a saved
 * name is 40 bytes, so these four arrays are ~10 KB between them. In internal
 * .bss that is enough to starve the boot-time DMA-pool reservation, and the
 * board crash-loops on "Could not reserve internal/DMA pool" before a single
 * app log line -- which is exactly what the first flash of this app did. */
EXT_RAM_BSS_ATTR static board_subghz_signal_t s_signals[16];
static uint8_t s_signal_count;
static uint8_t s_drawn_count; /* what the list currently shows */

/* How far the band has to lift above its own floor before we are willing to
 * say somebody transmitted rather than that the band is empty.
 *
 * PROVISIONAL, and marked so on purpose: it is set from what an AGC'd OOK
 * front end does between a quiet band and a remote in the same room, not from
 * a measurement of this antenna. Too low and a quiet band claims it heard
 * something; the failure is a misleading sentence, not a wrong action, and the
 * number is the only thing that needs changing. */
#define HEARD_SWING_DB 12.0f
static float s_rssi_floor = 0.0f;
static float s_rssi_peak = -127.0f;
static float s_rssi_swing_db;

/* RECORD */
static lv_obj_t *s_rec_btn_lbl, *s_rec_time, *s_rec_pulses;
static bool s_recording;
static uint32_t s_rec_started_ms;

/* SAVED */
EXT_RAM_BSS_ATTR static char s_saved_names[64][40];
/* What each row says besides its name: the protocol and the frequency it was
 * heard on. Read from the file's header when the list is built -- a few dozen
 * bytes per file, which is the difference between a list of filenames and a
 * list of signals. */
/* proto[] (23) + " · " (4) + "4294.96" (7) + NUL */
EXT_RAM_BSS_ATTR static char s_saved_meta[64][40];
static int s_saved_count;
static int s_saved_sel = -1;
static lv_obj_t *s_detail_pane;

/* The signal a detail view is about: either a live one (index into s_signals)
 * or a stored one. Its pulses are loaded on demand, because 64 KB is not
 * something to keep a copy of per row. */
static board_subghz_signal_t s_focus;
static lv_obj_t *s_focus_root;
static bool s_focus_file, s_focus_wide, s_focus_relayout;
static int32_t *s_focus_pulses;
static size_t s_focus_pulse_count;

static void build_body(void);
static void header_layout(void);
static void build_analyse(lv_obj_t *left, lv_obj_t *right);
static void seg_paint(void);
static void workbench_chrome(lv_obj_t *root, int active);
static void mode_clicked(lv_event_t *e);
static void capture_stop(lv_event_t *e);

/* THE MODE, THE SEGMENT BAR AND THE BODY MUST AGREE, so one function moves all
 * three. They drifted apart once already: on_create painted the bar before it
 * reset the mode, so reopening the app highlighted the segment you left from
 * while showing the contents of Escuchar. Setting the mode anywhere else is
 * how that comes back. */
static void set_mode(subghz_mode_t m)
{
    board_subghz_record_stop();
    board_subghz_analyse_stop();
    board_subghz_stop();
    s_recording = false;
    s_mode = m;
    if (m == MODE_LISTEN || m == MODE_RECORD) {
        board_subghz_start(s_freq_hz, (uint8_t)s_preset);
        if (m == MODE_RECORD) {
            s_recording = board_subghz_record_start();
            s_rec_started_ms = lv_tick_get();
        }
    } else if (m == MODE_ANALYSE) {
        board_subghz_analyse_start();
    }
    header_layout();
    build_body();
}

/* THE SCREEN MUST NOT TIME OUT WHILE THE RADIO IS THE POINT.
 *
 * Listening, sweeping and recording are all "hold a remote in one hand and
 * watch the screen with the other": the person is not touching the glass, so
 * the idle timer fires and takes away the only readout there is. Saved and the
 * picker are ordinary screens and get no such privilege -- a wake lock held
 * when nothing is happening is a flat battery.
 *
 * Holds nest, so this is kept level-triggered: compute what it should be, and
 * only act on a change. Same idiom as app_nfc. */
static bool s_wake_held;

/* Closing the app gives the screen back whatever segment it was on. Kept
 * separate from wake_sync() because the alternative -- pretending the mode
 * changed so the level test comes out false -- is what left the segment bar
 * showing Guardados on the next open. */
static void wake_release(void)
{
    if (!s_wake_held) {
        return;
    }
    s_wake_held = false;
    os_power_wake_unlock();
}

static void wake_sync(void)
{
    const bool want = !s_workbench_active && ((s_mode == MODE_LISTEN) || (s_mode == MODE_ANALYSE) ||
                                                 (s_mode == MODE_RECORD && s_recording));
    if (want == s_wake_held) {
        return;
    }
    s_wake_held = want;
    if (want) {
        os_power_wake_lock();
    } else {
        os_power_wake_unlock();
    }
}

/* --- helpers -------------------------------------------------------------- */

static bool wide(void)
{
    return lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL);
}

static lv_obj_t *card(lv_obj_t *parent)
{
    return sg_box(parent, LV_FLEX_FLOW_COLUMN, true);
}

/* Copy as much as fits and terminate. The strings here come out of a file on
 * the card, so they are as long as somebody made them; truncating is the
 * intent, and saying so explicitly is what keeps -Wformat-truncation from
 * being right. */
static void copy_str(char *dst, size_t cap, const char *src)
{
    if (!dst || cap == 0) {
        return;
    }
    const size_t n = src ? strnlen(src, cap - 1) : 0;
    if (n) {
        memcpy(dst, src, n);
    }
    dst[n] = '\0';
}

static lv_obj_t *muted(lv_obj_t *parent, const char *text)
{
    return sg_prose(parent, text, &aether_font_20, SG_MUTED);
}

static lv_obj_t *action(lv_obj_t *parent, const char *text, lv_event_cb_t cb, uint32_t colour)
{
    lv_obj_t *b = sg_button(parent, text, OS_ROW_MIN, colour, cb, 0);
    sg_grow(b);
    lv_obj_t *l = lv_obj_get_child(b, 0);
    lv_obj_set_width(l, LV_PCT(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
    return b;
}

/* "hace 2 s" / "hace 4 min": a relative time, because an absolute one would
 * make a person do the subtraction. */
static void ago_text(uint32_t age_ms, char *out, size_t cap)
{
    const uint32_t d = age_ms / 1000u;
    if (d < 60u) {
        snprintf(out, cap, T(T_AGO_S), (unsigned long)d);
    } else {
        snprintf(out, cap, T(T_AGO_M), (unsigned long)(d / 60u));
    }
}

/* THE TRACE. A square wave drawn from the timing list, which is the one picture
 * in this app that is not decoration: it is what was actually received, and on
 * an unrecognised signal it is the ONLY thing there is to look at. Time is
 * compressed to the width available -- at 1 us per sample nothing else would
 * fit -- so it shows shape and rhythm, not measurements.
 *
 * The points outlive this call (LVGL keeps the array), so they are freed when
 * the line is, not when the screen is rebuilt. */
#define TRACE_RUNS 192

typedef struct {
    lv_point_precise_t points[TRACE_RUNS * 2 + 1];
    uint16_t fractions[TRACE_RUNS * 2 + 1];
    uint32_t count;
    int32_t height;
} pulse_trace_t;

static void trace_resize(lv_event_t *e)
{
    pulse_trace_t *data = lv_event_get_user_data(e);
    if (lv_event_get_code(e) == LV_EVENT_DELETE) {
        free(data);
        return;
    }
    lv_obj_t *line = lv_event_get_target(e);
    const int32_t width = lv_obj_get_width(line) - 1;
    if (width < 1) {
        return;
    }
    for (uint32_t i = 0; i < data->count; i++) {
        data->points[i].x = (lv_value_precise_t)((float)data->fractions[i] * (float)width / 1000.0f);
    }
    lv_line_set_points(line, data->points, data->count);
}

static void trace_update(lv_obj_t *line, const int32_t *pulses, size_t count)
{
    if (!line || !pulses || count < 2) {
        return;
    }
    pulse_trace_t *data = lv_obj_get_user_data(line);
    if (count > TRACE_RUNS) {
        count = TRACE_RUNS;
    }
    int64_t total = 0;
    for (size_t i = 0; i < count; i++) {
        total += llabs((long long)pulses[i]);
    }
    if (!total) {
        return;
    }
    int64_t at = 0;
    uint32_t n = 0;
    int32_t bottom = data->height - 2;
    for (size_t i = 0; i < count; i++) {
        int32_t y = pulses[i] > 0 ? 2 : bottom;
        data->fractions[n] = (uint16_t)(at * 1000 / total);
        data->points[n++].y = y;
        at += llabs((long long)pulses[i]);
        data->fractions[n] = (uint16_t)(at * 1000 / total);
        data->points[n++].y = y;
    }
    data->count = n;
    int32_t width = lv_obj_get_width(line) - 1;
    for (uint32_t i = 0; i < n; i++) {
        data->points[i].x = (lv_value_precise_t)((float)data->fractions[i] * (float)width / 1000.0f);
    }
    lv_line_set_points(line, data->points, n);
}

static lv_obj_t *pulse_trace(
    lv_obj_t *parent, const int32_t *pulses, size_t count, int32_t height, uint32_t colour)
{
    pulse_trace_t *data = calloc(1, sizeof(*data));
    if (!data) {
        return NULL;
    }
    data->height = height;
    lv_obj_t *line = lv_line_create(parent);
    lv_obj_set_width(line, LV_PCT(100));
    lv_obj_set_height(line, height);
    lv_obj_set_user_data(line, data);
    lv_obj_set_style_line_color(line, lv_color_hex(colour), 0);
    lv_obj_set_style_line_width(line, 2, 0);
    lv_obj_add_event_cb(line, trace_resize, LV_EVENT_SIZE_CHANGED, data);
    lv_obj_add_event_cb(line, trace_resize, LV_EVENT_DELETE, data);
    trace_update(line, pulses, count);
    return line;
}

/* The first line of a decoder's rendering is its summary; the rest are the
 * fields. Splitting here rather than in the board keeps the protocol's own
 * text intact for the detail view. */
static void first_line(const char *text, char *out, size_t cap)
{
    size_t i = 0;
    while (text[i] && text[i] != '\n' && text[i] != '\r' && i + 1 < cap) {
        out[i] = text[i];
        i++;
    }
    out[i] = '\0';
}

/* --- the store: one file per signal on the microSD ------------------------ */

/* `.sub`, FLIPPER'S OWN FORMAT, not one of ours. It is plain text a person can
 * read and a script can parse, and -- the point of phase 4 -- a signal saved
 * here opens on a Flipper, and a file copied from one transmits here. A decoded
 * signal is written as a KEY file, which the protocol re-encodes when it is
 * sent; a raw capture is written as a RAW file of timings. The writing is
 * upstream's own code, reached through board_subghz. */
static bool store_save(
    const char *name, const board_subghz_signal_t *sig, const int32_t *pulses, size_t count)
{
    mkdir(SUBGHZ_DIR, 0777);
    char path[160];
    snprintf(path, sizeof(path), "%s/%s.sub", SUBGHZ_DIR, name);
    return board_subghz_save(path, sig, pulses, count);
}

/* The app's own pre-`.sub` record. Read, because tidying up a file format is
 * not a reason to lose somebody's saved signals; nothing writes it. */
static bool store_load_legacy(
    const char *name, board_subghz_signal_t *sig, int32_t *pulses, size_t cap, size_t *count)
{
    char path[160];
    snprintf(path, sizeof(path), "%s/%s.asub", SUBGHZ_DIR, name);
    FILE *f = fopen(path, "r");
    if (!f) {
        return false;
    }

    memset(sig, 0, sizeof(*sig));
    *count = 0;
    char line[512];
    size_t want = 0;
    while (fgets(line, sizeof(line), f)) {
        if (!strncmp(line, "Protocol: ", 10)) {
            copy_str(sig->protocol, sizeof(sig->protocol), line + 10);
            sig->protocol[strcspn(sig->protocol, "\r\n")] = '\0';
        } else if (!strncmp(line, "Frequency: ", 11)) {
            sig->frequency = (uint32_t)strtoul(line + 11, NULL, 10);
        } else if (!strncmp(line, "Preset: ", 8)) {
            sig->preset = (uint8_t)strtoul(line + 8, NULL, 10);
        } else if (!strncmp(line, "Text: ", 6)) {
            /* Unescape the breaks the writer folded in. */
            const char *src = line + 6;
            size_t o = 0;
            while (*src && o + 1 < sizeof(sig->text)) {
                if (src[0] == '\\' && src[1] == 'n') {
                    sig->text[o++] = '\n';
                    src += 2;
                } else if (*src == '\r' || *src == '\n') {
                    src++;
                } else {
                    sig->text[o++] = *src++;
                }
            }
            sig->text[o] = '\0';
        } else if (!strncmp(line, "Pulses: ", 8)) {
            want = (size_t)strtoul(line + 8, NULL, 10);
        } else if (want && *count == 0) {
            char *p = line;
            while (*p && *count < cap && *count < want) {
                char *end = NULL;
                long v = strtol(p, &end, 10);
                if (end == p) {
                    break;
                }
                pulses[(*count)++] = (int32_t)v;
                p = end;
            }
        }
    }
    fclose(f);
    /* Derived, not stored: the file carries the protocol name, and whether a
     * family is rolling is a property of the family, not of the recording.
     * Deciding it here also means an older file gets the right answer. */
    sig->rolling = board_subghz_protocol_is_rolling(sig->protocol);
    sig->pulses = (uint32_t)*count;
    return true;
}

/* `.sub` first, the pre-`.sub` record as a fallback. */
static bool store_load(
    const char *name, board_subghz_signal_t *sig, int32_t *pulses, size_t cap, size_t *count)
{
    /* The library reads headers without requesting a pulse count. Legacy
     * records still need a valid count pointer while parsing their payload. */
    size_t ignored_count = 0;
    if (!count) {
        count = &ignored_count;
    }
    char path[160];
    snprintf(path, sizeof(path), "%s/%s.sub", SUBGHZ_DIR, name);
    if (board_subghz_load(path, sig, pulses, cap, count)) {
        /* A key file carries no prose of its own; its own text -- protocol,
         * bit count, key -- is the most honest thing to put on screen. */
        if (sig->sub[0]) {
            copy_str(sig->text, sizeof(sig->text), sig->sub);
        }
        return true;
    }
    return store_load_legacy(name, sig, pulses, cap, count);
}

static void store_list(void)
{
    s_saved_count = 0;
    DIR *d = opendir(SUBGHZ_DIR);
    if (!d) {
        return;
    }
    struct dirent *e;
    while ((e = readdir(d)) && s_saved_count < (int)(sizeof(s_saved_names) / sizeof(s_saved_names[0]))) {
        const char *dot = strrchr(e->d_name, '.');
        if (!dot || (strcmp(dot, ".sub") != 0 && strcmp(dot, ".asub") != 0)) {
            continue;
        }
        const size_t n = (size_t)(dot - e->d_name);
        if (n >= sizeof(s_saved_names[0])) {
            continue;
        }
        memcpy(s_saved_names[s_saved_count], e->d_name, n);
        s_saved_names[s_saved_count][n] = '\0';

        s_saved_meta[s_saved_count][0] = '\0';
        /* Long enough for the longest name a FAT directory can hand back, so
         * the compiler can see the format cannot truncate. */
        char path[sizeof(SUBGHZ_DIR) + sizeof(e->d_name) + 2];
        snprintf(path, sizeof(path), "%s/%s", SUBGHZ_DIR, e->d_name);
        FILE *f = fopen(path, "r");
        if (f) {
            char line[256];
            char proto[24] = "";
            uint32_t hz = 0;
            /* Only the header; the pulse list is the rest of the file and is
             * not worth reading to draw one row. */
            while (fgets(line, sizeof(line), f)) {
                if (!strncmp(line, "Protocol: ", 10)) {
                    copy_str(proto, sizeof(proto), line + 10);
                    proto[strcspn(proto, "\r\n")] = '\0';
                } else if (!strncmp(line, "Frequency: ", 11)) {
                    hz = (uint32_t)strtoul(line + 11, NULL, 10);
                } else if (!strncmp(line, "Pulses: ", 8) || !strncmp(line, "RAW_Data: ", 10) ||
                           !strncmp(line, "Key: ", 5)) {
                    /* Both formats put the payload last; the first line of it
                     * is where a row stops caring. */
                    break;
                }
            }
            fclose(f);
            snprintf(s_saved_meta[s_saved_count], sizeof(s_saved_meta[0]), "%s · %lu.%02lu",
                proto[0] ? proto : T(T_RAW), (unsigned long)(hz / 1000000u),
                (unsigned long)((hz % 1000000u) / 10000u));
        }
        s_saved_count++;
    }
    closedir(d);
}

static void store_delete(const char *name)
{
    /* Either extension: the list shows both, so delete has to mean both. */
    char path[160];
    snprintf(path, sizeof(path), "%s/%s.sub", SUBGHZ_DIR, name);
    if (remove(path) == 0) {
        return;
    }
    snprintf(path, sizeof(path), "%s/%s.asub", SUBGHZ_DIR, name);
    remove(path);
}

/* A deliberate tap transmits directly. Rolling codes remain unavailable. */
static bool transmit_signal(const board_subghz_signal_t *sig, const int32_t *pulses, size_t count)
{
    if (!pulses || count < 2 || sig->rolling) {
        return false;
    }
    static EXT_RAM_BSS_ATTR int32_t encoded[PULSES_MAX];
    const size_t n = board_subghz_encode(sig, encoded, PULSES_MAX);
    os_haptic_click();
    return board_subghz_transmit(sig->frequency, sig->preset, n >= 2 ? encoded : pulses, n >= 2 ? n : count);
}

static void tx_send(lv_event_t *e)
{
    (void)e;
    if (s_focus.rolling) {
        return;
    }
    const bool ok = transmit_signal(&s_focus, s_focus_pulses, s_focus_pulse_count);
    if (s_status_lbl) {
        lv_label_set_text(s_status_lbl, T(ok ? T_TX_DONE : T_TX_FAIL));
        lv_obj_set_style_text_color(s_status_lbl, lv_color_hex(ok ? SG_GREEN : 0xf85149), 0);
    }
}

/* --- the detail view ------------------------------------------------------ */

static bool workbench_save(
    const board_subghz_signal_t *sig, const int32_t *pulses, size_t count, char *name, size_t cap)
{
    mkdir(SUBGHZ_DIR, 0777);
    /* A reboot resets LVGL ticks. Probe filenames before saving so neither a
     * reboot nor two captures in one tick overwrites an existing signal. */
    for (unsigned suffix = 0; suffix < 10000; suffix++) {
        snprintf(name, cap, "signal-%lu-%u", (unsigned long)lv_tick_get(), suffix);
        char path[128];
        struct stat st;
        snprintf(path, sizeof(path), SUBGHZ_DIR "/%s.sub", name);
        if (stat(path, &st) == 0) {
            continue;
        }
        if (store_save(name, sig, pulses, count)) {
            return true;
        }
        remove(path);
        return false;
    }
    return false;
}
static void workbench_pause(void)
{
    s_workbench_active = true;
    board_subghz_record_stop();
    s_recording = false;
    board_subghz_analyse_stop();
    board_subghz_stop();
    wake_sync();
}
static bool workbench_send(const board_subghz_signal_t *sig, const int32_t *pulses, size_t count)
{
    return transmit_signal(sig, pulses, count);
}

static void saved_group(lv_event_t *e)
{
    (void)e;
    if (s_saved_sel >= 0 && s_saved_sel < s_saved_count) {
        subghz_workbench_save(&s_focus, s_focus_pulses, s_focus_pulse_count, s_saved_names[s_saved_sel]);
    }
}
static void saved_raw(lv_event_t *e)
{
    (void)e;
    if (s_saved_sel >= 0 && s_saved_sel < s_saved_count) {
        subghz_workbench_raw_open(&s_focus, s_focus_pulses, s_focus_pulse_count, s_saved_names[s_saved_sel]);
    }
}

static void focus_resize(lv_event_t *e)
{
    (void)e;
    if (s_focus_root && wide() != s_focus_wide) {
        s_focus_relayout = true;
    }
}

static void focus_root(lv_obj_t *root, bool file)
{
    if (s_focus_root == root) {
        lv_obj_clean(root);
    } else {
        lv_obj_add_event_cb(root, focus_resize, LV_EVENT_SIZE_CHANGED, NULL);
    }
    s_focus_root = root;
    s_focus_file = file;
    s_focus_wide = wide();
    s_focus_relayout = false;
    sg_root_style(root);
}

static void detail_build(lv_obj_t *root)
{
    focus_root(root, false);
    workbench_chrome(root, SG_CAPTURE);
    lv_obj_t *body = sg_box(root, wide() ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN, false);
    lv_obj_set_height(body, 0);
    lv_obj_set_flex_grow(body, 1);
    lv_obj_set_style_pad_column(body, 24, 0);
    lv_obj_t *left = sg_box(body, LV_FLEX_FLOW_COLUMN, false);
    lv_obj_t *right = sg_box(body, LV_FLEX_FLOW_COLUMN, false);
    if (wide()) {
        lv_obj_set_size(left, LV_PCT(47), LV_PCT(100));
        lv_obj_set_size(right, 0, LV_PCT(100));
        sg_grow(right);
    } else {
        lv_obj_set_height(left, 0);
        lv_obj_set_flex_grow(left, 1);
        lv_obj_set_height(right, 400);
    }
    lv_obj_t *info = sg_scroll(left);
    lv_obj_t *head = card(info);
    char sub[80];
    snprintf(sub, sizeof(sub), "%lu.%02lu MHz · %s", (unsigned long)(s_focus.frequency / 1000000u),
        (unsigned long)((s_focus.frequency % 1000000u) / 10000u), PRESETS[s_focus.preset % PRESET_COUNT]);
    if (s_focus.sub[0] && s_focus.protocol[0] && strcmp(s_focus.protocol, "RAW") != 0) {
        subghz_workbench_result_info(head, &s_focus);
    } else {
        sg_heading(head, s_focus.protocol[0] ? s_focus.protocol : T(T_RAW), sub);
        if (s_focus.text[0]) {
            sg_prose(head, s_focus.text, &aether_font_20, SG_MUTED);
        }
    }
    if (s_focus.rolling) {
        sg_prose(head, T(T_ROLLING_WHY), &aether_font_20, 0xf0b429);
    }
    pulse_trace(head, s_focus_pulses, s_focus_pulse_count, 64, SG_LILAC);
    s_status_lbl = sg_prose(head, "", &aether_font_20, SG_GREEN);
    lv_obj_t *choices = sg_box(right, LV_FLEX_FLOW_COLUMN, false);
    lv_obj_set_height(choices, 0);
    lv_obj_set_flex_grow(choices, 1);
    subghz_workbench_save_choices(choices, &s_focus, s_focus_pulses, s_focus_pulse_count);
    lv_obj_t *row = sg_row(right, OS_ROW_MIN);
    lv_obj_t *back = action(row, T(T_RETURN_CAPTURE), capture_stop, SG_INSET);
    lv_obj_t *caption = lv_obj_get_child(back, 0);
    lv_obj_set_style_text_font(caption, &aether_font_20, 0);
    lv_label_set_long_mode(caption, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_t *send = action(row, T(T_SEND), tx_send, SG_INSET);
    if (s_focus.rolling || s_focus_pulse_count < 2) {
        lv_obj_add_state(send, LV_STATE_DISABLED);
    }
}

static void detail_destroy(void)
{
    s_status_lbl = NULL;
    s_detail_pane = s_focus_root = NULL;
    s_focus_relayout = false;
    free(s_focus_pulses);
    s_focus_pulses = NULL;
    s_focus_pulse_count = 0;
}

static void detail_open(void)
{
    workbench_pause();
    static const os_view_t v = {.on_create = detail_build, .on_destroy = detail_destroy};
    os_view_push(&v);
}

static void signal_clicked(lv_event_t *e)
{
    const int idx = (int)(intptr_t)lv_event_get_user_data(e);
    if (idx < 0 || idx >= s_signal_count) {
        return;
    }

    s_focus = s_signals[idx];
    free(s_focus_pulses);
    s_focus_pulses = malloc(PULSES_MAX * sizeof(int32_t));
    s_focus_pulse_count = s_focus_pulses ? board_subghz_last_pulses(s_focus_pulses, PULSES_MAX) : 0;
    detail_open();
}

/* --- LISTEN --------------------------------------------------------------- */

static void list_row(lv_obj_t *parent, const board_subghz_signal_t *sig, int idx)
{
    lv_obj_t *c = card(parent);
    lv_obj_set_clickable(c, true);
    lv_obj_set_height(c, 112);
    lv_obj_add_event_cb(c, signal_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)idx);
    lv_obj_t *name = sg_prose(c, sig->protocol[0] ? sig->protocol : T(T_RAW), &aether_font_26, SG_TEXT);
    lv_label_set_long_mode(name, LV_LABEL_LONG_MODE_DOTS);
    char summary[96];
    char repeats[24];
    first_line(sig->text, summary, sizeof(summary));
    snprintf(repeats, sizeof(repeats), T(T_REPEATS), (unsigned)sig->count);
    char meta[128];
    snprintf(meta, sizeof(meta), "%s · %s", summary, repeats);
    lv_obj_t *l = muted(c, sig->rolling ? T(T_ROLLING) : meta);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
    if (sig->rolling) {
        lv_obj_set_style_text_color(l, lv_color_hex(0xf0b429), 0);
    }
}

static void listen_refresh(void)
{
    if (!s_list) {
        return;
    }
    lv_obj_clean(s_list);

    if (s_signal_count == 0) {
        /* "Nothing heard" and "heard something we cannot read" are different
         * answers, and the second is the one a rolling-code remote produces:
         * the RSSI jumps every time the button goes down and no decoder ever
         * fires. Telling them apart is what the swing in RSSI is for -- a band
         * that only ever sits at its floor is quiet; one that lifts ten
         * decibels and comes back had somebody talking on it. */
        if (s_rssi_swing_db >= HEARD_SWING_DB) {
            os_empty(s_list, T(T_HEARD), T(T_HEARD_HINT));
        } else {
            os_empty(s_list, T(T_EMPTY_LISTEN), T(T_EMPTY_LISTEN_HINT));
        }
    } else {
        for (int i = 0; i < s_signal_count; i++) {
            list_row(s_list, &s_signals[i], i);
        }
    }
    s_drawn_count = s_signal_count;
    if (s_review_btn) {
        if (s_signal_count) {
            lv_obj_remove_state(s_review_btn, LV_STATE_DISABLED);
        } else {
            lv_obj_add_state(s_review_btn, LV_STATE_DISABLED);
        }
    }

    if (s_count_lbl) {
        char c[32];
        snprintf(c, sizeof(c), T(T_RECEIVED_N), (unsigned)s_signal_count);
        lv_label_set_text(s_count_lbl, c);
    }
}

static void review_signal(lv_event_t *e)
{
    (void)e;
    if (!s_signal_count) {
        return;
    }
    s_focus = s_signals[0];
    free(s_focus_pulses);
    s_focus_pulses = malloc(PULSES_MAX * sizeof(int32_t));
    s_focus_pulse_count = s_focus_pulses ? board_subghz_last_pulses(s_focus_pulses, PULSES_MAX) : 0;
    detail_open();
}

static void capture_stop(lv_event_t *e)
{
    (void)e;
    s_next_mode = MODE_CAPTURE;
}

static void build_listen(lv_obj_t *left, lv_obj_t *right)
{
    sg_heading(left, T(T_SIGNALS_RECEIVED), NULL);
    s_count_lbl = muted(left, "");
    s_list = sg_scroll(left);
    os_corner_list_end(s_list, 0);
    listen_refresh();
    lv_obj_t *live = card(right);
    lv_obj_set_height(live, 0);
    lv_obj_set_flex_grow(live, 1);
    lv_obj_set_style_pad_row(live, 8, 0);
    s_status_lbl =
        sg_prose(live, board_subghz_running() ? T(T_LISTENING) : T(T_NO_RADIO), &aether_font_20, SG_LILAC);
    EXT_RAM_BSS_ATTR static int32_t preview[256];
    size_t n = board_subghz_last_pulses(preview, 256);
    s_live_trace = pulse_trace(live, preview, n, 72, SG_LILAC);
    s_rssi_lbl = sg_prose(live, "—", &aether_font_26, SG_GREEN);
    lv_obj_t *row = sg_row(right, OS_ROW_MIN);
    s_review_btn = action(row, T(T_REVIEW), review_signal, SG_ACCENT);
    if (!s_signal_count) {
        lv_obj_add_state(s_review_btn, LV_STATE_DISABLED);
    }
    action(row, T(T_REC_STOP), capture_stop, SG_INSET);
}

/* --- RECORD --------------------------------------------------------------- */

static void record_review(lv_event_t *e)
{
    (void)e;
    board_subghz_record_stop();
    s_recording = false;
    wake_sync();
    free(s_focus_pulses);
    s_focus_pulses = malloc(PULSES_MAX * sizeof(int32_t));
    s_focus_pulse_count = s_focus_pulses ? board_subghz_record_take(s_focus_pulses, PULSES_MAX) : 0;
    memset(&s_focus, 0, sizeof(s_focus));
    s_focus.frequency = s_freq_hz;
    s_focus.preset = (uint8_t)s_preset;
    s_focus.pulses = (uint32_t)s_focus_pulse_count;
    detail_open();
}

static void record_toggle(lv_event_t *e)
{
    (void)e;
    if (s_recording) {
        record_review(NULL);
        return;
    }
    s_recording = board_subghz_record_start();
    s_rec_started_ms = lv_tick_get();
    build_body();
    wake_sync();
}

static void build_record(lv_obj_t *left, lv_obj_t *right)
{
    sg_heading(left, T(T_RECORD_RAW), T(T_RAW_HINT));
    lv_obj_t *trace = card(left);
    EXT_RAM_BSS_ATTR static int32_t preview[256];
    size_t n = board_subghz_record_take(preview, 256);
    s_live_trace = pulse_trace(trace, preview, n, 104, SG_LILAC);
    lv_obj_t *live = card(right);
    lv_obj_set_height(live, 0);
    lv_obj_set_flex_grow(live, 1);
    lv_obj_set_style_pad_row(live, 8, 0);
    sg_prose(live, T(s_recording ? T_RECORDING_RAW : T_RECORD_RAW), &aether_font_32, SG_TEXT);
    s_rec_pulses = muted(live, "");
    s_rec_time = sg_prose(live, "00:00", &aether_font_32, SG_TEXT);
    s_rssi_lbl = sg_prose(live, "—", &aether_font_26, SG_GREEN);
    lv_obj_t *row = sg_row(right, OS_ROW_MIN);
    lv_obj_t *b = action(row, T(s_recording ? T_REC_STOP : T_REC_START), record_toggle, SG_ACCENT);
    s_rec_btn_lbl = lv_obj_get_child(b, 0);
    action(row, T(T_DISCARD), capture_stop, SG_INSET);
}

/* --- SAVED ---------------------------------------------------------------- */

static void saved_detail(void);

static void file_detail_create(lv_obj_t *root)
{
    focus_root(root, true);
    workbench_chrome(root, SG_FILES);
    s_detail_pane = sg_box(root, LV_FLEX_FLOW_COLUMN, false);
    lv_obj_set_height(s_detail_pane, 0);
    lv_obj_set_flex_grow(s_detail_pane, 1);
    saved_detail();
}

static void saved_clicked(lv_event_t *e)
{
    s_saved_sel = (int)(intptr_t)lv_event_get_user_data(e);
    if (wide()) {
        saved_detail();
    } else {
        static const os_view_t v = {.on_create = file_detail_create, .on_destroy = detail_destroy};
        os_view_push(&v);
    }
}

static void saved_delete(lv_event_t *e)
{
    const int idx = (int)(intptr_t)lv_event_get_user_data(e);
    if (idx < 0 || idx >= s_saved_count) {
        return;
    }
    store_delete(s_saved_names[idx]);
    os_haptic_click();
    s_saved_sel = -1;
    build_body();
}

static void saved_detail(void)
{
    if (!s_detail_pane) {
        return;
    }
    lv_obj_clean(s_detail_pane);
    if (s_saved_sel < 0 || s_saved_sel >= s_saved_count) {
        os_empty(s_detail_pane, T(T_PICK), T(T_PICK_HINT));
        return;
    }
    free(s_focus_pulses);
    s_focus_pulses = malloc(PULSES_MAX * sizeof(int32_t));
    s_focus_pulse_count = 0;
    memset(&s_focus, 0, sizeof(s_focus));
    bool ok = s_focus_pulses && store_load(s_saved_names[s_saved_sel], &s_focus, s_focus_pulses, PULSES_MAX,
                                    &s_focus_pulse_count);
    lv_obj_t *c = card(s_detail_pane);
    lv_obj_set_height(c, 0);
    lv_obj_set_flex_grow(c, 1);
    lv_obj_set_style_pad_row(c, 8, 0);
    lv_obj_t *nm = sg_prose(c, s_saved_names[s_saved_sel], &aether_font_32, SG_TEXT);
    lv_label_set_long_mode(nm, LV_LABEL_LONG_MODE_DOTS);
    char sub[96];
    snprintf(sub, sizeof(sub), "%s · %lu.%02lu MHz · %s", s_focus.protocol[0] ? s_focus.protocol : T(T_RAW),
        (unsigned long)(s_focus.frequency / 1000000u),
        (unsigned long)((s_focus.frequency % 1000000u) / 10000u), PRESETS[s_focus.preset % PRESET_COUNT]);
    lv_obj_t *meta = muted(c, sub);
    lv_label_set_long_mode(meta, LV_LABEL_LONG_MODE_DOTS);
    pulse_trace(c, s_focus_pulses, s_focus_pulse_count, 64, SG_LILAC);
    const char *status;
    if (ok) {
        if (s_focus.rolling) {
            status = T(T_ROLLING);
        } else {
            status = "";
        }
    } else {
        status = T(T_FILE_ERROR);
    }
    s_status_lbl = muted(c, status);
    lv_obj_t *row = sg_row(s_detail_pane, OS_ROW_MIN);
    lv_obj_t *send = action(row, T(T_SEND), tx_send, SG_ACCENT);
    if (!ok || s_focus.rolling || !s_focus_pulse_count) {
        lv_obj_add_state(send, LV_STATE_DISABLED);
    }
    if (!s_focus.protocol[0] || !strcmp(s_focus.protocol, "RAW")) {
        action(row, T(T_RAW_LAB), saved_raw, SG_INSET);
    } else {
        action(row, T(T_GROUP), saved_group, SG_INSET);
    }
}

static void build_saved(lv_obj_t *left, lv_obj_t *right)
{
    store_list();
    os_swipe_close_open();

    lv_obj_t *list = lv_obj_create(left);
    lv_obj_set_width(list, LV_PCT(100));
    lv_obj_set_flex_grow(list, 1);
    lv_obj_set_style_bg_opa(list, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(list, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(list, 0, LV_PART_MAIN);
    os_corner_list_end(list, 0);
    lv_obj_set_style_pad_row(list, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scroll_dir(list, LV_DIR_VER);

    if (s_saved_count == 0) {
        os_empty(list, T(T_EMPTY_SAVED), T(T_EMPTY_SAVED_HINT));
    } else {
        for (int i = 0; i < s_saved_count; i++) {
            /* os_swipe owns swipe-to-delete: the gesture only OFFERS, a second
             * deliberate tap deletes. See APP-PATTERN §4. */
            lv_obj_t *front = os_swipe_row_create(list, saved_delete, saved_clicked, (void *)(intptr_t)i);
            lv_obj_set_style_bg_color(front, lv_color_hex(SG_CARD), LV_PART_MAIN);
            lv_obj_set_style_pad_all(front, 20, LV_PART_MAIN);
            lv_obj_set_height(front, 112);
            lv_obj_set_style_pad_row(front, 8, 0);
            lv_obj_set_style_radius(front, 20, 0);
            lv_obj_set_flex_flow(front, LV_FLEX_FLOW_COLUMN);
            lv_obj_set_flex_align(front, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

            lv_obj_t *nm = lv_label_create(front);
            lv_label_set_text(nm, s_saved_names[i]);
            lv_label_set_long_mode(nm, LV_LABEL_LONG_MODE_DOTS);
            lv_obj_set_width(nm, LV_PCT(100));
            lv_obj_set_style_text_font(nm, &aether_font_26, LV_PART_MAIN);
            lv_obj_t *meta = muted(front, s_saved_meta[i]);
            lv_label_set_long_mode(meta, LV_LABEL_LONG_MODE_DOTS);
        }
    }

    sg_heading(left, T(T_SIGNAL_FILES), NULL);
    lv_obj_move_to_index(lv_obj_get_child(left, -1), 0);
    if (wide()) {
        s_detail_pane = right;
        saved_detail();
    } else {
        lv_obj_delete(right);
    }
}

/* --- the frequency sheet -------------------------------------------------- */

static void freq_chip_paint(void)
{
    if (!s_freq_chip) {
        return;
    }
    char t[96];
    char mhz[16];
    freq_label(s_freq_hz, mhz, sizeof(mhz));
    if (board_subghz_radio() == BOARD_SUBGHZ_RADIO_LR2021) {
        snprintf(t, sizeof(t), "%s MHz · %s · LR2021", mhz, PRESETS[s_preset]);
    } else {
        snprintf(t, sizeof(t), "%s MHz · %s", mhz, PRESETS[s_preset]);
    }
    lv_label_set_text(lv_obj_get_child(s_freq_chip, 0), t);
}

static void restart_radio(void)
{
    board_subghz_stop();
    if (board_subghz_available()) {
        /* A new band is a new noise floor: what was heard on the last one says
         * nothing about this one. */
        s_rssi_floor = 0.0f;
        s_rssi_peak = -127.0f;
        s_rssi_swing_db = 0.0f;
        board_subghz_start(s_freq_hz, (uint8_t)s_preset);
    }
    board_subghz_clear();
    s_signal_count = 0;
    if (s_mode == MODE_RECORD) {
        s_recording = board_subghz_record_start();
        s_rec_started_ms = lv_tick_get();
    }
    build_body();
}

static void freq_pick(lv_event_t *e)
{
    freq_set(FREQS[(int)(intptr_t)lv_event_get_user_data(e)].hz);
    os_modal_close();
    freq_chip_paint();
    restart_radio();
}

static void preset_pick(lv_event_t *e)
{
    s_preset = (int)(intptr_t)lv_event_get_user_data(e);
    os_modal_close();
    freq_chip_paint();
    restart_radio();
}

static void freq_sheet(lv_event_t *e)
{
    (void)e;
    lv_obj_t *m = os_modal_open(OS_MODAL_SHEET);

    lv_obj_t *title = lv_label_create(m);
    lv_label_set_text(title, T(T_FREQUENCY));
    lv_obj_set_style_text_font(title, &aether_font_20, LV_PART_MAIN);

    lv_obj_t *grid = lv_obj_create(m);
    lv_obj_set_width(grid, LV_PCT(100));
    lv_obj_set_height(grid, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(grid, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(grid, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(grid, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_row(grid, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_column(grid, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_scrollable(grid, false);

    for (int i = 0; i < FREQ_COUNT; i++) {
        lv_obj_t *b = lv_button_create(grid);
        lv_obj_set_size(b, 128, OS_CHIP_H);
        lv_obj_set_ext_click_area(b, OS_CHIP_EXT);
        lv_obj_set_style_radius(b, 8, LV_PART_MAIN);
        lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
        lv_obj_set_style_bg_color(b, lv_color_hex(i == s_freq_idx ? 0x1f6feb : 0x21262d), LV_PART_MAIN);
        lv_obj_add_event_cb(b, freq_pick, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_t *l = lv_label_create(b);
        char mhz[16];
        freq_label(FREQS[i].hz, mhz, sizeof(mhz));
        lv_label_set_text(l, mhz);
        lv_obj_set_style_text_font(l, &aether_font_16, LV_PART_MAIN);
        /* Outside the datasheet's band: reachable, just deafer. Saying so is
         * the difference between "worth trying" and "this thing is broken". */
        if (FREQS[i].hz < FREQ_IN_BAND_MIN) {
            lv_obj_set_style_text_color(l, lv_color_hex(0xd29922), LV_PART_MAIN);
        }
        lv_obj_center(l);
    }

    lv_obj_t *psub = lv_label_create(m);
    lv_label_set_text(psub, T(T_MODULATION));
    lv_obj_set_style_text_font(psub, &aether_font_16, LV_PART_MAIN);

    lv_obj_t *prow = lv_obj_create(m);
    lv_obj_set_width(prow, LV_PCT(100));
    lv_obj_set_height(prow, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(prow, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(prow, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(prow, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_column(prow, OS_CHIP_GAP, LV_PART_MAIN);
    lv_obj_set_flex_flow(prow, LV_FLEX_FLOW_ROW);
    lv_obj_set_scrollable(prow, false);
    for (int i = 0; i < PRESET_COUNT; i++) {
        lv_obj_t *b = lv_button_create(prow);
        lv_obj_set_height(b, OS_CHIP_H);
        lv_obj_set_flex_grow(b, 1);
        lv_obj_set_ext_click_area(b, OS_CHIP_EXT);
        lv_obj_set_style_radius(b, 8, LV_PART_MAIN);
        lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
        lv_obj_set_style_bg_color(b, lv_color_hex(i == s_preset ? 0x1f6feb : 0x21262d), LV_PART_MAIN);
        lv_obj_add_event_cb(b, preset_pick, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_t *l = lv_label_create(b);
        lv_label_set_text(l, PRESETS[i]);
        lv_obj_set_style_text_font(l, &aether_font_16, LV_PART_MAIN);
        lv_obj_center(l);
    }
}

/* --- the shell ------------------------------------------------------------ */

static int section(void)
{
    if (s_mode == MODE_REMOTES) {
        return SG_REMOTES;
    }
    if (s_mode == MODE_SAVED) {
        return SG_FILES;
    }
    return SG_CAPTURE;
}

static void seg_paint(void)
{
    for (int i = 0; i < MODE_COUNT; i++) {
        if (s_seg[i]) {
            lv_obj_set_style_bg_color(s_seg[i], lv_color_hex(section() == i ? SG_TINT : SG_INSET), 0);
            lv_obj_set_style_text_color(
                lv_obj_get_child(s_seg[i], 0), lv_color_hex(section() == i ? SG_LILAC : SG_TEXT), 0);
        }
    }
}

/* --- ANALYSE --------------------------------------------------------------
 *
 * The question this answers comes BEFORE every other one in the app: which
 * frequency is this remote on? Without it a person tries the list by hand, and
 * a remote that answers on none of the four they tried looks like a broken
 * radio. The sweep is the board's; this is the readout. */

static lv_obj_t *s_an_list, *s_an_freq, *s_an_bar, *s_an_rssi, *s_an_pos, *s_an_count;

/* THE LIST IS UPDATED IN PLACE, and that is not an optimisation.
 *
 * A sweep finishes several times a second. Rebuilding the whole list on each
 * one destroys the objects the finger is holding, so the list could not be
 * scrolled at all. Only a change in WHICH
 * frequencies are listed, or their order, justifies new objects; a stronger
 * reading on a row already shown is three label writes.
 *
 * (The listen list gets away with rebuilding because its content changes when
 * a remote is pressed, not on a timer.) */
#define AN_ROWS_MAX 8
static uint32_t s_an_row_hz[AN_ROWS_MAX];
static lv_obj_t *s_an_row_dbm[AN_ROWS_MAX], *s_an_row_bar[AN_ROWS_MAX], *s_an_row_meta[AN_ROWS_MAX];
static uint8_t s_an_rows;
static uint32_t s_an_selected_hz;

static void analyse_pick(lv_event_t *e)
{
    const uint32_t hz = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    if (hz == 0) {
        return;
    }

    os_haptic_click();
    freq_set(hz);
    s_rssi_floor = 0;
    s_rssi_peak = -127;
    s_rssi_swing_db = 0;
    s_next_mode = MODE_LISTEN;
}

/* The colour a reading earns. Three tiers, because two lie. */
static uint32_t peak_tier(float dbm)
{
    if (dbm > -60.0f) {
        return 0x3fb950;
    }
    if (dbm > -80.0f) {
        return 0xd29922;
    }
    return 0x6e7681;
}

static void peak_row(lv_obj_t *parent, const board_subghz_peak_t *p, int idx)
{
    const bool keep = idx >= 0 && idx < AN_ROWS_MAX;
    lv_obj_t *c = card(parent);
    lv_obj_set_clickable(c, true);
    lv_obj_add_event_cb(c, analyse_pick, LV_EVENT_CLICKED, (void *)(uintptr_t)p->frequency);
    if (idx == 0) {
        lv_obj_set_style_border_side(c, LV_BORDER_SIDE_LEFT, LV_PART_MAIN);
        lv_obj_set_style_border_width(c, 3, LV_PART_MAIN);
        lv_obj_set_style_border_color(c, lv_color_hex(0x1f6feb), LV_PART_MAIN);
    }

    lv_obj_t *top = lv_obj_create(c);
    lv_obj_set_width(top, LV_PCT(100));
    lv_obj_set_height(top, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(top, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(top, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(top, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(top, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(top, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scrollable(top, false);
    /* Not clickable: an inner container swallows the tap otherwise. */
    lv_obj_set_clickable(top, false);

    char hz[24];
    snprintf(hz, sizeof(hz), "%lu.%02lu MHz", (unsigned long)(p->frequency / 1000000u),
        (unsigned long)((p->frequency % 1000000u) / 10000u));
    lv_obj_t *l = lv_label_create(top);
    lv_label_set_text(l, hz);
    lv_obj_set_style_text_font(l, &aether_font_20, LV_PART_MAIN);

    /* Green is unmistakable, amber is worth trying, and grey is "heard, but
     * barely" -- which is most of what a band offers and should not look like
     * a result. */
    const uint32_t tier = peak_tier(p->peak_dbm);
    char dbm[16];
    snprintf(dbm, sizeof(dbm), "%d dBm", (int)p->peak_dbm);
    lv_obj_t *r = lv_label_create(top);
    lv_label_set_text(r, dbm);
    lv_obj_set_style_text_font(r, &aether_font_16, LV_PART_MAIN);
    lv_obj_set_style_text_color(r, lv_color_hex(tier), LV_PART_MAIN);
    if (keep) {
        s_an_row_dbm[idx] = r;
    }

    lv_obj_t *bar = lv_bar_create(c);
    lv_obj_set_width(bar, LV_PCT(100));
    lv_obj_set_height(bar, 6);
    lv_bar_set_range(bar, -110, -30);
    lv_bar_set_value(bar, (int32_t)p->peak_dbm, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(bar, lv_color_hex(0x21262d), LV_PART_MAIN);
    lv_obj_set_style_bg_color(bar, lv_color_hex(tier), LV_PART_INDICATOR);
    if (keep) {
        s_an_row_bar[idx] = bar;
    }

    char meta[64];
    char ago[24];
    char times[16];
    ago_text(p->age_ms, ago, sizeof(ago));
    snprintf(times, sizeof(times), T(T_REPEATS), (unsigned)p->hits);
    snprintf(meta, sizeof(meta), "%s · %s", ago, times);
    lv_obj_t *m = muted(c, meta);
    lv_obj_set_width(m, LV_PCT(100));
    if (keep) {
        s_an_row_meta[idx] = m;
    }
}

static void analyse_refresh(void)
{
    if (!s_an_list) {
        return;
    }

    board_subghz_peak_t peaks[AN_ROWS_MAX];
    const uint8_t n = board_subghz_analyse_peaks(peaks, AN_ROWS_MAX);
    s_an_selected_hz = n ? peaks[0].frequency : 0;
    if (s_an_freq) {
        char hz[24] = "—";
        if (n) {
            snprintf(hz, sizeof(hz), "%lu.%02lu MHz", (unsigned long)(peaks[0].frequency / 1000000u),
                (unsigned long)(peaks[0].frequency % 1000000u / 10000u));
        }
        lv_label_set_text(s_an_freq, hz);
    }
    if (s_an_rssi) {
        char rssi[24] = "—";
        if (n) {
            snprintf(rssi, sizeof(rssi), "%d dBm", (int)peaks[0].peak_dbm);
        }
        lv_label_set_text(s_an_rssi, rssi);
    }

    bool same_set = (n == s_an_rows);
    for (uint8_t i = 0; same_set && i < n; i++) {
        same_set = peaks[i].frequency == s_an_row_hz[i];
    }

    if (same_set && n > 0) {
        /* Same frequencies in the same order: touch the three things that move
         * and leave every object -- and the scroll position -- alone. */
        for (uint8_t i = 0; i < n; i++) {
            const uint32_t tier = peak_tier(peaks[i].peak_dbm);
            char dbm[16];
            snprintf(dbm, sizeof(dbm), "%d dBm", (int)peaks[i].peak_dbm);
            if (s_an_row_dbm[i]) {
                lv_label_set_text(s_an_row_dbm[i], dbm);
                lv_obj_set_style_text_color(s_an_row_dbm[i], lv_color_hex(tier), LV_PART_MAIN);
            }
            if (s_an_row_bar[i]) {
                lv_bar_set_value(s_an_row_bar[i], (int32_t)peaks[i].peak_dbm, LV_ANIM_OFF);
                lv_obj_set_style_bg_color(s_an_row_bar[i], lv_color_hex(tier), LV_PART_INDICATOR);
            }
            if (s_an_row_meta[i]) {
                char meta[64];
                char ago[24];
                char times[16];
                ago_text(peaks[i].age_ms, ago, sizeof(ago));
                snprintf(times, sizeof(times), T(T_REPEATS), (unsigned)peaks[i].hits);
                snprintf(meta, sizeof(meta), "%s · %s", ago, times);
                lv_label_set_text(s_an_row_meta[i], meta);
            }
        }
        return;
    }

    /* A new frequency, or a new order: rebuild, but come back to where the
     * finger left the list rather than snapping to the top. */
    const int32_t scroll = lv_obj_get_scroll_y(s_an_list);
    lv_obj_clean(s_an_list);
    for (uint8_t i = 0; i < AN_ROWS_MAX; i++) {
        s_an_row_dbm[i] = s_an_row_bar[i] = s_an_row_meta[i] = NULL;
    }

    if (n == 0) {
        os_empty(s_an_list, T(T_EMPTY_ANALYSE), T(T_EMPTY_ANALYSE_HINT));
    } else {
        for (uint8_t i = 0; i < n; i++) {
            s_an_row_hz[i] = peaks[i].frequency;
            peak_row(s_an_list, &peaks[i], i);
        }
    }
    s_an_rows = n;
    if (scroll > 0) {
        lv_obj_scroll_to_y(s_an_list, scroll, LV_ANIM_OFF);
    }

    if (s_an_count) {
        char c[32];
        snprintf(c, sizeof(c), T(T_FOUND_N), (unsigned)n);
        lv_label_set_text(s_an_count, c);
    }
}

static void analyse_stop_clicked(lv_event_t *e)
{
    (void)e;
    s_next_mode = MODE_CAPTURE;
}

static void analyse_listen_clicked(lv_event_t *e)
{
    (void)e;
    if (!s_an_selected_hz) {
        return;
    }
    freq_set(s_an_selected_hz);
    s_next_mode = MODE_LISTEN;
}

static void build_analyse(lv_obj_t *left, lv_obj_t *right)
{
    sg_heading(left, T(T_SEARCH_FREQUENCY), NULL);
    s_an_count = muted(left, "");
    s_an_list = sg_scroll(left);
    os_corner_list_end(s_an_list, 0);
    lv_obj_t *live = card(right);
    lv_obj_set_height(live, 0);
    lv_obj_set_flex_grow(live, 1);
    lv_obj_set_style_pad_row(live, 8, 0);
    muted(live, T(T_STRONGEST_SIGNAL));
    s_an_freq = sg_prose(live, "—", &aether_font_32, SG_TEXT);
    s_an_rssi = sg_prose(live, "—", &aether_font_26, SG_GREEN);
    s_an_pos = muted(live, "");
    lv_obj_t *actions = sg_row(right, OS_ROW_MIN);
    action(actions, T(T_LISTEN_HERE), analyse_listen_clicked, SG_ACCENT);
    action(actions, T(T_REC_STOP), analyse_stop_clicked, SG_INSET);
    s_an_rows = 0;
    for (uint8_t i = 0; i < AN_ROWS_MAX; i++) {
        s_an_row_dbm[i] = s_an_row_bar[i] = s_an_row_meta[i] = NULL;
    }
    analyse_refresh();
}

static void detect_clicked(lv_event_t *e)
{
    (void)e;
    subghz_workbench_detect(0);
}

static void build_capture(lv_obj_t *left, lv_obj_t *right)
{
    lv_obj_t *c = card(left);
    lv_obj_set_style_pad_all(c, 24, 0);
    sg_prose(c, T(T_ASSISTANT), &aether_font_20, SG_LILAC);
    sg_heading(c, T(T_DETECT_REMOTE), T(T_DETECT_HINT));
    sg_full(c, T(T_START_DETECTION), SG_ACCENT, detect_clicked, 0);
    sg_heading(right, T(T_MANUAL_CAPTURE), T(T_MANUAL_HINT));
    lv_obj_t *r = wide() ? sg_row(right, OS_ROW_MIN) : right;
    lv_obj_t *listen = sg_full(r, T(T_LISTEN), SG_CARD, mode_clicked, MODE_LISTEN);
    lv_obj_t *record = sg_full(r, T(T_RECORD_RAW), SG_CARD, mode_clicked, MODE_RECORD);
    if (wide()) {
        sg_grow(listen);
        sg_grow(record);
    }
    sg_full(right, T(T_SEARCH_FREQUENCY), SG_CARD, mode_clicked, MODE_ANALYSE);
}

static void build_body(void)
{
    if (!s_body) {
        return;
    }
    subghz_workbench_library_unmount();
    os_swipe_close_open();
    lv_obj_clean(s_body);
    s_list = s_detail_pane = s_review_btn = NULL;
    s_rssi_bar = s_rssi_lbl = s_status_lbl = s_count_lbl = NULL;
    s_rec_btn_lbl = s_rec_time = s_rec_pulses = s_live_trace = NULL;
    s_an_list = s_an_freq = s_an_bar = s_an_rssi = s_an_pos = s_an_count = NULL;
    if (s_mode == MODE_REMOTES) {
        lv_obj_set_flex_flow(s_body, LV_FLEX_FLOW_COLUMN);
        subghz_workbench_library_mount(s_body);
        wake_sync();
        return;
    }
    const bool w = wide();
    lv_obj_set_flex_flow(s_body, w ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN);
    lv_obj_t *left = sg_box(s_body, LV_FLEX_FLOW_COLUMN, false);
    lv_obj_t *right = sg_box(s_body, LV_FLEX_FLOW_COLUMN, false);
    if (w) {
        lv_obj_set_size(left, LV_PCT(s_mode == MODE_CAPTURE ? 48 : 55), LV_PCT(100));
        lv_obj_set_size(right, 0, LV_PCT(100));
        sg_grow(right);
    } else {
        lv_obj_set_height(left, 0);
        lv_obj_set_flex_grow(left, 1);
        lv_obj_set_height(right, s_mode == MODE_CAPTURE ? 432 : 336);
        if (s_mode == MODE_CAPTURE) {
            lv_obj_set_height(left, LV_SIZE_CONTENT);
            lv_obj_set_flex_grow(left, 0);
        }
    }
    switch (s_mode) {
    case MODE_CAPTURE:
        build_capture(left, right);
        break;
    case MODE_LISTEN:
        build_listen(left, right);
        break;
    case MODE_RECORD:
        build_record(left, right);
        break;
    case MODE_SAVED:
        build_saved(left, right);
        break;
    case MODE_ANALYSE:
        build_analyse(left, right);
        break;
    default:
        break;
    }
    wake_sync();
}

static void mode_clicked(lv_event_t *e)
{
    s_next_mode = (int)(intptr_t)lv_event_get_user_data(e);
}

static void seg_clicked(lv_event_t *e)
{
    static const subghz_mode_t modes[] = {MODE_REMOTES, MODE_CAPTURE, MODE_SAVED};
    s_next_mode = modes[(int)(intptr_t)lv_event_get_user_data(e)];
}

/* The tick's copy of the signal list. Sixteen records of ~620 bytes -- the
 * decoded text and the serialised .sub travel with each -- were a 10,104-byte
 * frame on the 16 KB LVGL task, five times a second (-Wframe-larger-than=4096,
 *). Only the LVGL task runs tick(), so one static copy is enough. */
EXT_RAM_BSS_ATTR static board_subghz_signal_t s_fresh[16];

/* Who has the radio, for the status bar and for the LR2021's priority
 * (os_svc.h, "who has which chip"): claimed while it receives or analyses.
 * Without the keyboard the radio is the LR2021, and the claim is what sends
 * the ADS-B receiver waiting. */
static void chip_sync(void)
{
    const os_chip_t chip = board_subghz_radio() == BOARD_SUBGHZ_RADIO_LR2021 ? OS_CHIP_LORA : OS_CHIP_CC1101;
    if (board_subghz_running() || board_subghz_analysing()) {
        os_chip_claim(chip, "subghz", false);
    } else {
        os_chip_release(chip, "subghz");
    }
}

static void listen_tick(void)
{
    board_subghz_signal_t *fresh = s_fresh;
    const uint8_t n = board_subghz_signals(fresh, 16);
    /* Redraw only when the list actually changed: a rebuild every 200 ms
     * would fight the finger scrolling it. */
    bool changed = (n != s_signal_count);
    for (uint8_t i = 0; !changed && i < n; i++) {
        changed = fresh[i].hash != s_signals[i].hash || fresh[i].count != s_signals[i].count;
    }
    memcpy(s_signals, fresh, sizeof(fresh[0]) * n);
    s_signal_count = n;
    if (changed) {
        listen_refresh();
        EXT_RAM_BSS_ATTR static int32_t preview[256];
        size_t count = board_subghz_last_pulses(preview, 256);
        trace_update(s_live_trace, preview, count);
    }

    if (s_rssi_lbl) {
        const float rssi = board_subghz_rssi();
        /* A floor that only falls and a peak that only rises: the gap
         * between them is what "somebody transmitted" looks like. */
        if (rssi > -127.0f) {
            if (rssi < s_rssi_floor) {
                s_rssi_floor = rssi;
            }
            if (rssi > s_rssi_peak) {
                s_rssi_peak = rssi;
            }
            const float swing = s_rssi_peak - s_rssi_floor;
            if (swing > s_rssi_swing_db) {
                s_rssi_swing_db = swing;
                if (s_signal_count == 0) {
                    listen_refresh();
                }
            }
        }
        if (s_rssi_bar) {
            lv_bar_set_value(s_rssi_bar, (int32_t)rssi, LV_ANIM_OFF);
        }
        char r[24];
        snprintf(r, sizeof(r), "%d dBm", (int)rssi);
        lv_label_set_text(s_rssi_lbl, r);
    }
}

static void analyse_tick(void)
{
    uint32_t hz = 0;
    uint32_t passes = 0;
    float rssi = -127.0f;
    uint16_t idx = 0;
    uint16_t total = 0;
    board_subghz_analyse_state(&hz, &rssi, &idx, &total, &passes);

    if (s_an_pos) {
        char pos[48];
        snprintf(pos, sizeof(pos), T(T_SWEEP_POS), (unsigned)idx, (unsigned)total, (unsigned long)passes);
        lv_label_set_text(s_an_pos, pos);
    }
    /* The list only redraws when a pass completed: rebuilding it every
     * 200 ms would fight the finger scrolling it. */
    static uint32_t last_pass;
    if (passes != last_pass) {
        last_pass = passes;
        analyse_refresh();
    }
}

static void record_tick(void)
{
    EXT_RAM_BSS_ATTR static int32_t preview[256];
    size_t count = board_subghz_record_take(preview, 256);
    trace_update(s_live_trace, preview, count);
    if (s_rssi_lbl) {
        char r[24];
        snprintf(r, sizeof(r), "%d dBm", (int)board_subghz_rssi());
        lv_label_set_text(s_rssi_lbl, r);
    }
    if (s_rec_pulses) {
        char n[32];
        snprintf(n, sizeof(n), T(T_PULSES_N), (unsigned)board_subghz_record_len());
        lv_label_set_text(s_rec_pulses, n);
    }
    if (s_rec_time) {
        const uint32_t s = (lv_tick_get() - s_rec_started_ms) / 1000u;
        char t2[16];
        snprintf(t2, sizeof(t2), "%02lu:%02lu", (unsigned long)(s / 60u), (unsigned long)(s % 60u));
        lv_label_set_text(s_rec_time, t2);
    }
}

static void tick(lv_timer_t *t)
{
    (void)t;
    wake_sync();
    chip_sync();
    if (s_next_mode >= 0) {
        const subghz_mode_t next = (subghz_mode_t)s_next_mode;
        while (os_view_depth() > 1) {
            os_view_pop();
        }
        s_next_mode = -1;
        s_workbench_active = false;
        set_mode(next);
    }
    if (s_focus_root && s_focus_relayout && os_view_depth() == 2) {
        if (s_focus_file) {
            file_detail_create(s_focus_root);
        } else {
            detail_build(s_focus_root);
        }
    }
    if (s_workbench_active || os_view_depth() > 1) {
        return;
    }
    if (s_relayout_pending) {
        s_relayout_pending = false;
        s_was_wide = wide();
        header_layout();
        build_body();
    }

    if (s_mode == MODE_LISTEN) {
        listen_tick();
    } else if (s_mode == MODE_ANALYSE) {
        analyse_tick();
    } else if (s_mode == MODE_RECORD && s_recording) {
        record_tick();
    }
}

/* Resize handlers only request a later rebuild. Creating widgets while LVGL
 * is resolving a flex layout can keep the layout from ever settling. */
static void on_resize(lv_event_t *e)
{
    (void)e;
    if (s_root && wide() != s_was_wide) {
        s_relayout_pending = true;
    }
}

static lv_obj_t *chrome(lv_obj_t *root, int active, bool main)
{
    lv_obj_t *nav = sg_row(root, 96);
    lv_obj_set_style_pad_column(nav, 32, 0);
    lv_obj_t *tabs = sg_row(nav, OS_CHIP_H);
    lv_obj_set_width(tabs, wide() ? LV_PCT(60) : LV_PCT(100));
    lv_obj_set_style_pad_column(tabs, 32, 0);
    const int ids[] = {T_LIBRARY, T_CAPTURE, T_FILES};
    for (int i = 0; i < 3; i++) {
        lv_obj_t *b = sg_button(tabs, T(ids[i]), OS_CHIP_H, active == i ? SG_TINT : SG_INSET, seg_clicked, i);
        sg_grow(b);
        lv_obj_t *caption = lv_obj_get_child(b, 0);
        lv_obj_set_width(caption, LV_PCT(100));
        lv_label_set_long_mode(caption, LV_LABEL_LONG_MODE_WRAP);
        if (os_i18n_lang() != OS_LANG_EN && os_i18n_lang() != OS_LANG_ES) {
            lv_obj_set_style_text_font(caption, &aether_font_20, 0);
        }
        lv_obj_set_style_text_color(
            lv_obj_get_child(b, 0), lv_color_hex(active == i ? SG_LILAC : SG_TEXT), 0);
        if (main) {
            s_seg[i] = b;
        }
    }
    if (wide() && main) {
        lv_obj_t *gap = sg_box(nav, LV_FLEX_FLOW_COLUMN, false);
        sg_grow(gap);
        if (s_mode == MODE_LISTEN || s_mode == MODE_RECORD) {
            s_freq_chip = sg_button(nav, "", OS_CHIP_H, SG_CARD, freq_sheet, 0);
            freq_chip_paint();
        } else {
            sg_button(nav, T(T_ADD_REMOTE), OS_CHIP_H, SG_ACCENT, detect_clicked, 0);
        }
    }
    return nav;
}

static void workbench_chrome(lv_obj_t *root, int active)
{
    chrome(root, active, false);
}

static void header_layout(void)
{
    if (!s_bar) {
        return;
    }
    lv_obj_clean(s_bar);
    s_freq_chip = NULL;
    chrome(s_bar, section(), true);
    if (!wide() && (s_mode == MODE_LISTEN || s_mode == MODE_RECORD)) {
        lv_obj_t *row = sg_row(s_bar, 96);
        s_freq_chip = sg_button(row, "", OS_CHIP_H, SG_CARD, freq_sheet, 0);
        sg_grow(s_freq_chip);
        freq_chip_paint();
    }
    seg_paint();
}

static void saved_to_remote(void)
{
    s_next_mode = MODE_REMOTES;
}

static void on_create(lv_obj_t *root)
{
    s_root = root;
    s_was_wide = wide();
    s_relayout_pending = false;
    s_next_mode = -1;
    s_signal_count = s_drawn_count = 0;
    s_recording = false;
    s_workbench_active = false;
    s_saved_sel = -1;
    const subghz_workbench_port_t workbench = {.load = store_load,
        .save = workbench_save,
        .send = workbench_send,
        .pause = workbench_pause,
        .chrome = workbench_chrome,
        .saved = saved_to_remote};
    subghz_workbench_init(&workbench);
    sg_root_style(root);
    lv_obj_add_event_cb(root, on_resize, LV_EVENT_SIZE_CHANGED, NULL);
    s_bar = sg_box(root, LV_FLEX_FLOW_COLUMN, false);
    s_body = sg_box(root, LV_FLEX_FLOW_COLUMN, false);
    lv_obj_set_height(s_body, 0);
    lv_obj_set_flex_grow(s_body, 1);
    lv_obj_set_style_pad_column(s_body, 24, 0);
    s_rssi_floor = 0;
    s_rssi_peak = -127;
    s_rssi_swing_db = 0;
    set_mode(MODE_REMOTES);
    if (!s_tick) {
        s_tick = lv_timer_create(tick, 100, NULL);
    }
}

static void on_resume(void)
{
    s_workbench_active = false;
    if (s_next_mode >= 0) {
        return;
    }
    s_relayout_pending = false;
    s_was_wide = wide();
    if (s_mode == MODE_ANALYSE) {
        board_subghz_analyse_start();
    } else if (s_mode == MODE_LISTEN || s_mode == MODE_RECORD) {
        board_subghz_start(s_freq_hz, (uint8_t)s_preset);
    }
    header_layout();
    build_body();
}

static bool on_back(void)
{
    if (s_mode == MODE_REMOTES) {
        return subghz_workbench_library_back();
    }
    if (s_mode == MODE_LISTEN || s_mode == MODE_RECORD || s_mode == MODE_ANALYSE) {
        s_next_mode = MODE_CAPTURE;
        return true;
    }
    s_next_mode = MODE_REMOTES;
    return s_mode != MODE_REMOTES;
}

static void on_destroy(void)
{
    subghz_workbench_cleanup();
    if (s_tick) {
        lv_timer_delete(s_tick);
        s_tick = NULL;
    }
    board_subghz_record_stop();
    board_subghz_analyse_stop();
    board_subghz_stop();
    chip_sync();
    s_recording = false;
    wake_release();
    os_modal_close();
    os_swipe_close_open();
    free(s_focus_pulses);
    s_focus_pulses = NULL;
    s_focus_pulse_count = 0;
    s_recording = false;
    s_root = s_body = s_bar = s_segments = s_tuning_row = NULL;
    s_list = s_detail_pane = NULL;
    s_freq_chip = NULL;
    s_seg[0] = s_seg[1] = s_seg[2] = NULL;
    s_rssi_bar = s_rssi_lbl = s_status_lbl = s_count_lbl = NULL;
    s_rec_btn_lbl = s_rec_time = s_rec_pulses = s_live_trace = NULL;
}

static const char *subghz_name(void)
{
    return T(T_NAME);
}

/* The accessory's CC1101, or the LR2021 on the boards that carry one: with
 * neither, no app, hidden from Home (not dimmed), like NFC. The LoRa chip is
 * identified after boot, so the shell's gate tick brings the tile in then. */
static bool subghz_present(void)
{
    return board_subghz_available();
}

static const os_app_t SUBGHZ_APP = {
    .id = "subghz",
    .name = subghz_name,
    .icon = AETHER_SYM_SUBGHZ,
    .color = 0x8957e5,
    .present = subghz_present,
    .on_create = on_create,
    .on_resume = on_resume,
    .on_destroy = on_destroy,
    .on_back = on_back,
};

void app_subghz_register(void)
{
    os_app_register(&SUBGHZ_APP);
}
