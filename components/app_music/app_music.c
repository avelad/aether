/*
 * Music — plays 16-bit WAV files off the microSD through the ES8311.
 *
 * A FreeRTOS task streams PCM to board_audio_play_write() and owns the file;
 * the UI never touches it directly, it just polls the shared state from an
 * LVGL timer. Playback therefore keeps going while you browse other apps.
 * MP3 needs a decoder component (cf. lilygobox-espidf) — WAV only for now.
 */
#include "app_music.h"

#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "board.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "os_audio.h"
#include "os_core.h"
#include "os_i18n.h"

#define MUSIC_DIR   "/sdcard/Music"
#define ROOT_DIR    "/sdcard"
#define MAX_TRACKS  64
#define NAME_LEN    64
#define PATHBUF     256
#define CHUNK       4096

enum { M_NAME, M_NOSD, M_NOTRACKS, M_VOLUME, M_COUNT };
static const char *const STR[OS_LANG_COUNT][M_COUNT] = {
    [OS_LANG_EN] = {"Music", "microSD not mounted", "No audio files", "Volume"},
    [OS_LANG_ES] = {"Música", "microSD no montada", "Sin archivos de audio", "Volumen"},
    [OS_LANG_FR] = {"Musique", "microSD non montée", "Aucun fichier audio", "Volume"},
    [OS_LANG_DE] = {"Musik", "microSD nicht eingebunden", "Keine Audiodateien", "Lautstärke"},
    [OS_LANG_IT] = {"Musica", "microSD non montata", "Nessun file audio", "Volume"},
    [OS_LANG_PT] = {"Música", "microSD não montada", "Sem ficheiros de áudio", "Volume"},
};
static const char *T(int id)
{
    const char *s = STR[os_i18n_lang()][id];
    return s ? s : STR[OS_LANG_EN][id];
}
static const char *music_name(void) { return T(M_NAME); }

/* --- library --- */

static char s_dir[PATHBUF] = ROOT_DIR;
static char s_tracks[MAX_TRACKS][NAME_LEN];
static int  s_count;

static bool is_wav(const char *name)
{
    const char *dot = strrchr(name, '.');
    return dot && (strcasecmp(dot, ".wav") == 0);
}

static void scan_library(void)
{
    s_count = 0;
    if (!board_info()->sd_mounted) return;

    struct stat st;
    strlcpy(s_dir, (stat(MUSIC_DIR, &st) == 0 && S_ISDIR(st.st_mode)) ? MUSIC_DIR : ROOT_DIR,
            sizeof(s_dir));

    DIR *d = opendir(s_dir);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) != NULL && s_count < MAX_TRACKS) {
        if (e->d_name[0] == '.' || !is_wav(e->d_name)) continue;
        strlcpy(s_tracks[s_count], e->d_name, NAME_LEN);
        s_count++;
    }
    closedir(d);
}

/* --- WAV parsing --- */

typedef struct {
    uint32_t sample_rate;
    uint16_t channels;
    uint16_t bits;
    uint32_t data_len;
} wav_t;

static uint32_t rd32(const uint8_t *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }

/* Leaves *f positioned at the start of the PCM data. */
static bool wav_open(const char *path, FILE **f, wav_t *w)
{
    *f = fopen(path, "rb");
    if (!*f) return false;

    uint8_t hdr[12];
    if (fread(hdr, 1, 12, *f) != 12 || memcmp(hdr, "RIFF", 4) || memcmp(hdr + 8, "WAVE", 4)) {
        fclose(*f);
        *f = NULL;
        return false;
    }

    bool have_fmt = false;
    uint8_t ch[8];
    while (fread(ch, 1, 8, *f) == 8) {
        uint32_t sz = rd32(ch + 4);
        if (memcmp(ch, "fmt ", 4) == 0) {
            uint8_t fmt[16];
            if (sz < 16 || fread(fmt, 1, 16, *f) != 16) break;
            w->channels = rd16(fmt + 2);
            w->sample_rate = rd32(fmt + 4);
            w->bits = rd16(fmt + 14);
            if (sz > 16) fseek(*f, sz - 16, SEEK_CUR);
            have_fmt = true;
        } else if (memcmp(ch, "data", 4) == 0) {
            w->data_len = sz;
            /* 16-bit only; the codec channel is 16-bit stereo. */
            if (!have_fmt || w->bits != 16 || w->channels < 1 || w->channels > 2) break;
            return true;
        } else {
            fseek(*f, (long)((sz + 1) & ~1u), SEEK_CUR);  /* chunks are word-aligned */
        }
    }
    fclose(*f);
    *f = NULL;
    return false;
}

