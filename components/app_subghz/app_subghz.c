/*
 * app_subghz — listen to the 300-928 MHz band, record what has no name, keep
 * what matters, and send it back.
 *
 * The radio is the CC1101 on the keyboard accessory (board_subghz.c), so the
 * app is `needs_keyboard` and never appears on Home without it -- exactly like
 * NFC, and for the same physical reason. Underneath it is Flipper Zero's
 * sub-GHz stack, ported (docs/apps/SUBGHZ.md); what this file owns is the
 * screen, the store and the questions asked before transmitting.
 *
 * THREE SEGMENTS, and the third is where the other two end up:
 *
 *  - ESCUCHAR turns the receiver on and lists what the decoders recognise. A
 *    row is a protocol and its own rendering of what it found; tapping one
 *    opens the detail, where it can be sent or saved.
 *  - GRABAR records the raw timings for the signals no decoder knows, which is
 *    most of the interesting ones. A recording can be replayed verbatim
 *    without any protocol having been understood -- that is the whole point.
 *  - GUARDADOS is the microSD, one file per signal, swipe-to-delete.
 *
 * LANDSCAPE IS THE PRIMARY ORIENTATION here, which is unusual and is not a
 * preference: the radio arrives with the keyboard, and attaching the keyboard
 * holds landscape. So the body is two panes side by side when it is wide --
 * list on the left, live signal or selection on the right, the shape Maps and
 * Settings already use -- and the same two stacked when it is not.
 *
 * SENDING ASKS FIRST, EVERY TIME. Not a setting, not a first-run warning: a
 * modal naming what is about to go out, on a band a person is responsible for.
 */
#include "app_subghz.h"
#include "subghz_workbench.h"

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
    {287800000u}, {290000000u}, {296000000u},
    {300000000u}, {303875000u}, {306000000u}, {310000000u},
    {315000000u}, {318000000u}, {330000000u}, {345000000u},
    {390000000u}, {418000000u},
    {433075000u}, {433420000u}, {433920000u}, {434420000u}, {434775000u},
    {438900000u},
    {868350000u}, {915000000u}, {925000000u},
};
#define FREQ_COUNT ((int)(sizeof(FREQS) / sizeof(FREQS[0])))
/* Where the datasheet's specified band begins; below it the app warns. */
#define FREQ_IN_BAND_MIN 300000000u

/* Megahertz with two decimals, from Hz. Generated rather than tabulated so an
 * ad-hoc frequency picked out of the analyser prints like every other one. */
static void freq_label(uint32_t hz, char *out, size_t cap)
{
    snprintf(out, cap, "%lu.%02lu", (unsigned long)(hz / 1000000u),
             (unsigned long)((hz % 1000000u) / 10000u));
}

/* 433.92 found by value, not by counting rows: the list grows from both ends
 * and a magic index is a silent way to boot on the wrong band. */
#define FREQ_DEFAULT_HZ 433920000u

/* The preset names are the modulation, and a modulation is not translated --
 * "AM650" is what it is called in every tool that speaks to these radios,
 * including the one a person may be comparing against. */
static const char *const PRESETS[] = {"AM650", "AM270", "FM238", "FM476"};
#define PRESET_COUNT 4

typedef enum { MODE_LISTEN, MODE_RECORD, MODE_SAVED, MODE_ANALYSE } subghz_mode_t;
#define MODE_COUNT 4

static lv_obj_t *s_root;
static lv_obj_t *s_body;
static lv_obj_t *s_bar, *s_segments, *s_tuning_row;
static bool s_relayout_pending;
static lv_obj_t *s_seg[MODE_COUNT];
static lv_obj_t *s_freq_chip;
static lv_timer_t *s_tick;
static subghz_mode_t s_mode;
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
        if (FREQS[i].hz == hz) { s_freq_idx = i; break; }
    }
}
static int s_preset = 0;

/* LISTEN */
static lv_obj_t *s_list;
static lv_obj_t *s_rssi_bar, *s_rssi_lbl, *s_status_lbl, *s_count_lbl;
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
EXT_RAM_BSS_ATTR static char s_saved_meta[64][32];
static int s_saved_count;
static int s_saved_sel = -1;
static lv_obj_t *s_detail_pane;

/* The signal a detail view is about: either a live one (index into s_signals)
 * or a stored one. Its pulses are loaded on demand, because 64 KB is not
 * something to keep a copy of per row. */
static board_subghz_signal_t s_focus;
static int32_t *s_focus_pulses;
static size_t s_focus_pulse_count;

static void build_body(void);
static void header_layout(void);
static void build_analyse(lv_obj_t *left, lv_obj_t *right);
static void seg_paint(void);

/* THE MODE, THE SEGMENT BAR AND THE BODY MUST AGREE, so one function moves all
 * three. They drifted apart once already: on_create painted the bar before it
 * reset the mode, so reopening the app highlighted the segment you left from
 * while showing the contents of Escuchar. Setting the mode anywhere else is
 * how that comes back. */
static void set_mode(subghz_mode_t m)
{
    s_mode = m;
    seg_paint();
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
    if (!s_wake_held) return;
    s_wake_held = false;
    os_power_wake_unlock();
}

static void wake_sync(void)
{
    const bool want = !s_workbench_active && ((s_mode == MODE_LISTEN) || (s_mode == MODE_ANALYSE) ||
                      (s_mode == MODE_RECORD && s_recording));
    if (want == s_wake_held) return;
    s_wake_held = want;
    if (want) os_power_wake_lock();
    else      os_power_wake_unlock();
}

/* --- helpers -------------------------------------------------------------- */

static bool wide(void)
{
    return lv_display_get_horizontal_resolution(NULL) >
           lv_display_get_vertical_resolution(NULL);
}

