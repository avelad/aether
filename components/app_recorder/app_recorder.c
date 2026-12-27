/*
 * Recorder — captures the ES8311 microphone to 16-bit WAV on the microSD and
 * plays the takes back through the speaker.
 *
 * Capture and playback each run in their own FreeRTOS task and never touch
 * LVGL; the UI polls shared state from a timer. The codec's I2S channel is
 * shared, so recording and playback are mutually exclusive (the UI enforces it).
 * Runtime-gated on board_info()->has_mic.
 */
#include "os_empty.h"
#include "os_palette.h"
#include "os_storage.h"
#include "aether_font.h"
#include "app_recorder.h"

#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "aether_icons.h"
#include "board.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "os_core.h"
#include "os_power.h"
#include "os_i18n.h"
#include "os_label.h"
#include "os_swipe.h"
#include "os_ui.h"
#include "esp_attr.h"

#define REC_DIR      "/sdcard/recordings"
#define MAX_ITEMS    64
#define NAME_LEN     64
#define PATHBUF      256
#define CHUNK        4096
#define SAMPLE_RATE  16000u          /* voice: plenty, and keeps files small */
#define CHANNELS     2               /* the codec channel is stereo */
#define WAVE_SAMPLES 96              /* enough history for the wide panel */

#include "app_recorder_i18n_R.inc"

static const char *T(int id)
{
    const char *s = R_STR[os_i18n_lang()][id];
    return s ? s : R_STR[OS_LANG_EN][id];
}
static const char *recorder_name(void)
{
    return T(R_NAME);
}

/* --- library --- */

EXT_RAM_BSS_ATTR static char s_items[MAX_ITEMS][NAME_LEN];
static long s_sizes[MAX_ITEMS];
static int s_count;

static void scan_recordings(void)
{
    s_count = 0;
    DIR *d = opendir(REC_DIR);
    if (!d) {
        return;
    }
    struct dirent *e;
    while ((e = readdir(d)) != NULL && s_count < MAX_ITEMS) {
        if (e->d_name[0] == '.') {
            continue;
        }
        const char *dot = strrchr(e->d_name, '.');
        if (!dot || strcasecmp(dot, ".wav") != 0) {
            continue;
        }
        char full[PATHBUF + NAME_LEN];
        snprintf(full, sizeof(full), "%s/%s", REC_DIR, e->d_name);
        struct stat st;
        if (stat(full, &st) != 0) {
            continue;
        }
        strlcpy(s_items[s_count], e->d_name, NAME_LEN);
        s_sizes[s_count] = (long)st.st_size;
        s_count++;
    }
    closedir(d);
}

/* Seconds of 16-bit audio in a file, from its byte size. */
static uint32_t secs_of(long bytes)
{
    long data = bytes > 44 ? bytes - 44 : 0;
    return (uint32_t)(data / (long)(SAMPLE_RATE * CHANNELS * 2));
}

/* --- WAV header --- */

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = v;
    p[1] = v >> 8;
    p[2] = v >> 16;
    p[3] = v >> 24;
}
static void put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void wav_header(uint8_t *h, uint32_t data_len)
{
    memcpy(h, "RIFF", 4);
    put32(h + 4, 36 + data_len);
    memcpy(h + 8, "WAVEfmt ", 8);
    put32(h + 16, 16);                                   /* fmt chunk size */
    put16(h + 20, 1);                                    /* PCM */
    put16(h + 22, CHANNELS);
    put32(h + 24, SAMPLE_RATE);
    put32(h + 28, SAMPLE_RATE * CHANNELS * 2);           /* byte rate */
    put16(h + 32, CHANNELS * 2);                         /* block align */
    put16(h + 34, 16);                                   /* bits */
    memcpy(h + 36, "data", 4);
    put32(h + 40, data_len);
}

/* --- capture task --- */

static volatile bool s_recording;
static bool s_wake_held;   /* screen hold, only while recording */
static volatile bool s_rec_stop;
static volatile uint32_t s_rec_secs;
static TaskHandle_t s_rec_task;
static char s_rec_path[PATHBUF + NAME_LEN];
EXT_RAM_BSS_ATTR static uint8_t s_rec_buf[CHUNK];
static uint8_t s_rec_level; /* published by capture, read by LVGL */

/* A level envelope from the exact PCM block written to disk. Averaging both
 * channels keeps a stray peak from filling the display; no extra I2S read or
 * audio buffer is needed. This is an amplitude display, not a sample plot. */