/* --- player (own task; never touches LVGL) --- */

typedef enum { PL_STOPPED, PL_PLAYING, PL_PAUSED } play_state_t;

static volatile play_state_t s_state;
static volatile int          s_index;
static volatile bool         s_stop_req;
static volatile bool         s_changed;   /* user jumped to another track */
static volatile uint32_t     s_pos_sec, s_dur_sec;
static TaskHandle_t          s_task;

static uint8_t s_buf[CHUNK];
static uint8_t s_stereo[CHUNK * 2];

static void play_task(void *arg)
{
    (void)arg;
    while (!s_stop_req) {
        char path[PATHBUF + NAME_LEN];
        snprintf(path, sizeof(path), "%s/%s", s_dir, s_tracks[s_index]);

        FILE *f = NULL;
        wav_t w = {0};
        if (!wav_open(path, &f, &w)) {          /* unreadable → skip on */
            if (s_index + 1 < s_count) { s_index++; continue; }
            break;
        }

        uint32_t bps = w.sample_rate * w.channels * 2;  /* bytes per second */
        s_dur_sec = bps ? w.data_len / bps : 0;
        s_pos_sec = 0;
        board_audio_play_start(w.sample_rate);

        uint32_t done = 0;
        while (!s_stop_req && !s_changed) {
            if (s_state == PL_PAUSED) { vTaskDelay(pdMS_TO_TICKS(60)); continue; }
            size_t n = fread(s_buf, 1, sizeof(s_buf), f);
            if (n == 0) break;                   /* end of track */

            if (w.channels == 1) {               /* upmix mono → stereo */
                const int16_t *in = (const int16_t *)s_buf;
                int16_t *out = (int16_t *)s_stereo;
                size_t samples = n / 2;
                for (size_t i = 0; i < samples; i++) { out[2 * i] = in[i]; out[2 * i + 1] = in[i]; }
                board_audio_play_write(s_stereo, samples * 4);
            } else {
                board_audio_play_write(s_buf, n);
            }
            done += n;
            if (bps) s_pos_sec = done / bps;
        }

        fclose(f);
        board_audio_play_stop();

        if (s_stop_req) break;
        if (s_changed) { s_changed = false; continue; }   /* s_index already set */
        if (s_index + 1 < s_count) s_index++;             /* natural end → next */
        else break;
    }

    s_state = PL_STOPPED;
    s_pos_sec = 0;
    s_stop_req = false;
    s_task = NULL;
    vTaskDelete(NULL);
}

static void player_start(int index)
{
    if (index < 0 || index >= s_count) return;
    s_index = index;
    if (s_task != NULL) { s_changed = true; s_state = PL_PLAYING; return; }
    s_stop_req = false;
    s_changed = false;
    s_state = PL_PLAYING;
    xTaskCreate(play_task, "music", 4096, NULL, 4, &s_task);
}

static void player_stop(void)
{
    if (s_task == NULL) return;
    s_stop_req = true;
    s_state = PL_STOPPED;
}

/* --- now playing view --- */

static lv_obj_t   *s_title;
static lv_obj_t   *s_bar;
static lv_obj_t   *s_elapsed;
static lv_obj_t   *s_total;
static lv_obj_t   *s_playbtn;
static lv_timer_t *s_ui_timer;

static void mmss(uint32_t sec, char *out, size_t n)
{
    snprintf(out, n, "%u:%02u", (unsigned)(sec / 60), (unsigned)(sec % 60));
}