static lv_obj_t *card(lv_obj_t *parent)
{
    lv_obj_t *c = lv_obj_create(parent);
    lv_obj_set_width(c, LV_PCT(100));
    lv_obj_set_height(c, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(c, lv_color_hex(0x161b22), LV_PART_MAIN);
    lv_obj_set_style_border_width(c, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(c, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_all(c, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_row(c, 6, LV_PART_MAIN);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scrollable(c, false);
    return c;
}

/* Copy as much as fits and terminate. The strings here come out of a file on
 * the card, so they are as long as somebody made them; truncating is the
 * intent, and saying so explicitly is what keeps -Wformat-truncation from
 * being right. */
static void copy_str(char *dst, size_t cap, const char *src)
{
    if (!dst || cap == 0) return;
    const size_t n = src ? strnlen(src, cap - 1) : 0;
    if (n) memcpy(dst, src, n);
    dst[n] = '\0';
}

static lv_obj_t *muted(lv_obj_t *parent, const char *text)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_color(l, lv_color_hex(0x9aa4b2), LV_PART_MAIN);
    lv_obj_set_style_text_font(l, &aether_font_16, LV_PART_MAIN);
    return l;
}

static lv_obj_t *action(lv_obj_t *parent, const char *text, lv_event_cb_t cb, uint32_t colour)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_height(b, OS_TOUCH_COMFY);
    lv_obj_set_flex_grow(b, 1);
    lv_obj_set_style_radius(b, 10, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_color(b, lv_color_hex(colour), LV_PART_MAIN);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, &aether_font_16, LV_PART_MAIN);
    lv_obj_center(l);
    return b;
}

/* "hace 2 s" / "hace 4 min": a relative time, because an absolute one would
 * make a person do the subtraction. */
static void ago_text(uint32_t age_ms, char *out, size_t cap)
{
    const uint32_t d = age_ms / 1000u;
    if (d < 60u) snprintf(out, cap, T(T_AGO_S), (unsigned long)d);
    else         snprintf(out, cap, T(T_AGO_M), (unsigned long)(d / 60u));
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

static void trace_free(lv_event_t *e)
{
    free(lv_event_get_user_data(e));
}

static void pulse_trace(lv_obj_t *parent, const int32_t *pulses, size_t count,
                        int32_t height, uint32_t colour)
{
    if (!pulses || count < 2) return;
    if (count > TRACE_RUNS) count = TRACE_RUNS;

    /* Two points per run (the level held, then the edge), plus the start. */
    lv_point_precise_t *pts = malloc((count * 2 + 1) * sizeof(lv_point_precise_t));
    if (!pts) return;

    int64_t total = 0;
    for (size_t i = 0; i < count; i++) total += pulses[i] < 0 ? -pulses[i] : pulses[i];
    if (total <= 0) { free(pts); return; }

    /* Drawn in a 1000-unit box and scaled by the line's own width, so the
     * caller does not have to know the pane's size. */
    const int32_t top = 2, bottom = height - 2;
    int64_t at = 0;
    size_t n = 0;
    pts[n].x = 0;
    pts[n].y = pulses[0] > 0 ? top : bottom;
    n++;
    for (size_t i = 0; i < count; i++) {
        const int32_t d = pulses[i] < 0 ? -pulses[i] : pulses[i];
        const int32_t y = pulses[i] > 0 ? top : bottom;
        pts[n].x = (lv_value_precise_t)((at * 1000) / total);
        pts[n].y = y;
        n++;
        at += d;
        pts[n].x = (lv_value_precise_t)((at * 1000) / total);
        pts[n].y = y;
        n++;
    }

    lv_obj_t *line = lv_line_create(parent);
    lv_line_set_points(line, pts, (uint32_t)n);
    lv_obj_set_width(line, LV_PCT(100));
    lv_obj_set_height(line, height);
    lv_line_set_y_invert(line, false);
    lv_obj_set_style_line_color(line, lv_color_hex(colour), LV_PART_MAIN);
    lv_obj_set_style_line_width(line, 2, LV_PART_MAIN);
    lv_obj_set_style_line_rounded(line, false, LV_PART_MAIN);
    lv_obj_add_event_cb(line, trace_free, LV_EVENT_DELETE, pts);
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
static bool store_save(const char *name, const board_subghz_signal_t *sig,
                       const int32_t *pulses, size_t count)
{
    mkdir(SUBGHZ_DIR, 0777);
    char path[160];
    snprintf(path, sizeof(path), "%s/%s.sub", SUBGHZ_DIR, name);
    return board_subghz_save(path, sig, pulses, count);
}

/* The record this app wrote before phase 4. Still read, because tidying up a
 * file format is not a reason to lose somebody's saved signals. Nothing writes
 * it any more. */
static bool store_load_legacy(const char *name, board_subghz_signal_t *sig,
                              int32_t *pulses, size_t cap, size_t *count)
{
    char path[160];
    snprintf(path, sizeof(path), "%s/%s.asub", SUBGHZ_DIR, name);
    FILE *f = fopen(path, "r");
    if (!f) return false;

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
                if (src[0] == '\\' && src[1] == 'n') { sig->text[o++] = '\n'; src += 2; }
                else if (*src == '\r' || *src == '\n') src++;
                else sig->text[o++] = *src++;
            }
            sig->text[o] = '\0';
        } else if (!strncmp(line, "Pulses: ", 8)) {
            want = (size_t)strtoul(line + 8, NULL, 10);
        } else if (want && *count == 0) {
            char *p = line;
            while (*p && *count < cap && *count < want) {
                char *end = NULL;
                long v = strtol(p, &end, 10);
                if (end == p) break;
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

/* `.sub` first, the old record as a fallback. */
static bool store_load(const char *name, board_subghz_signal_t *sig,
                       int32_t *pulses, size_t cap, size_t *count)
{
    char path[160];
    snprintf(path, sizeof(path), "%s/%s.sub", SUBGHZ_DIR, name);
    if (board_subghz_load(path, sig, pulses, cap, count)) {
        /* A key file carries no prose of its own; its own text -- protocol,
         * bit count, key -- is the most honest thing to put on screen. */
        if (sig->sub[0]) copy_str(sig->text, sizeof(sig->text), sig->sub);
        return true;
    }
    return store_load_legacy(name, sig, pulses, cap, count);
}

static void store_list(void)
{
    s_saved_count = 0;
    DIR *d = opendir(SUBGHZ_DIR);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) && s_saved_count < (int)(sizeof(s_saved_names) / sizeof(s_saved_names[0]))) {
        const char *dot = strrchr(e->d_name, '.');
        if (!dot || (strcmp(dot, ".sub") && strcmp(dot, ".asub"))) continue;
        const size_t n = (size_t)(dot - e->d_name);
        if (n >= sizeof(s_saved_names[0])) continue;
        memcpy(s_saved_names[s_saved_count], e->d_name, n);
        s_saved_names[s_saved_count][n] = '\0';

        s_saved_meta[s_saved_count][0] = '\0';
        /* Long enough for the longest name a FAT directory can hand back, so
         * the compiler can see the format cannot truncate. */
        char path[sizeof(SUBGHZ_DIR) + sizeof(e->d_name) + 2];
        snprintf(path, sizeof(path), "%s/%s", SUBGHZ_DIR, e->d_name);
        FILE *f = fopen(path, "r");
        if (f) {
            char line[256], proto[24] = "";
            uint32_t hz = 0;
            /* Only the header; the pulse list is the rest of the file and is
             * not worth reading to draw one row. */
            while (fgets(line, sizeof(line), f)) {
                if (!strncmp(line, "Protocol: ", 10)) {
                    copy_str(proto, sizeof(proto), line + 10);
                    proto[strcspn(proto, "\r\n")] = '\0';
                } else if (!strncmp(line, "Frequency: ", 11)) {
                    hz = (uint32_t)strtoul(line + 11, NULL, 10);
                } else if (!strncmp(line, "Pulses: ", 8) ||
                           !strncmp(line, "RAW_Data: ", 10) ||
                           !strncmp(line, "Key: ", 5)) {
                    /* Both formats put the payload last; the first line of it
                     * is where a row stops caring. */
                    break;
                }
            }
            fclose(f);
            snprintf(s_saved_meta[s_saved_count], sizeof(s_saved_meta[0]),
                     "%s · %lu.%02lu", proto[0] ? proto : T(T_RAW),
                     (unsigned long)(hz / 1000000u),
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
    if (remove(path) == 0) return;
    snprintf(path, sizeof(path), "%s/%s.asub", SUBGHZ_DIR, name);
    remove(path);
}

/* --- transmitting: the question, then the shot ---------------------------- */

static void tx_do(lv_event_t *e)
{
    (void)e;
    os_modal_close();
    if (!s_focus_pulses || s_focus_pulse_count == 0) return;

    /* A decoded signal is re-encoded from its key rather than replayed from the
     * edges we heard: the protocol's nominal timings are cleaner than whatever
     * the air and the slicer made of them. Falls back to the recording when the
     * family has no encoder. */
    const int32_t *send = s_focus_pulses;
    size_t count = s_focus_pulse_count;
    static EXT_RAM_BSS_ATTR int32_t encoded[PULSES_MAX];
    const size_t n = board_subghz_encode(&s_focus, encoded, PULSES_MAX);
    if (n >= 2) {
        send = encoded;
        count = n;
    }

    os_haptic_click();
    const bool ok = board_subghz_transmit(s_focus.frequency, s_focus.preset, send, count);
    if (s_status_lbl) lv_label_set_text(s_status_lbl, ok ? T(T_TX_DONE) : T(T_TX_FAIL));
}

static void tx_cancel(lv_event_t *e) { (void)e; os_modal_close(); }

static void tx_ask(lv_event_t *e)
{
    (void)e;
    if (!s_focus_pulses || s_focus_pulse_count == 0) return;

    /* A rolling code is not refused because this build is incomplete -- it is
     * refused because the receiver will not accept it. Offering Send anyway
     * would teach a person that the radio is broken. */
    if (s_focus.rolling) {
        lv_obj_t *m = os_modal_open(OS_MODAL_CENTRE);

        lv_obj_t *t = lv_label_create(m);
        lv_label_set_text(t, T(T_ROLLING));
        lv_obj_set_style_text_font(t, &aether_font_20, LV_PART_MAIN);

        lv_obj_t *w = lv_label_create(m);
        lv_label_set_text(w, T(T_ROLLING_WHY));
        lv_label_set_long_mode(w, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_width(w, LV_PCT(100));
        lv_obj_set_style_text_font(w, &aether_font_16, LV_PART_MAIN);

        lv_obj_t *r = lv_obj_create(m);
        lv_obj_set_width(r, LV_PCT(100));
        lv_obj_set_height(r, LV_SIZE_CONTENT);
        lv_obj_set_style_bg_opa(r, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_border_width(r, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_all(r, 0, LV_PART_MAIN);
        lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
        lv_obj_set_scrollable(r, false);
        action(r, T(T_GOT_IT), tx_cancel, 0x21262d);
        return;
    }

    lv_obj_t *m = os_modal_open(OS_MODAL_CENTRE);

    lv_obj_t *title = lv_label_create(m);
    lv_label_set_text(title, T(T_TX_CONFIRM));
    lv_obj_set_style_text_font(title, &aether_font_20, LV_PART_MAIN);

    /* The SIGNAL's frequency, not the one the radio happens to be tuned to.
     * They differ for anything opened from Guardados, and the number in this
     * modal is the one the transmission will actually use. */
    char what[96], focus_mhz[16];
    freq_label(s_focus.frequency, focus_mhz, sizeof(focus_mhz));
    snprintf(what, sizeof(what), "%s · %s MHz · %s",
             s_focus.protocol[0] ? s_focus.protocol : T(T_RAW),
             focus_mhz, PRESETS[s_focus.preset % PRESET_COUNT]);
    muted(m, what);

    /* The warning is part of the question, not a footnote under it: this is
     * the moment a person decides, and it is the only moment they are told. */
    lv_obj_t *warn = lv_label_create(m);
    lv_label_set_text(warn, T(T_TX_WARN));
    lv_label_set_long_mode(warn, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(warn, LV_PCT(100));
    lv_obj_set_style_text_color(warn, lv_color_hex(0xf0b429), LV_PART_MAIN);
    lv_obj_set_style_text_font(warn, &aether_font_16, LV_PART_MAIN);

    lv_obj_t *row = lv_obj_create(m);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(row, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(row, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_column(row, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_scrollable(row, false);
    action(row, T(T_CANCEL), tx_cancel, 0x21262d);
    action(row, T(T_SEND), tx_do, 0x1f6feb);
}

/* --- the detail view ------------------------------------------------------ */

static void detail_save(lv_event_t *e)
{
    (void)e;
    subghz_workbench_save(&s_focus,s_focus_pulses,s_focus_pulse_count,NULL);
}

static bool workbench_save(const board_subghz_signal_t *sig,const int32_t *pulses,
                           size_t count,char *name,size_t cap)
{
    mkdir(SUBGHZ_DIR,0777);
    /* A reboot resets LVGL ticks. Probe filenames before saving so neither a
     * reboot nor two captures in one tick overwrites an existing signal. */
    for (unsigned suffix=0;suffix<10000;suffix++) {
        snprintf(name,cap,"signal-%lu-%u",(unsigned long)lv_tick_get(),suffix);
        char path[128]; struct stat st;
        snprintf(path,sizeof(path),SUBGHZ_DIR"/%s.sub",name);
        if (stat(path,&st)==0) continue;
        if (store_save(name,sig,pulses,count)) return true;
        remove(path); return false;
    }
    return false;
}
static void workbench_pause(void)
{
    s_workbench_active=true;
    board_subghz_record_stop(); s_recording=false;
    board_subghz_analyse_stop(); board_subghz_stop(); wake_sync();
}
static void workbench_send(const board_subghz_signal_t *sig,const int32_t *pulses,size_t count)
{
    int32_t *copy=malloc(count*sizeof(int32_t)); if (!copy) return;
    memcpy(copy,pulses,count*sizeof(int32_t));
    free(s_focus_pulses); s_focus_pulses=copy; s_focus_pulse_count=count; s_focus=*sig;
    tx_ask(NULL);
}
static void library_open(lv_event_t *e) { (void)e; subghz_workbench_library_open(); }
static void saved_group(lv_event_t *e)
{
    (void)e;
    if (s_saved_sel>=0 && s_saved_sel<s_saved_count)
        subghz_workbench_save(&s_focus,s_focus_pulses,s_focus_pulse_count,s_saved_names[s_saved_sel]);
}
static void saved_raw(lv_event_t *e)
{
    (void)e;
    if (s_saved_sel>=0 && s_saved_sel<s_saved_count)
        subghz_workbench_raw_open(&s_focus,s_focus_pulses,s_focus_pulse_count,s_saved_names[s_saved_sel]);
}

static void detail_build(lv_obj_t *root)
{
    lv_obj_set_flex_flow(root, wide() ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_column(root, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 10, LV_PART_MAIN);
    lv_obj_set_scrollable(root, true);
    lv_obj_set_scroll_dir(root, LV_DIR_VER);

    /* Left: what was decoded, in the protocol's own words. */
    lv_obj_t *left = lv_obj_create(root);
    lv_obj_set_flex_grow(left, 1);
    lv_obj_set_height(left, wide() ? LV_PCT(100) : LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(left, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(left, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(left, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_row(left, 10, LV_PART_MAIN);
    lv_obj_set_flex_flow(left, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scroll_dir(left, LV_DIR_VER);

    lv_obj_t *head = card(left);
    lv_obj_t *name = lv_label_create(head);
    lv_label_set_text(name, s_focus.protocol[0] ? s_focus.protocol : T(T_RAW));
    lv_obj_set_style_text_font(name, &aether_font_20, LV_PART_MAIN);
    char sub[80];
    snprintf(sub, sizeof(sub), "%lu.%02lu MHz · %s",
             (unsigned long)(s_focus.frequency / 1000000u),
             (unsigned long)((s_focus.frequency % 1000000u) / 10000u),
             PRESETS[s_focus.preset % PRESET_COUNT]);
    muted(head, sub);

    if (s_focus.text[0]) {
        lv_obj_t *body = card(left);
        lv_obj_t *l = lv_label_create(body);
        lv_label_set_text(l, s_focus.text);
        lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_width(l, LV_PCT(100));
        lv_obj_set_style_text_font(l, &aether_font_16, LV_PART_MAIN);
    }

    /* Right: the timings, the warning, and what can be done. */
    lv_obj_t *right = lv_obj_create(root);
    lv_obj_set_flex_grow(right, 1);
    lv_obj_set_height(right, wide() ? LV_PCT(100) : LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(right, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(right, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(right, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_row(right, 10, LV_PART_MAIN);
    lv_obj_set_flex_flow(right, LV_FLEX_FLOW_COLUMN);

    lv_obj_t *pulses = card(right);
    muted(pulses, T(T_PULSES_LABEL));
    if (s_focus_pulse_count >= 2) {
        pulse_trace(pulses, s_focus_pulses, s_focus_pulse_count, 56, 0x4c8dff);
    }
    char n[48];
    snprintf(n, sizeof(n), T(T_PULSES_N), (unsigned)s_focus_pulse_count);
    lv_obj_t *pn = lv_label_create(pulses);
    lv_label_set_text(pn, n);
    lv_obj_set_style_text_font(pn, &aether_font_20, LV_PART_MAIN);

    /* A rolling code gets its own card, and it is the FIRST thing on this
     * side: it is the answer to "why does the gate ignore this?", and a person
     * deserves it before they press Send and conclude the device is broken. */
    if (s_focus.rolling) {
        lv_obj_t *roll = card(right);
        lv_obj_set_style_bg_color(roll, lv_color_hex(0x2a1e14), LV_PART_MAIN);
        lv_obj_t *rt = lv_label_create(roll);
        lv_label_set_text(rt, T(T_ROLLING));
        lv_obj_set_style_text_color(rt, lv_color_hex(0xf0b429), LV_PART_MAIN);
        lv_obj_set_style_text_font(rt, &aether_font_20, LV_PART_MAIN);
        lv_obj_t *rw = lv_label_create(roll);
        lv_label_set_text(rw, T(T_ROLLING_WHY));
        lv_label_set_long_mode(rw, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_width(rw, LV_PCT(100));
        lv_obj_set_style_text_font(rw, &aether_font_16, LV_PART_MAIN);
    }

    lv_obj_t *warn = card(right);
    lv_obj_set_style_bg_color(warn, lv_color_hex(0x2a1e14), LV_PART_MAIN);
    lv_obj_t *wl = lv_label_create(warn);
    lv_label_set_text(wl, T(T_TX_WARN));
    lv_label_set_long_mode(wl, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(wl, LV_PCT(100));
    lv_obj_set_style_text_color(wl, lv_color_hex(0xf0b429), LV_PART_MAIN);
    lv_obj_set_style_text_font(wl, &aether_font_16, LV_PART_MAIN);

    lv_obj_t *row = lv_obj_create(right);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(row, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(row, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_column(row, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_scrollable(row, false);
    /* Send stays reachable on a rolling code -- pressing it is how a person
     * finds out why -- but it stops looking like the thing to do. */
    action(row, T(T_SEND), tx_ask, s_focus.rolling ? 0x21262d : 0x1f6feb);
    action(row, T(T_SAVE), detail_save, s_focus.rolling ? 0x1f6feb : 0x21262d);
}

static void detail_destroy(void)
{
    free(s_focus_pulses);
    s_focus_pulses = NULL;
    s_focus_pulse_count = 0;
}

static void detail_open(void)
{
    static const os_view_t v = {.on_create = detail_build, .on_destroy = detail_destroy};
    os_view_push(&v);
}

static void signal_clicked(lv_event_t *e)
{
    const int idx = (int)(intptr_t)lv_event_get_user_data(e);
    if (idx < 0 || idx >= s_signal_count) return;

    s_focus = s_signals[idx];
    free(s_focus_pulses);
    s_focus_pulses = malloc(PULSES_MAX * sizeof(int32_t));
    s_focus_pulse_count = s_focus_pulses
                              ? board_subghz_last_pulses(s_focus_pulses, PULSES_MAX)
                              : 0;
    detail_open();
}

/* --- LISTEN --------------------------------------------------------------- */

static void list_row(lv_obj_t *parent, const board_subghz_signal_t *sig, int idx)
{
    lv_obj_t *c = card(parent);
    lv_obj_set_clickable(c, true);
    lv_obj_add_event_cb(c, signal_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)idx);
    if (idx == 0) {
        /* The newest one, marked the way the mockup marks it. */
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
    lv_obj_set_flex_align(top, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scrollable(top, false);
    /* AND IT MUST NOT BE CLICKABLE. lv_obj_create objects are clickable by
     * default and LVGL does not bubble an event unless asked, so this inner
     * row would swallow every press that landed on the protocol name -- the
     * row would only open from the few pixels of padding around it. Found by
     * clicking the label in the simulator rather than the card. */
    lv_obj_set_clickable(top, false);

    lv_obj_t *nm = lv_label_create(top);
    lv_label_set_text(nm, sig->protocol[0] ? sig->protocol : T(T_RAW));
    lv_obj_set_style_text_font(nm, &aether_font_16, LV_PART_MAIN);

    char when[32];
    ago_text(sig->age_ms, when, sizeof(when));
    muted(top, when);

    /* The second line says what this signal IS, so repeating the protocol
     * name from the title would waste it. Every decoder prints a "Key:" line;
     * where it exists that is the identity a person compares against another
     * remote, and the first line's remainder ("24bit") is its size. */
    char summary[64];
    first_line(sig->text, summary, sizeof(summary));
    const char *rest = summary;
    const size_t plen = strlen(sig->protocol);
    if (plen && !strncmp(summary, sig->protocol, plen)) {
        rest = summary + plen;
        while (*rest == ' ') rest++;
    }

    char key[48] = "";
    const char *k = strstr(sig->text, "Key:");
    if (k) {
        k += 4;
        size_t i = 0;
        while (k[i] && k[i] != '\n' && k[i] != '\r' && i + 1 < sizeof(key)) {
            key[i] = k[i];
            i++;
        }
        key[i] = '\0';
    }

    char detail[128];
    if (key[0] && *rest) {
        snprintf(detail, sizeof(detail), "%s · %s", key, rest);
    } else if (key[0]) {
        snprintf(detail, sizeof(detail), "%s", key);
    } else {
        snprintf(detail, sizeof(detail), "%s", *rest ? rest : T(T_RAW));
    }
    if (sig->count > 1) {
        char tail[24];
        snprintf(tail, sizeof(tail), T(T_REPEATS), (unsigned)sig->count);
        const size_t at = strlen(detail);
        snprintf(detail + at, sizeof(detail) - at, " · %s", tail);
    }
    lv_obj_t *d = muted(c, detail);
    lv_label_set_long_mode(d, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(d, LV_PCT(100));

    if (sig->rolling) {
        lv_obj_t *r = lv_label_create(c);
        lv_label_set_text(r, T(T_ROLLING));
        lv_obj_set_style_text_color(r, lv_color_hex(0xf0b429), LV_PART_MAIN);
        lv_obj_set_style_text_font(r, &aether_font_16, LV_PART_MAIN);
    }
}

static void listen_refresh(void)
{
    if (!s_list) return;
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
        for (int i = 0; i < s_signal_count; i++) list_row(s_list, &s_signals[i], i);
    }
    s_drawn_count = s_signal_count;

    if (s_count_lbl) {
        char c[32];
        snprintf(c, sizeof(c), T(T_RECEIVED_N), (unsigned)s_signal_count);
        lv_label_set_text(s_count_lbl, c);
    }
}

static void build_listen(lv_obj_t *left, lv_obj_t *right)
{
    s_count_lbl = muted(left, "");
    s_list = lv_obj_create(left);
    lv_obj_set_width(s_list, LV_PCT(100));
    lv_obj_set_flex_grow(s_list, 1);
    lv_obj_set_style_bg_opa(s_list, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_list, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_list, 0, LV_PART_MAIN);
    os_corner_list_end(s_list, 0);
    lv_obj_set_style_pad_row(s_list, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(s_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scroll_dir(s_list, LV_DIR_VER);
    listen_refresh();

    lv_obj_t *live = card(right);
    muted(live, T(T_LIVE));

    /* The newest parcel, drawn. 256 runs is the preview's worth -- the whole
     * thing is in the detail view, and copying 64 KB every refresh to draw a
     * thumbnail would be paying for a picture nobody is reading yet. */
    EXT_RAM_BSS_ATTR static int32_t preview[256];
    const size_t pn = board_subghz_last_pulses(preview, sizeof(preview) / sizeof(preview[0]));
    if (pn >= 2) pulse_trace(live, preview, pn, 44, 0x4c8dff);

    lv_obj_t *row = lv_obj_create(live);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(row, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(row, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_column(row, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scrollable(row, false);
    muted(row, "RSSI");
    s_rssi_bar = lv_bar_create(row);
    lv_obj_set_flex_grow(s_rssi_bar, 1);
    lv_obj_set_height(s_rssi_bar, 8);
    lv_bar_set_range(s_rssi_bar, -110, -30);
    lv_bar_set_value(s_rssi_bar, -110, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(s_rssi_bar, lv_color_hex(0x0b0e12), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_rssi_bar, lv_color_hex(0x3fb950), LV_PART_INDICATOR);
    s_rssi_lbl = muted(row, "—");

    lv_obj_t *status = card(right);
    s_status_lbl = lv_label_create(status);
    lv_label_set_text(s_status_lbl,
                      board_subghz_running() ? T(T_LISTENING) : T(T_NO_RADIO));
    lv_label_set_long_mode(s_status_lbl, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(s_status_lbl, LV_PCT(100));
    lv_obj_set_style_text_font(s_status_lbl, &aether_font_16, LV_PART_MAIN);
}

/* --- RECORD --------------------------------------------------------------- */

static void record_save(lv_event_t *e)
{
    (void)e;
    const size_t n = board_subghz_record_len();
    if (n == 0) return;

    int32_t *buf = malloc(PULSES_MAX * sizeof(int32_t));
    if (!buf) return;
    const size_t got = board_subghz_record_take(buf, PULSES_MAX);

    board_subghz_signal_t sig;
    memset(&sig, 0, sizeof(sig));
    sig.frequency = s_freq_hz;
    sig.preset = (uint8_t)s_preset;
    sig.pulses = (uint32_t)got;

    char name[40];
    snprintf(name, sizeof(name), "RAW-%lu", (unsigned long)(lv_tick_get() / 1000u));
    if (store_save(name, &sig, buf, got)) os_haptic_click();
    free(buf);
    set_mode(MODE_SAVED);
}

static void record_toggle(lv_event_t *e)
{
    (void)e;
    if (s_recording) {
        board_subghz_record_stop();
        s_recording = false;
    } else {
        if (!board_subghz_record_start()) return;
        s_recording = true;
        s_rec_started_ms = lv_tick_get();
    }
    os_haptic_click();
    /* Recording is the only part of this segment that earns the screen. */
    wake_sync();
    if (s_rec_btn_lbl) lv_label_set_text(s_rec_btn_lbl, T(s_recording ? T_REC_STOP : T_REC_START));
}

static void build_record(lv_obj_t *left, lv_obj_t *right)
{
    lv_obj_t *trace = card(left);
    lv_obj_set_flex_grow(trace, 1);
    lv_obj_set_height(trace, LV_SIZE_CONTENT);
    muted(trace, T(T_RAW_SIGNAL));

    EXT_RAM_BSS_ATTR static int32_t rec_preview[256];
    const size_t rn = board_subghz_record_len()
                          ? board_subghz_record_take(rec_preview, 256)
                          : 0;
    if (rn >= 2) pulse_trace(trace, rec_preview, rn, 64, 0x3fb950);

    s_rec_pulses = lv_label_create(trace);
    lv_label_set_text(s_rec_pulses, "0");
    lv_obj_set_style_text_font(s_rec_pulses, &aether_font_20, LV_PART_MAIN);
    muted(trace, T(T_RAW_HINT));

    lv_obj_t *pad = card(right);
    s_rec_time = lv_label_create(pad);
    lv_label_set_text(s_rec_time, "00:00");
    lv_obj_set_style_text_font(s_rec_time, &aether_display_28, LV_PART_MAIN);
    lv_obj_set_style_text_align(s_rec_time, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_set_width(s_rec_time, LV_PCT(100));

    lv_obj_t *row = lv_obj_create(right);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(row, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(row, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_column(row, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_scrollable(row, false);
    lv_obj_t *b = action(row, T(s_recording ? T_REC_STOP : T_REC_START), record_toggle,
                         s_recording ? 0xf85149 : 0x21262d);
    s_rec_btn_lbl = lv_obj_get_child(b, 0);
    action(row, T(T_SAVE), record_save, 0x1f6feb);
}

/* --- SAVED ---------------------------------------------------------------- */

static void saved_detail(void);

static void saved_clicked(lv_event_t *e)
{
    s_saved_sel = (int)(intptr_t)lv_event_get_user_data(e);
    saved_detail();
}

static void saved_delete(lv_event_t *e)
{
    const int idx = (int)(intptr_t)lv_event_get_user_data(e);
    if (idx < 0 || idx >= s_saved_count) return;
    store_delete(s_saved_names[idx]);
    os_haptic_click();
    s_saved_sel = -1;
    build_body();
}

static void saved_detail(void)
{
    if (!s_detail_pane) return;
    lv_obj_clean(s_detail_pane);

    if (s_saved_sel < 0 || s_saved_sel >= s_saved_count) {
        os_empty(s_detail_pane, T(T_PICK), T(T_PICK_HINT));
        return;
    }

    free(s_focus_pulses);
    s_focus_pulses = malloc(PULSES_MAX * sizeof(int32_t));
    s_focus_pulse_count = 0;
    if (s_focus_pulses) {
        store_load(s_saved_names[s_saved_sel], &s_focus, s_focus_pulses, PULSES_MAX,
                   &s_focus_pulse_count);
    }

    lv_obj_t *c = card(s_detail_pane);
    lv_obj_t *nm = lv_label_create(c);
    lv_label_set_text(nm, s_saved_names[s_saved_sel]);
    lv_obj_set_style_text_font(nm, &aether_font_20, LV_PART_MAIN);
    lv_label_set_long_mode(nm, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(nm, LV_PCT(100));

    char sub[96];
    snprintf(sub, sizeof(sub), "%s · %lu.%02lu MHz · %s",
             s_focus.protocol[0] ? s_focus.protocol : T(T_RAW),
             (unsigned long)(s_focus.frequency / 1000000u),
             (unsigned long)((s_focus.frequency % 1000000u) / 10000u),
             PRESETS[s_focus.preset % PRESET_COUNT]);
    muted(c, sub);
    char n[48];
    snprintf(n, sizeof(n), T(T_PULSES_N), (unsigned)s_focus_pulse_count);
    muted(c, n);
    if (s_focus_pulse_count >= 2) {
        pulse_trace(c, s_focus_pulses, s_focus_pulse_count, 44, 0x4c8dff);
    }

    /* The same answer a live rolling code gets: a file does not make one
     * re-sendable, and finding that out by pressing Send is the worst way. */
    if (s_focus.rolling) {
        lv_obj_t *roll = card(s_detail_pane);
        lv_obj_set_style_bg_color(roll, lv_color_hex(0x2a1e14), LV_PART_MAIN);
        lv_obj_t *rt = lv_label_create(roll);
        lv_label_set_text(rt, T(T_ROLLING));
        lv_obj_set_style_text_color(rt, lv_color_hex(0xf0b429), LV_PART_MAIN);
        lv_obj_set_style_text_font(rt, &aether_font_16, LV_PART_MAIN);
    }

    lv_obj_t *row = lv_obj_create(s_detail_pane);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(row, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(row, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_column(row, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_scrollable(row, false);
    /* Same rule as the live detail: a rolling code keeps Send reachable but
     * stops it looking like the thing to do. */
    action(row, T(T_SEND), tx_ask, s_focus.rolling ? 0x21262d : 0x1f6feb);
    action(row, T(T_DELETE), saved_delete, 0x21262d);
    lv_obj_add_event_cb(lv_obj_get_child(row, 1), saved_delete, LV_EVENT_CLICKED,
                        (void *)(intptr_t)s_saved_sel);
    action(s_detail_pane,T(T_GROUP),saved_group,0x21262d);
    if (!s_focus.protocol[0] || !strcmp(s_focus.protocol,"RAW"))
        action(s_detail_pane,T(T_RAW_LAB),saved_raw,0x1f6feb);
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
            lv_obj_t *front = os_swipe_row_create(list, saved_delete, saved_clicked,
                                                  (void *)(intptr_t)i);
            lv_obj_set_style_bg_color(front, lv_color_hex(0x161b22), LV_PART_MAIN);
            lv_obj_set_style_pad_all(front, 12, LV_PART_MAIN);
            lv_obj_set_flex_flow(front, LV_FLEX_FLOW_ROW);
            lv_obj_set_flex_align(front, LV_FLEX_ALIGN_SPACE_BETWEEN,
                                  LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

            lv_obj_t *nm = lv_label_create(front);
            lv_label_set_text(nm, s_saved_names[i]);
            lv_label_set_long_mode(nm, LV_LABEL_LONG_MODE_DOTS);
            lv_obj_set_flex_grow(nm, 1);
            lv_obj_set_style_text_font(nm, &aether_font_16, LV_PART_MAIN);
            muted(front, s_saved_meta[i]);
        }
    }

    s_detail_pane = lv_obj_create(right);
    lv_obj_set_width(s_detail_pane, LV_PCT(100));
    lv_obj_set_flex_grow(s_detail_pane, 1);
    lv_obj_set_style_bg_opa(s_detail_pane, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_detail_pane, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_detail_pane, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_row(s_detail_pane, 10, LV_PART_MAIN);
    lv_obj_set_flex_flow(s_detail_pane, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scroll_dir(s_detail_pane, LV_DIR_VER);
    saved_detail();
}

/* --- the frequency sheet -------------------------------------------------- */

static void freq_chip_paint(void)
{
    if (!s_freq_chip) return;
    char t[80];
    /* The antenna path is shown because it is a real thing that moved, and
     * because a person tuning 868 with a 434 filter in circuit deserves to see
     * why they are hearing nothing. */
    const uint32_t hz = s_freq_hz;
    const char *ant = hz < 390000000u ? "315" : (hz < 700000000u ? "434" : "868");
    char mhz[16];
    freq_label(hz, mhz, sizeof(mhz));
    snprintf(t, sizeof(t), "%s MHz · %s · %s %s", mhz, PRESETS[s_preset], T(T_ANT), ant);
    lv_label_set_text(lv_obj_get_child(s_freq_chip, 0), t);
}

static void restart_radio(void)
{
    board_subghz_stop();
    if (board_subghz_available()) {
        /* A new band is a new noise floor: what was heard on the old one says
         * nothing about this one. */
        s_rssi_floor = 0.0f;
        s_rssi_peak = -127.0f;
        s_rssi_swing_db = 0.0f;
        board_subghz_start(s_freq_hz, (uint8_t)s_preset);
    }
    board_subghz_clear();
    s_signal_count = 0;
    listen_refresh();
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
        lv_obj_set_style_bg_color(
            b, lv_color_hex(i == s_freq_idx ? 0x1f6feb : 0x21262d), LV_PART_MAIN);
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

    /* Why three of those chips are amber. */
    lv_obj_t *note = lv_label_create(m);
    lv_label_set_text(note, T(T_LOW_BAND_NOTE));
    lv_label_set_long_mode(note, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(note, LV_PCT(100));
    lv_obj_set_style_text_font(note, &aether_font_16, LV_PART_MAIN);
    lv_obj_set_style_text_color(note, lv_color_hex(0x8b949e), LV_PART_MAIN);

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
        lv_obj_set_style_bg_color(
            b, lv_color_hex(i == s_preset ? 0x1f6feb : 0x21262d), LV_PART_MAIN);
        lv_obj_add_event_cb(b, preset_pick, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_t *l = lv_label_create(b);
        lv_label_set_text(l, PRESETS[i]);
        lv_obj_set_style_text_font(l, &aether_font_16, LV_PART_MAIN);
        lv_obj_center(l);
    }
}

/* --- the shell ------------------------------------------------------------ */

static void seg_paint(void)
{
    for (int i = 0; i < MODE_COUNT; i++) {
        if (!s_seg[i]) continue;
        lv_obj_set_style_bg_color(
            s_seg[i], lv_color_hex((int)s_mode == i ? 0x1f6feb : 0x21262d), LV_PART_MAIN);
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
 * A sweep finishes several times a second, and the first version rebuilt the
 * whole list on each one. Rebuilding destroys the objects the finger is
 * holding, so the list could not be scrolled at all -- reported as "el scroll
 * de analizar no funciona", and it was exactly that. Only a change in WHICH
 * frequencies are listed, or their order, justifies new objects; a stronger
 * reading on a row already shown is three label writes.
 *
 * (The listen list gets away with rebuilding because its content changes when
 * a remote is pressed, not on a timer.) */
#define AN_ROWS_MAX 8
static uint32_t s_an_row_hz[AN_ROWS_MAX];
static lv_obj_t *s_an_row_dbm[AN_ROWS_MAX], *s_an_row_bar[AN_ROWS_MAX],
    *s_an_row_meta[AN_ROWS_MAX];
static uint8_t s_an_rows;

static void analyse_pick(lv_event_t *e)
{
    const uint32_t hz = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    if (hz == 0) return;

    /* ANY channel the sweep found, listed by the picker or not. The first
     * version only accepted one the picker knew and returned silently
     * otherwise -- so tapping a result did nothing at all, which is the worst
     * possible answer. */
    os_haptic_click();
    board_subghz_analyse_stop();
    freq_set(hz);
    s_rssi_floor = 0.0f;
    s_rssi_peak = -127.0f;
    s_rssi_swing_db = 0.0f;
    board_subghz_start(s_freq_hz, (uint8_t)s_preset);
    freq_chip_paint();
    set_mode(MODE_LISTEN);
}

/* The colour a reading earns. Three tiers, because two lie. */
static uint32_t peak_tier(float dbm)
{
    return dbm > -60.0f ? 0x3fb950 : dbm > -80.0f ? 0xd29922 : 0x6e7681;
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
    lv_obj_set_flex_align(top, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scrollable(top, false);
    /* Not clickable: an inner container swallows the tap otherwise, which is
     * the bug the listen list already paid for once. */
    lv_obj_set_clickable(top, false);

    char hz[24];
    snprintf(hz, sizeof(hz), "%lu.%02lu MHz",
             (unsigned long)(p->frequency / 1000000u),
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
    if (keep) s_an_row_dbm[idx] = r;

    lv_obj_t *bar = lv_bar_create(c);
    lv_obj_set_width(bar, LV_PCT(100));
    lv_obj_set_height(bar, 6);
    lv_bar_set_range(bar, -110, -30);
    lv_bar_set_value(bar, (int32_t)p->peak_dbm, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(bar, lv_color_hex(0x21262d), LV_PART_MAIN);
    lv_obj_set_style_bg_color(bar, lv_color_hex(tier), LV_PART_INDICATOR);
    if (keep) s_an_row_bar[idx] = bar;

    char meta[64], ago[24], times[16];
    ago_text(p->age_ms, ago, sizeof(ago));
    snprintf(times, sizeof(times), T(T_REPEATS), (unsigned)p->hits);
    snprintf(meta, sizeof(meta), "%s · %s", ago, times);
    lv_obj_t *m = muted(c, meta);
    lv_obj_set_width(m, LV_PCT(100));
    if (keep) s_an_row_meta[idx] = m;
}

static void analyse_refresh(void)
{
    if (!s_an_list) return;

    board_subghz_peak_t peaks[AN_ROWS_MAX];
    const uint8_t n = board_subghz_analyse_peaks(peaks, AN_ROWS_MAX);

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
                lv_obj_set_style_bg_color(s_an_row_bar[i], lv_color_hex(tier),
                                          LV_PART_INDICATOR);
            }
            if (s_an_row_meta[i]) {
                char meta[64], ago[24], times[16];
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
    if (scroll > 0) lv_obj_scroll_to_y(s_an_list, scroll, LV_ANIM_OFF);

    if (s_an_count) {
        char c[32];
        snprintf(c, sizeof(c), T(T_FOUND_N), (unsigned)n);
        lv_label_set_text(s_an_count, c);
    }
}

static void analyse_stop_clicked(lv_event_t *e)
{
    (void)e;
    os_haptic_click();
    board_subghz_analyse_stop();
    board_subghz_start(s_freq_hz, (uint8_t)s_preset);
    set_mode(MODE_LISTEN);
}

static void build_analyse(lv_obj_t *left, lv_obj_t *right)
{
    s_an_count = muted(left, "");
    s_an_list = lv_obj_create(left);
    lv_obj_set_width(s_an_list, LV_PCT(100));
    lv_obj_set_flex_grow(s_an_list, 1);
    lv_obj_set_style_bg_opa(s_an_list, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_an_list, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_an_list, 0, LV_PART_MAIN);
    os_corner_list_end(s_an_list, 0);
    lv_obj_set_style_pad_row(s_an_list, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(s_an_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scroll_dir(s_an_list, LV_DIR_VER);

    lv_obj_t *live = card(right);
    muted(live, T(T_SWEEPING));
    s_an_freq = lv_label_create(live);
    lv_label_set_text(s_an_freq, "—");
    lv_obj_set_style_text_font(s_an_freq, &aether_display_28, LV_PART_MAIN);

    lv_obj_t *row = lv_obj_create(live);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(row, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(row, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_column(row, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scrollable(row, false);

    s_an_bar = lv_bar_create(row);
    lv_obj_set_flex_grow(s_an_bar, 1);
    lv_obj_set_height(s_an_bar, 8);
    lv_bar_set_range(s_an_bar, -110, -30);
    lv_bar_set_value(s_an_bar, -110, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(s_an_bar, lv_color_hex(0x21262d), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_an_bar, lv_color_hex(0x3fb950), LV_PART_INDICATOR);
    s_an_rssi = lv_label_create(row);
    lv_label_set_text(s_an_rssi, "—");
    lv_obj_set_style_text_font(s_an_rssi, &aether_font_16, LV_PART_MAIN);

    s_an_pos = muted(live, "");

    lv_obj_t *hint = card(right);
    lv_obj_t *hl = lv_label_create(hint);
    lv_label_set_text(hl, T(T_ANALYSE_HINT));
    lv_label_set_long_mode(hl, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(hl, LV_PCT(100));
    lv_obj_set_style_text_font(hl, &aether_font_16, LV_PART_MAIN);

    lv_obj_t *actions = lv_obj_create(right);
    lv_obj_set_width(actions, LV_PCT(100));
    lv_obj_set_height(actions, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(actions, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(actions, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(actions, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_column(actions, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(actions, LV_FLEX_FLOW_ROW);
    lv_obj_set_scrollable(actions, false);
    action(actions, T(T_REC_STOP), analyse_stop_clicked, 0x21262d);

    board_subghz_analyse_start();
    s_an_rows = 0;
    for (uint8_t i = 0; i < AN_ROWS_MAX; i++) {
        s_an_row_dbm[i] = s_an_row_bar[i] = s_an_row_meta[i] = NULL;
    }
    analyse_refresh();
}

static void build_body(void)
{
    if (!s_body) return;
    lv_obj_clean(s_body);
    s_list = s_detail_pane = NULL;
    s_rssi_bar = s_rssi_lbl = s_status_lbl = s_count_lbl = NULL;
    s_rec_btn_lbl = s_rec_time = s_rec_pulses = NULL;

    const bool w = wide();
    lv_obj_set_flex_flow(s_body, w ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN);

    lv_obj_t *left = lv_obj_create(s_body);
    lv_obj_set_size(left,w?0:LV_PCT(100),w?LV_PCT(100):0);
    lv_obj_set_flex_grow(left,w?3:(s_mode==MODE_SAVED?2:1));
    lv_obj_set_style_bg_opa(left, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(left, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(left, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_row(left, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(left, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scrollable(left, false);

    lv_obj_t *right = lv_obj_create(s_body);
    lv_obj_set_size(right,w?0:LV_PCT(100),w?LV_PCT(100):(s_mode==MODE_SAVED?0:LV_SIZE_CONTENT));
    lv_obj_set_flex_grow(right,w?2:(s_mode==MODE_SAVED?3:0));
    lv_obj_set_style_bg_opa(right, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(right, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(right, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_row(right, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(right, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scrollable(right, false);

    switch (s_mode) {
    case MODE_LISTEN: build_listen(left, right); break;
    case MODE_RECORD: build_record(left, right); break;
    case MODE_SAVED:  build_saved(left, right);  break;
    case MODE_ANALYSE: build_analyse(left, right); break;
    }
    wake_sync();
}

static void seg_clicked(lv_event_t *e)
{
    const subghz_mode_t m = (subghz_mode_t)(intptr_t)lv_event_get_user_data(e);
    if (m == s_mode) return;
    /* Leaving Record with the recorder running would keep filling a buffer
     * nobody is watching. */
    if (s_mode == MODE_RECORD && s_recording) {
        board_subghz_record_stop();
        s_recording = false;
    }
    /* The analyser owns the radio while it runs; leaving hands it back to
     * whatever the next segment wants. */
    if (s_mode == MODE_ANALYSE) {
        board_subghz_analyse_stop();
        board_subghz_start(s_freq_hz, (uint8_t)s_preset);
    }
    if ((m==MODE_LISTEN || m==MODE_RECORD) && !board_subghz_running())
        board_subghz_start(s_freq_hz,(uint8_t)s_preset);
    set_mode(m);
}

/* The tick's copy of the signal list. Sixteen records of ~620 bytes -- the
 * decoded text and the serialised .sub travel with each -- were a 10,104-byte
 * frame on the 16 KB LVGL task, five times a second (-Wframe-larger-than=4096,
 * 2026-09-30). Only the LVGL task runs tick(), so one static copy is enough. */
EXT_RAM_BSS_ATTR static board_subghz_signal_t s_fresh[16];

static void tick(lv_timer_t *t)
{
    (void)t;
    wake_sync();
    if (s_workbench_active) return;
    if (s_relayout_pending) {
        s_relayout_pending=false; s_was_wide=wide();
        header_layout(); build_body();
    }

    if (s_mode == MODE_LISTEN) {
        board_subghz_signal_t *fresh = s_fresh;
        const uint8_t n = board_subghz_signals(fresh, 16);
        /* Redraw only when the list actually changed: a rebuild every 200 ms
         * would fight the finger scrolling it. */
        bool changed = (n != s_signal_count);
        for (uint8_t i = 0; !changed && i < n; i++) {
            changed = fresh[i].hash != s_signals[i].hash ||
                      fresh[i].count != s_signals[i].count;
        }
        memcpy(s_signals, fresh, sizeof(fresh[0]) * n);
        s_signal_count = n;
        if (changed) listen_refresh();

        if (s_rssi_bar) {
            const float rssi = board_subghz_rssi();
            /* A floor that only falls and a peak that only rises: the gap
             * between them is what "somebody transmitted" looks like. */
            if (rssi > -127.0f) {
                if (rssi < s_rssi_floor) s_rssi_floor = rssi;
                if (rssi > s_rssi_peak) s_rssi_peak = rssi;
                const float swing = s_rssi_peak - s_rssi_floor;
                if (swing > s_rssi_swing_db) {
                    s_rssi_swing_db = swing;
                    if (s_signal_count == 0) listen_refresh();
                }
            }
            lv_bar_set_value(s_rssi_bar, (int32_t)rssi, LV_ANIM_OFF);
            char r[24];
            snprintf(r, sizeof(r), "%d dBm", (int)rssi);
            lv_label_set_text(s_rssi_lbl, r);
        }
    } else if (s_mode == MODE_ANALYSE) {
        uint32_t hz = 0, passes = 0;
        float rssi = -127.0f;
        uint16_t idx = 0, total = 0;
        board_subghz_analyse_state(&hz, &rssi, &idx, &total, &passes);

        if (s_an_freq && hz) {
            char f[24];
            snprintf(f, sizeof(f), "%lu.%02lu MHz",
                     (unsigned long)(hz / 1000000u),
                     (unsigned long)((hz % 1000000u) / 10000u));
            lv_label_set_text(s_an_freq, f);
        }
        if (s_an_bar) lv_bar_set_value(s_an_bar, (int32_t)rssi, LV_ANIM_OFF);
        if (s_an_rssi) {
            char r[16];
            snprintf(r, sizeof(r), "%d dBm", (int)rssi);
            lv_label_set_text(s_an_rssi, r);
        }
        if (s_an_pos) {
            char pos[48];
            snprintf(pos, sizeof(pos), T(T_SWEEP_POS), (unsigned)idx, (unsigned)total,
                     (unsigned long)passes);
            lv_label_set_text(s_an_pos, pos);
        }
        /* The list only redraws when a pass completed: rebuilding it every
         * 200 ms would fight the finger scrolling it. */
        static uint32_t last_pass;
        if (passes != last_pass) {
            last_pass = passes;
            analyse_refresh();
        }
    } else if (s_mode == MODE_RECORD && s_recording) {
        if (s_rec_pulses) {
            char n[32];
            snprintf(n, sizeof(n), T(T_PULSES_N), (unsigned)board_subghz_record_len());
            lv_label_set_text(s_rec_pulses, n);
        }
        if (s_rec_time) {
            const uint32_t s = (lv_tick_get() - s_rec_started_ms) / 1000u;
            char t2[16];
            snprintf(t2, sizeof(t2), "%02lu:%02lu", (unsigned long)(s / 60u),
                     (unsigned long)(s % 60u));
            lv_label_set_text(s_rec_time, t2);
        }
    }
}

/* Resize handlers only request a later rebuild. Creating widgets while LVGL
 * is resolving a flex layout can keep the layout from ever settling. */
static void on_resize(lv_event_t *e)
{
    (void)e;
    if(s_root && wide()!=s_was_wide) s_relayout_pending=true;
}

static void header_layout(void)
{
    const bool w=wide();
    lv_obj_set_flex_flow(s_bar,w?LV_FLEX_FLOW_ROW:LV_FLEX_FLOW_COLUMN);
    lv_obj_set_width(s_segments,w?LV_PCT(55):LV_PCT(100));
    lv_obj_set_size(s_tuning_row,w?0:LV_PCT(100),OS_CHIP_H);
    lv_obj_set_flex_grow(s_tuning_row,w?1:0);
    /* Only a row distributes horizontal space. A growing frequency button
     * inside a content-sized column collapsed to zero height in portrait. */
    lv_obj_set_width(s_freq_chip,0);
    lv_obj_set_flex_grow(s_freq_chip,1);
}

static lv_obj_t *seg_button(lv_obj_t *bar, const char *text, int idx)
{
    lv_obj_t *b = lv_button_create(bar);
    lv_obj_set_width(b, 0);
    lv_obj_set_flex_grow(b, 1);
    lv_obj_set_style_pad_hor(b, 4, LV_PART_MAIN);
    lv_obj_set_height(b, OS_CHIP_H);
    lv_obj_set_ext_click_area(b, OS_CHIP_EXT);
    lv_obj_set_style_radius(b, 8, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(b, seg_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)idx);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, &aether_font_16, LV_PART_MAIN);
    lv_obj_center(l);
    return b;
}

static void on_create(lv_obj_t *root)
{
    s_root = root;
    s_was_wide = wide(); s_relayout_pending=false;
    s_signal_count = 0;
    s_drawn_count = 0;
    s_recording = false;
    s_workbench_active = false;
    const subghz_workbench_port_t workbench={.load=store_load,.save=workbench_save,
        .send=workbench_send,.pause=workbench_pause};
    subghz_workbench_init(&workbench);
    /* BEFORE the segment bar is built, because that bar paints from it. The
     * app always opens on Escuchar; a static that survived the last close was
     * what made it open showing Guardados. */
    s_mode = MODE_LISTEN;
    s_saved_sel = -1;

    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 10, LV_PART_MAIN);
    lv_obj_set_scrollable(root, false);
    lv_obj_add_event_cb(root, on_resize, LV_EVENT_SIZE_CHANGED, NULL);

    /* The header: the three segments and the frequency, in one row when there
     * is width for it. */
    lv_obj_t *bar = lv_obj_create(root); s_bar=bar;
    lv_obj_set_width(bar, LV_PCT(100));
    lv_obj_set_height(bar, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(bar, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(bar, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(bar, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_column(bar, OS_CHIP_GAP, LV_PART_MAIN);
    lv_obj_set_style_pad_row(bar, OS_CHIP_GAP, LV_PART_MAIN);
    lv_obj_set_flex_flow(bar, wide() ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scrollable(bar, false);

    lv_obj_t *segs = lv_obj_create(bar); s_segments=segs;
    lv_obj_set_width(segs, wide() ? LV_PCT(55) : LV_PCT(100));
    lv_obj_set_height(segs, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(segs, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(segs, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(segs, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_column(segs, OS_CHIP_GAP, LV_PART_MAIN);
    lv_obj_set_flex_flow(segs, LV_FLEX_FLOW_ROW);
    lv_obj_set_scrollable(segs, false);
    s_seg[0] = seg_button(segs, T(T_LISTEN), MODE_LISTEN);
    s_seg[1] = seg_button(segs, T(T_RECORD), MODE_RECORD);
    s_seg[2] = seg_button(segs, T(T_SAVED), MODE_SAVED);
    s_seg[3] = seg_button(segs, T(T_ANALYSE), MODE_ANALYSE);
    seg_paint();

    s_tuning_row=lv_obj_create(bar);
    lv_obj_set_style_bg_opa(s_tuning_row,LV_OPA_TRANSP,LV_PART_MAIN);
    lv_obj_set_style_border_width(s_tuning_row,0,LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_tuning_row,0,LV_PART_MAIN);
    lv_obj_set_style_pad_column(s_tuning_row,OS_CHIP_GAP,LV_PART_MAIN);
    lv_obj_set_flex_flow(s_tuning_row,LV_FLEX_FLOW_ROW);
    lv_obj_set_scrollable(s_tuning_row,false);
    lv_obj_set_clickable(s_tuning_row,false);
    s_freq_chip = lv_button_create(s_tuning_row);
    lv_obj_set_flex_grow(s_freq_chip, 1);
    lv_obj_set_height(s_freq_chip, OS_CHIP_H);
    lv_obj_set_style_pad_ver(s_freq_chip, 4, LV_PART_MAIN);
    lv_obj_set_ext_click_area(s_freq_chip, OS_CHIP_EXT);
    lv_obj_set_style_radius(s_freq_chip, 8, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(s_freq_chip, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_freq_chip, lv_color_hex(0x161b22), LV_PART_MAIN);
    lv_obj_add_event_cb(s_freq_chip, freq_sheet, LV_EVENT_CLICKED, NULL);
    lv_obj_t *fl = lv_label_create(s_freq_chip);
    lv_obj_set_width(fl, LV_PCT(100));
    lv_label_set_long_mode(fl, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_font(fl, &aether_font_16, LV_PART_MAIN);
    lv_obj_center(fl);
    freq_chip_paint();
    lv_obj_t *library_button=lv_button_create(s_tuning_row);
    lv_obj_set_size(library_button,LV_SIZE_CONTENT,OS_CHIP_H);
    lv_obj_set_ext_click_area(library_button,OS_CHIP_EXT);
    lv_obj_set_style_shadow_width(library_button,0,LV_PART_MAIN);
    lv_obj_set_style_bg_color(library_button,lv_color_hex(0x161b22),LV_PART_MAIN);
    lv_obj_add_event_cb(library_button,library_open,LV_EVENT_CLICKED,NULL);
    lv_obj_t *library_label=lv_label_create(library_button);
    lv_label_set_text(library_label,T(T_LIBRARY));
    lv_obj_set_style_text_font(library_label,&aether_font_20,LV_PART_MAIN);
    lv_obj_center(library_label);
    header_layout();

    s_body = lv_obj_create(root);
    lv_obj_set_size(s_body,LV_PCT(100),0);
    lv_obj_set_flex_grow(s_body, 1);
    lv_obj_set_style_bg_opa(s_body, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_body, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_body, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_row(s_body, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_column(s_body, 12, LV_PART_MAIN);
    lv_obj_set_scrollable(s_body, false);

    s_rssi_floor = 0.0f;
    s_rssi_peak = -127.0f;
    s_rssi_swing_db = 0.0f;
    board_subghz_start(s_freq_hz, (uint8_t)s_preset);
    set_mode(MODE_LISTEN);

    /* 200 ms: faster than a person notices, and slower than the worker, which
     * does the actual listening on its own task. */
    if (!s_tick) s_tick = lv_timer_create(tick, 200, NULL);
}

static void on_resume(void)
{
    if (s_workbench_active) {
        s_workbench_active=false;
        if (s_mode==MODE_ANALYSE) board_subghz_analyse_start();
        else if (s_mode==MODE_LISTEN || s_mode==MODE_RECORD) board_subghz_start(s_freq_hz,(uint8_t)s_preset);
        wake_sync();
    }
    /* A detail view may have saved or deleted something. */
    if(s_relayout_pending) {
        s_relayout_pending=false; s_was_wide=wide(); header_layout(); build_body();
    } else if (s_mode == MODE_SAVED) build_body();
}

static void on_destroy(void)
{
    subghz_workbench_cleanup();
    if (s_tick) { lv_timer_delete(s_tick); s_tick = NULL; }
    board_subghz_record_stop();
    board_subghz_analyse_stop();
    board_subghz_stop();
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
    s_rec_btn_lbl = s_rec_time = s_rec_pulses = NULL;
}

static const char *subghz_name(void) { return T(T_NAME); }

static const os_app_t SUBGHZ_APP = {
    .id         = "subghz",
    .name       = subghz_name,
    .icon       = AETHER_SYM_SUBGHZ,
    .color      = 0x8957e5,
    /* The CC1101 rides the keyboard expansion, so no accessory means no app --
     * hidden from Home, not dimmed, exactly like NFC. */
    .needs_keyboard = true,
    .on_create  = on_create,
    .on_resume  = on_resume,
    .on_destroy = on_destroy,
};

void app_subghz_register(void) { os_app_register(&SUBGHZ_APP); }