static uint8_t pcm_level(const uint8_t *pcm, size_t bytes)
{
    size_t samples = bytes / sizeof(int16_t);
    if (!samples) {
        return 0;
    }
    uint32_t sum = 0;
    for (size_t i = 0; i < samples; i++) {
        int16_t sample;
        memcpy(&sample, pcm + i * sizeof(sample), sizeof(sample));
        int32_t magnitude = sample < 0 ? -(int32_t)sample : sample;
        sum += (uint32_t)magnitude;
    }
    uint32_t mean = sum / samples;
    if (mean < 80) {
        return 0;          /* quiet codec/room noise */
    }
    uint32_t level = (mean - 80) * 100 / 3500;
    return (uint8_t)(level > 100 ? 100 : level);
}

static void rec_task(void *arg)
{
    (void)arg;
    os_storage_ensure(REC_DIR);

    FILE *f = fopen(s_rec_path, "wb");
    if (!f) {
        s_recording = false;
        s_rec_task = NULL;
        vTaskDelete(NULL);
        return;
    }

    uint8_t hdr[44] = {0};
    wav_header(hdr, 0);
    fwrite(hdr, 1, sizeof(hdr), f);          /* placeholder, patched on stop */

    board_audio_rec_start(SAMPLE_RATE);
    uint32_t total = 0;
    const uint32_t bps = SAMPLE_RATE * CHANNELS * 2;

    while (!s_rec_stop) {
        size_t n = board_audio_rec_read(s_rec_buf, sizeof(s_rec_buf));
        if (n == 0) {
            __atomic_store_n(&s_rec_level, 0, __ATOMIC_RELAXED);
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }
        __atomic_store_n(&s_rec_level, pcm_level(s_rec_buf, n), __ATOMIC_RELAXED);
        fwrite(s_rec_buf, 1, n, f);
        total += (uint32_t)n;
        s_rec_secs = total / bps;
    }

    board_audio_rec_stop();
    wav_header(hdr, total);                  /* now we know the sizes */
    fseek(f, 0, SEEK_SET);
    fwrite(hdr, 1, sizeof(hdr), f);
    fclose(f);

    s_recording = false;
    __atomic_store_n(&s_rec_level, 0, __ATOMIC_RELAXED);
    s_rec_stop = false;
    /* Belt and braces: a take that ends by itself -- the card filling, the
     * task unwinding -- releases the same hold recording_stop() would have. */
    if (s_wake_held) {
        os_power_wake_unlock();
        s_wake_held = false;
    }
    s_rec_task = NULL;
    vTaskDelete(NULL);
}

static void recording_start(void)
{
    if (s_recording || !board_info()->sd_mounted) {
        return;
    }
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    char stamp[32];
    strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", &tm);
    snprintf(s_rec_path, sizeof(s_rec_path), "%s/REC_%s.wav", REC_DIR, stamp);

    s_rec_secs = 0;
    __atomic_store_n(&s_rec_level, 0, __ATOMIC_RELAXED);
    s_rec_stop = false;
    s_recording = true;
    /* ONLY WHILE IT RECORDS. Browsing the list of takes is ordinary screen
     * time and should time out like anything else; a recording in progress
     * must not, because the screen going dark is how somebody loses track of
     * whether it is still running, and the button that stops it with it. */
    if (!s_wake_held) {
        os_power_wake_lock();
        s_wake_held = true;
    }
    xTaskCreatePinnedToCore(rec_task, "rec", 4096, NULL, OS_AUDIO_TASK_PRIO, &s_rec_task, OS_AUDIO_TASK_CORE);
}

static void recording_stop(void)
{
    if (!s_recording) {
        return;
    }
    s_rec_stop = true;
    /* Released here rather than in the task: this is the moment the user
     * asked for it to end, and the countdown should start from that. */
    if (s_wake_held) {
        os_power_wake_unlock();
        s_wake_held = false;
    }
}

/* --- playback task --- */

static volatile bool s_playing;
static volatile bool s_play_stop;
static volatile int s_play_idx = -1;
static TaskHandle_t s_play_task;
static char s_play_path[PATHBUF + NAME_LEN];
EXT_RAM_BSS_ATTR static uint8_t s_play_buf[CHUNK];