static void ui_tick(lv_timer_t *t)
{
    (void)t;
    if (!s_title) return;
    lv_label_set_text(s_title, s_count ? s_tracks[s_index] : "");
    char b[16];
    mmss(s_pos_sec, b, sizeof(b));
    lv_label_set_text(s_elapsed, b);
    mmss(s_dur_sec, b, sizeof(b));
    lv_label_set_text(s_total, b);
    lv_bar_set_range(s_bar, 0, (int32_t)(s_dur_sec ? s_dur_sec : 1));
    lv_bar_set_value(s_bar, (int32_t)s_pos_sec, LV_ANIM_OFF);
    lv_label_set_text(lv_obj_get_child(s_playbtn, 0),
                      s_state == PL_PLAYING ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);
}

static void playpause_cb(lv_event_t *e)
{
    (void)e;
    if (s_task == NULL) player_start(s_index);
    else s_state = (s_state == PL_PLAYING) ? PL_PAUSED : PL_PLAYING;
}
static void prev_cb(lv_event_t *e)
{
    (void)e;
    if (s_index > 0) player_start(s_index - 1);
}
static void next_cb(lv_event_t *e)
{
    (void)e;
    if (s_index + 1 < s_count) player_start(s_index + 1);
}
static void stop_cb(lv_event_t *e) { (void)e; player_stop(); }
static void vol_cb(lv_event_t *e)
{
    os_audio_set_volume((int)lv_slider_get_value(lv_event_get_target(e)));
}

static lv_obj_t *round_btn(lv_obj_t *row, const char *sym, int size, uint32_t bg,
                           lv_event_cb_t cb)
{
    lv_obj_t *b = lv_button_create(row);
    lv_obj_set_size(b, size, size);
    lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(b, lv_color_hex(bg), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, sym);
    lv_obj_center(l);
    return b;
}