static void play_task(void *arg)
{
    (void)arg;
    FILE *f = fopen(s_play_path, "rb");
    if (f) {
        fseek(f, 44, SEEK_SET);                 /* our own files: fixed header */
        board_audio_play_start(SAMPLE_RATE);
        while (!s_play_stop) {
            size_t n = fread(s_play_buf, 1, sizeof(s_play_buf), f);
            if (n == 0) {
                break;
            }
            board_audio_play_write(s_play_buf, n);
        }
        board_audio_play_stop();
        fclose(f);
    }
    s_playing = false;
    s_play_stop = false;
    s_play_idx = -1;
    s_play_task = NULL;
    vTaskDelete(NULL);
}

static void playback_stop(void)
{
    if (!s_playing) {
        return;
    }
    s_play_stop = true;
}

static void playback_start(int idx)
{
    if (s_recording || idx < 0 || idx >= s_count) {
        return;
    }
    if (s_playing) {
        return;                  /* one take at a time; play_cb queues */
    }
    snprintf(s_play_path, sizeof(s_play_path), "%s/%s", REC_DIR, s_items[idx]);
    s_play_idx = idx;
    s_play_stop = false;
    s_playing = true;
    xTaskCreatePinnedToCore(
        play_task, "recplay", 4096, NULL, OS_AUDIO_TASK_PRIO, &s_play_task, OS_AUDIO_TASK_CORE);
}

/* --- UI --- */

static lv_obj_t *s_root;
static lv_obj_t *s_reclbl;
static lv_obj_t *s_timer_lbl;
static lv_obj_t *s_recbtn;
static lv_obj_t *s_list;
static lv_obj_t *s_header;
static lv_obj_t *s_wave;
static lv_obj_t *s_action;
static lv_timer_t *s_ui_timer;
static uint8_t s_wave_history[WAVE_SAMPLES];