static void now_playing(lv_obj_t *root)
{
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 18, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 14, LV_PART_MAIN);
    lv_obj_set_flex_align(root, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);

    lv_obj_t *art = lv_obj_create(root);
    lv_obj_set_size(art, 150, 150);
    lv_obj_set_style_radius(art, 18, LV_PART_MAIN);
    lv_obj_set_style_bg_color(art, lv_color_hex(0x161b22), LV_PART_MAIN);
    lv_obj_set_style_border_width(art, 0, LV_PART_MAIN);
    lv_obj_remove_flag(art, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *note = lv_label_create(art);
    lv_label_set_text(note, LV_SYMBOL_AUDIO);
    lv_obj_set_style_text_color(note, lv_color_hex(0x4c8dff), LV_PART_MAIN);
    lv_obj_center(note);

    s_title = lv_label_create(root);
    lv_label_set_long_mode(s_title, LV_LABEL_LONG_DOT);
    lv_obj_set_width(s_title, LV_PCT(100));
    lv_obj_set_style_text_align(s_title, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_title, lv_color_hex(0xffffff), LV_PART_MAIN);

    s_bar = lv_bar_create(root);
    lv_obj_set_width(s_bar, LV_PCT(100));
    lv_obj_set_height(s_bar, 6);
    lv_obj_set_style_bg_color(s_bar, lv_color_hex(0x21262d), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_bar, lv_color_hex(0x1f6feb), LV_PART_INDICATOR);

    lv_obj_t *times = lv_obj_create(root);
    lv_obj_set_width(times, LV_PCT(100));
    lv_obj_set_height(times, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(times, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(times, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(times, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(times, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(times, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(times, LV_OBJ_FLAG_SCROLLABLE);
    s_elapsed = lv_label_create(times);
    lv_obj_set_style_text_color(s_elapsed, lv_color_hex(0x9aa4b2), LV_PART_MAIN);
    s_total = lv_label_create(times);
    lv_obj_set_style_text_color(s_total, lv_color_hex(0x9aa4b2), LV_PART_MAIN);

    lv_obj_t *ctl = lv_obj_create(root);
    lv_obj_set_width(ctl, LV_PCT(100));
    lv_obj_set_height(ctl, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(ctl, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(ctl, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(ctl, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_column(ctl, 14, LV_PART_MAIN);
    lv_obj_set_flex_flow(ctl, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(ctl, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(ctl, LV_OBJ_FLAG_SCROLLABLE);
    round_btn(ctl, LV_SYMBOL_PREV, 48, 0x21262d, prev_cb);
    s_playbtn = round_btn(ctl, LV_SYMBOL_PAUSE, 62, 0x1f6feb, playpause_cb);
    round_btn(ctl, LV_SYMBOL_NEXT, 48, 0x21262d, next_cb);
    round_btn(ctl, LV_SYMBOL_STOP, 48, 0x21262d, stop_cb);

    lv_obj_t *vol = lv_slider_create(root);
    lv_obj_set_width(vol, LV_PCT(100));
    lv_slider_set_range(vol, 0, 100);
    lv_slider_set_value(vol, os_audio_volume(), LV_ANIM_OFF);
    lv_obj_add_event_cb(vol, vol_cb, LV_EVENT_VALUE_CHANGED, NULL);

    s_ui_timer = lv_timer_create(ui_tick, 500, NULL);
    ui_tick(NULL);
}

static void now_playing_destroy(void)
{
    if (s_ui_timer) { lv_timer_delete(s_ui_timer); s_ui_timer = NULL; }
    s_title = s_bar = s_elapsed = s_total = s_playbtn = NULL;
}

/* --- track list (app root) --- */

static void track_cb(lv_event_t *e)
{
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    player_start(idx);
    static os_view_t v;
    v.title = s_tracks[idx];
    v.on_create = now_playing;
    v.on_destroy = now_playing_destroy;
    os_view_push(&v);
}

static void message(lv_obj_t *parent, const char *text)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_color(l, lv_color_hex(0x7d8590), LV_PART_MAIN);
    lv_obj_set_style_pad_top(l, 24, LV_PART_MAIN);
}

static void on_create(lv_obj_t *root)
{
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 8, LV_PART_MAIN);
    lv_obj_set_scroll_dir(root, LV_DIR_VER);

    scan_library();

    if (!board_info()->sd_mounted) { message(root, T(M_NOSD)); return; }
    if (s_count == 0) { message(root, T(M_NOTRACKS)); return; }

    for (int i = 0; i < s_count; i++) {
        lv_obj_t *row = lv_button_create(root);
        lv_obj_set_width(row, LV_PCT(100));
        lv_obj_set_height(row, LV_SIZE_CONTENT);
        lv_obj_set_style_bg_color(row, lv_color_hex(0x161b22), LV_PART_MAIN);
        lv_obj_set_style_radius(row, 10, LV_PART_MAIN);
        lv_obj_set_style_shadow_width(row, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_hor(row, 12, LV_PART_MAIN);
        lv_obj_set_style_pad_ver(row, 10, LV_PART_MAIN);
        lv_obj_set_style_pad_column(row, 10, LV_PART_MAIN);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                              LV_FLEX_ALIGN_CENTER);
        lv_obj_add_event_cb(row, track_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);

        lv_obj_t *ic = lv_label_create(row);
        lv_label_set_text(ic, LV_SYMBOL_AUDIO);
        lv_obj_set_style_text_color(ic, lv_color_hex(0x4c8dff), LV_PART_MAIN);

        lv_obj_t *nm = lv_label_create(row);
        lv_label_set_text(nm, s_tracks[i]);
        lv_label_set_long_mode(nm, LV_LABEL_LONG_DOT);
        lv_obj_set_flex_grow(nm, 1);
        lv_obj_set_style_text_color(nm, lv_color_hex(0xe6edf3), LV_PART_MAIN);
    }
}

static void on_destroy(void) { now_playing_destroy(); }

static const os_app_t MUSIC_APP = {
    .id = "music",
    .name = music_name,
    .icon = LV_SYMBOL_AUDIO,
    .color = 0xd9480f,
    .on_create = on_create,
    .on_destroy = on_destroy,
};

void app_music_register(void) { os_app_register(&MUSIC_APP); }