static void wave_draw(lv_event_t *e)
{
    lv_obj_t *obj = lv_event_get_target(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t area;
    lv_obj_get_coords(obj, &area);
    int32_t width = lv_area_get_width(&area) - 32;
    int32_t half = (lv_area_get_height(&area) - 20) / 2;
    if (width <= 0 || half <= 0) {
        return;
    }
    int bars = width / 9;
    if (bars > WAVE_SAMPLES) {
        bars = WAVE_SAMPLES;
    }
    int32_t x0 = area.x1 + (lv_area_get_width(&area) - bars * 9) / 2;
    int32_t cy = (area.y1 + area.y2) / 2;
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_opa = LV_OPA_COVER;
    d.bg_color = lv_color_hex(OS_C_BAD_FILL);
    d.radius = 3;
    for (int i = 0; i < bars; i++) {
        uint8_t level = s_wave_history[WAVE_SAMPLES - bars + i];
        int32_t h = 3 + (int32_t)level * (half - 3) / 100;
        lv_area_t bar = {x0 + i * 9, cy - h, x0 + i * 9 + 4, cy + h};
        lv_draw_rect(layer, &d, &bar);
    }
}

static void recorder_relayout(void)
{
    if (!s_root || !s_header || !s_wave || !s_action) {
        return;
    }
    bool wide = lv_obj_get_width(s_root) > lv_obj_get_height(s_root);
    lv_obj_set_flex_flow(s_header, wide ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN);
    int32_t header_h;
    if (wide) {
        if (s_recording) {
            header_h = 160;
        } else {
            header_h = 132;
        }
    } else {
        header_h = LV_SIZE_CONTENT;
    }
    lv_obj_set_height(s_header, header_h);
    lv_obj_set_width(s_timer_lbl, wide ? 140 : LV_SIZE_CONTENT);
    lv_obj_set_width(s_action, wide ? 124 : LV_SIZE_CONTENT);
    /* The column is 124 px in landscape and "Aufnehmen" is 133: held to the
     * column, scrolling the way the launcher's names do when it does not fit.
     * Sized by its text in portrait, where nothing constrains it. */
    lv_obj_set_width(s_reclbl, wide ? LV_PCT(100) : LV_SIZE_CONTENT);
    lv_obj_set_width(s_wave, wide ? LV_SIZE_CONTENT : LV_PCT(100));
    lv_obj_set_height(s_wave, wide ? 126 : 146);
    lv_obj_set_flex_grow(s_wave, wide ? 1 : 0);
}

static void recorder_resized(lv_event_t *e)
{
    (void)e;
    recorder_relayout();
}

/* The play icon per row, so the state of the transport can be shown where the
 * hand already is. Without these the symbol was decided once when the row was
 * built and never touched again: you pressed play, sound came out, and the
 * button still said play -- no way to tell a playing take from a stopped one. */
static lv_obj_t *s_play_lbl[MAX_ITEMS];

/* A take asked for while another is still winding down. Playback stops
 * asynchronously (the task notices the flag at its next chunk), so starting the
 * new one here would put two tasks on one I2S channel. ui_tick picks it up. */
static int s_play_next = -1;

static void rebuild_list(void);

static void refresh_play_icons(void)
{
    for (int i = 0; i < s_count; i++) {
        if (!s_play_lbl[i]) {
            continue;
        }
        /* s_play_stop counts as stopped: the task only notices the flag at its
         * next chunk, and a button that stays on `pause` for 60 ms after you
         * pressed it reads as a button that missed the press. */
        bool on = s_playing && !s_play_stop && s_play_idx == i;
        const char *want = on ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY;
        /* Comparing first is what makes this cheap enough to call every tick:
         * lv_label_set_text reallocates and invalidates even when the text is
         * identical, and a 64-take library would redraw 64 buttons twice a
         * second for nothing. */
        if (strcmp(lv_label_get_text(s_play_lbl[i]), want) != 0) {
            lv_label_set_text(s_play_lbl[i], want);
        }
    }
}

static void mmss(uint32_t sec, char *out, size_t n)
{
    snprintf(out, n, "%u:%02u", (unsigned)(sec / 60), (unsigned)(sec % 60));
}

static void ui_tick(lv_timer_t *t)
{
    (void)t;
    if (!s_timer_lbl) {
        return;
    }
    static bool was_recording;

    char b[16];
    mmss(s_recording ? s_rec_secs : 0, b, sizeof(b));
    if (strcmp(lv_label_get_text(s_timer_lbl), b) != 0) {
        lv_label_set_text(s_timer_lbl, b);
    }
    const char *action = s_recording ? T(R_STOP) : T(R_REC);
    if (strcmp(lv_label_get_text(s_reclbl), action) != 0) {
        lv_label_set_text(s_reclbl, action);
    }
    if (was_recording != s_recording) {
        if (s_recording) {
            memset(s_wave_history, 0, sizeof(s_wave_history));
            lv_obj_set_hidden(s_wave, false);
        } else {
            lv_obj_set_hidden(s_wave, true);
            rebuild_list();              /* a take just finished */
        }
        recorder_relayout();
    }
    was_recording = s_recording;
    if (s_recording) {
        memmove(s_wave_history, s_wave_history + 1, WAVE_SAMPLES - 1);
        s_wave_history[WAVE_SAMPLES - 1] = __atomic_load_n(&s_rec_level, __ATOMIC_RELAXED);
        lv_obj_invalidate(s_wave);
    }

    /* The channel is free again: either honour the take that was queued, or just
     * put the icons back. Playback also ends on its own at the end of a file,
     * and that has to show too. */
    if (!s_playing && s_play_next >= 0) {
        int next = s_play_next;
        s_play_next = -1;
        playback_start(next);
    }
    /* Unconditionally, not on a change of state. A short take starts and ends
     * between two ticks, so s_playing and s_play_idx come back to exactly the
     * values they had -- an edge detector sees nothing and the button is left
     * saying `pause` for a take that finished a second ago. */
    refresh_play_icons();
}

static void recbtn_cb(lv_event_t *e)
{
    (void)e;
    if (s_playing) {
        return;                 /* the I2S channel is shared */
    }
    if (s_recording) {
        recording_stop();
    } else {
        recording_start();
    }
    ui_tick(NULL);
}

static void play_cb(lv_event_t *e)
{
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    if (s_playing) {
        /* Pause on the take that is playing; on any other row, hand over. */
        playback_stop();
        s_play_next = (s_play_idx == idx) ? -1 : idx;
    } else {
        playback_start(idx);
    }
    refresh_play_icons();   /* now, not on the next 500 ms tick */
}

static void del_cb(lv_event_t *e);

static void del_cb(lv_event_t *e)
{
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    if (idx < 0 || idx >= s_count || s_recording) {
        return;
    }
    if (s_playing && s_play_idx == idx) {
        playback_stop();
    }
    char full[PATHBUF + NAME_LEN];
    snprintf(full, sizeof(full), "%s/%s", REC_DIR, s_items[idx]);
    remove(full);
    rebuild_list();
}

static void rebuild_list(void)
{
    /* Any revealed row is about to be freed; drop the reference first. */
    os_swipe_close_open();
    if (!s_list) {
        return;
    }
    lv_obj_clean(s_list);
    /* The labels belong to rows that are gone, and a queued index points into
     * the previous order -- after a delete it would play the wrong take. */
    memset(s_play_lbl, 0, sizeof s_play_lbl);
    s_play_next = -1;
    scan_recordings();

    /* No hint: nothing has been recorded because nobody has pressed record. */
    if (s_count == 0) {
        /* ui-ok(empty): the record button is on the same screen */
        os_empty(s_list, T(R_EMPTY), NULL);
        return;
    }

    for (int i = 0; i < s_count; i++) {
        /* Swipe reveals a trash button; deleting is a second, deliberate tap on
         * it. Same component as Notes. */
        lv_obj_t *row = os_swipe_row_create(s_list, del_cb, NULL, (void *)(intptr_t)i);
        lv_obj_set_style_bg_color(row, lv_color_hex(OS_C_CARD), LV_PART_MAIN);
        lv_obj_set_style_radius(row, 10, LV_PART_MAIN);
        lv_obj_set_style_pad_hor(row, 10, LV_PART_MAIN);
        lv_obj_set_style_pad_ver(row, 8, LV_PART_MAIN);
        lv_obj_set_style_pad_column(row, 8, LV_PART_MAIN);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        /* §7's `body`: the take's name at reading size, its length below it
         * one step down. */
        lv_obj_set_style_text_font(row, &aether_font_26, LV_PART_MAIN);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

        lv_obj_t *pb = lv_button_create(row);
        /* THE ROW'S FONT REACHES IN HERE. Putting §7's `body` on the row grew
         * the play glyph with the name beside it, and a 26 px symbol does not
         * fit a 34 px circle — it spilled over the blue. The circle is now a
         * chip: 64 px drawn, 88 px reached (os_metrics.h), which fixes both the
         * spill and the 2.7 mm target it was underneath. */
        lv_obj_set_size(pb, OS_CHIP_H, OS_CHIP_H);
        lv_obj_set_ext_click_area(pb, OS_CHIP_EXT);
        lv_obj_set_style_radius(pb, LV_RADIUS_CIRCLE, LV_PART_MAIN);
        lv_obj_set_style_bg_color(pb, lv_color_hex(OS_C_BLUE), LV_PART_MAIN);
        lv_obj_set_style_shadow_width(pb, 0, LV_PART_MAIN);
        lv_obj_add_event_cb(pb, play_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        s_play_lbl[i] = lv_label_create(pb);
        lv_obj_center(s_play_lbl[i]);

        lv_obj_t *col = lv_obj_create(row);
        lv_obj_set_height(col, LV_SIZE_CONTENT);
        lv_obj_set_flex_grow(col, 1);
        lv_obj_set_style_bg_opa(col, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_border_width(col, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_all(col, 0, LV_PART_MAIN);
        lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
        /* lv_obj_create() makes this clickable, and LVGL hit-tests children
         * before their parent -- so this column sat on top of the row and ate
         * every press aimed at the title. Only the icon at the left edge, the
         * one strip of row this box does not cover, actually opened anything. */
        lv_obj_set_clickable(col, false);
        lv_obj_set_scrollable(col, false);

        lv_obj_t *nm = lv_label_create(col);
        lv_label_set_text(nm, s_items[i]);
        os_label_scroll(nm);
        lv_obj_set_width(nm, LV_PCT(100));
        lv_obj_set_style_text_color(nm, lv_color_hex(OS_C_TEXT), LV_PART_MAIN);

        char dur[16];
        mmss(secs_of(s_sizes[i]), dur, sizeof(dur));
        lv_obj_t *dl = lv_label_create(col);
        lv_obj_set_style_text_font(dl, &aether_font_20, LV_PART_MAIN);   /* §7: caption */
        lv_label_set_text(dl, dur);
        lv_obj_set_style_text_color(dl, lv_color_hex(OS_C_DIM), LV_PART_MAIN);
    }
    refresh_play_icons();
}

static void message(lv_obj_t *parent, const char *text)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_color(l, lv_color_hex(OS_C_DIM), LV_PART_MAIN);
    lv_obj_set_style_pad_top(l, 32, LV_PART_MAIN);
}

static void on_create(lv_obj_t *root)
{
    /* Still going from before this screen was rebuilt: take the hold back so
     * a recording in progress keeps the screen up, as it does when started. */
    if (s_recording && !s_wake_held) {
        os_power_wake_lock();
        s_wake_held = true;
    }
    s_root = root;
    lv_obj_add_event_cb(root, recorder_resized, LV_EVENT_SIZE_CHANGED, NULL);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_hor(root, OS_MARGIN, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(root, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 10, LV_PART_MAIN);
    lv_obj_set_flex_align(root, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    if (!board_info()->sd_mounted) {
        message(root, T(R_NOSD));
        return;
    }
    if (!board_info()->has_mic) {
        message(root, T(R_NOMIC));
        return;
    }

    s_header = lv_obj_create(root);
    lv_obj_set_width(s_header, LV_PCT(100));
    lv_obj_set_height(s_header, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(s_header, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_header, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_header, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_row(s_header, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_column(s_header, 10, LV_PART_MAIN);
    lv_obj_set_flex_flow(s_header, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s_header, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scrollable(s_header, false);

    s_timer_lbl = lv_label_create(s_header);
    lv_label_set_text(s_timer_lbl, "0:00");
    lv_obj_set_style_text_align(s_timer_lbl, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_timer_lbl, lv_color_hex(OS_C_WHITE), LV_PART_MAIN);
    lv_obj_set_style_text_font(s_timer_lbl, &aether_display_28, LV_PART_MAIN);

    s_wave = lv_obj_create(s_header);
    lv_obj_set_size(s_wave, LV_PCT(100), 146);
    lv_obj_set_style_bg_color(s_wave, lv_color_hex(OS_C_CARD), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_wave, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(s_wave, 18, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_wave, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(s_wave, false);
    lv_obj_set_hidden(s_wave, true);
    lv_obj_add_event_cb(s_wave, wave_draw, LV_EVENT_DRAW_MAIN_END, NULL);

    s_action = lv_obj_create(s_header);
    lv_obj_set_size(s_action, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(s_action, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_action, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_action, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_row(s_action, 10, LV_PART_MAIN);
    lv_obj_set_flex_flow(s_action, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s_action, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scrollable(s_action, false);

    s_recbtn = lv_button_create(s_action);
    lv_obj_set_size(s_recbtn, 84, 84);

    os_touch_reach(s_recbtn, 84, 84);   /* §2: drawing stays, target reaches */
    lv_obj_set_style_radius(s_recbtn, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_recbtn, lv_color_hex(OS_C_BAD_FILL), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(s_recbtn, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(s_recbtn, recbtn_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *mic = lv_label_create(s_recbtn);
    lv_label_set_text(mic, LV_SYMBOL_AUDIO);
    lv_obj_center(mic);

    s_reclbl = lv_label_create(s_action);
    lv_label_set_text(s_reclbl, T(R_REC));
    os_label_scroll(s_reclbl);
    lv_obj_set_style_text_align(s_reclbl, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_reclbl, lv_color_hex(OS_C_DIM), LV_PART_MAIN);

    s_list = lv_obj_create(root);
    lv_obj_set_width(s_list, LV_PCT(100));
    lv_obj_set_flex_grow(s_list, 1);
    lv_obj_set_style_bg_opa(s_list, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_list, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_list, 0, LV_PART_MAIN);
    os_corner_list_end(s_list, 0);
    lv_obj_set_style_pad_row(s_list, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(s_list, LV_FLEX_FLOW_COLUMN);

    rebuild_list();
    recorder_relayout();
    s_ui_timer = lv_timer_create(ui_tick, 60, NULL);
    ui_tick(NULL);
}

static void on_destroy(void)
{
    /* A HOLD MUST NOT OUTLIVE THE SCREEN THAT TOOK IT. Leaving with it still
     * taken would leave the device unable to sleep at all, for the rest of the
     * boot, with nothing on screen explaining why. The take carries on in the
     * background; what stops is the device being kept awake for it, which is
     * the right trade on a battery. on_create() takes it back if a recording
     * is still running when the app is reopened. */
    if (s_wake_held) {
        os_power_wake_unlock();
        s_wake_held = false;
    }
    if (s_ui_timer) {
        lv_timer_delete(s_ui_timer);
        s_ui_timer = NULL;
    }
    recording_stop();
    playback_stop();
    s_root = s_reclbl = s_timer_lbl = s_recbtn = s_list = NULL;
    s_header = s_wave = s_action = NULL;
}

static const os_app_t RECORDER_APP = {
    .id = "recorder",
    .name = recorder_name,
    .icon = AETHER_SYM_RECORDER,
    .color = 0xb5179e,
    .needs_sd = true,
    .on_create = on_create,
    .on_destroy = on_destroy,
};

void app_recorder_register(void)
{
    os_app_register(&RECORDER_APP);
}
