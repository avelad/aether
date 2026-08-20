#include "os_audio.h"

#include <math.h>
#include <string.h>

#include "board.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"

/* THIS SPEAKER LIVES AT THE TOP OF THE REGISTER.
 *
 * The ES8311's DAC volume is 0.5 dB per step with 191 = 0 dB, and the driver
 * initialises it to exactly that -- full scale -- because a tiny speaker behind
 * a fixed-gain NS4150 has nothing else to give. LILYGO's own application maps
 * the slider straight onto 0..192 for the same reason.
 *
 * 60 was chosen when nobody had heard the device. It is about -19 dB, which on
 * this hardware is a whisper. Loud is the useful default here and quiet is the
 * choice somebody makes. */
#define OS_AUDIO_DEFAULT_VOLUME 90

static int         s_volume = OS_AUDIO_DEFAULT_VOLUME;
static os_ringer_t s_ringer = OS_RINGER_SOUND;

static void save(const char *key, int32_t v)
{
    nvs_handle_t h;
    if (nvs_open("audio", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_i32(h, key, v);
        nvs_commit(h);
        nvs_close(h);
    }
}
static int32_t load(const char *key, int32_t fallback)
{
    nvs_handle_t h;
    if (nvs_open("audio", NVS_READONLY, &h) != ESP_OK) return fallback;
    int32_t v = fallback;
    nvs_get_i32(h, key, &v);
    nvs_close(h);
    return v;
}

void os_audio_init(void)
{
    s_volume = load("vol", OS_AUDIO_DEFAULT_VOLUME);
    if (s_volume < 0) s_volume = 0;
    if (s_volume > 100) s_volume = 100;
    int32_t r = load("ring", OS_RINGER_SOUND);
    s_ringer = (r >= 0 && r < OS_RINGER_COUNT) ? (os_ringer_t)r : OS_RINGER_SOUND;
    board_set_volume((uint8_t)s_volume);
}

int os_audio_volume(void) { return s_volume; }

void os_audio_set_volume(int percent)
{
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    s_volume = percent;
    board_set_volume((uint8_t)percent);
    save("vol", percent);
}

os_ringer_t os_audio_ringer(void) { return s_ringer; }

void os_audio_set_ringer(os_ringer_t mode)
{
    if (mode < 0 || mode >= OS_RINGER_COUNT) return;
    s_ringer = mode;
    save("ring", (int32_t)mode);
}

void os_audio_cycle_ringer(void)
{
    os_audio_set_ringer((os_ringer_t)((s_ringer + 1) % OS_RINGER_COUNT));
}

bool os_audio_sound_allowed(void)   { return s_ringer == OS_RINGER_SOUND; }
bool os_audio_vibrate_allowed(void) { return s_ringer != OS_RINGER_SILENT; }

/* --- alert tone ------------------------------------------------------------
 *
 * A 1 kHz sine at 16 kHz gives exactly 16 samples per cycle, so a 10 ms chunk
 * holds ten whole cycles and can be looped with no phase discontinuity — which
 * is what stops a repeated buffer from clicking on every seam.
 */

#define TONE_SR      16000
#define TONE_HZ      1000
#define CHUNK_FRAMES (TONE_SR / 100)    /* 10 ms */
#define BEEP_CHUNKS  15                 /* 150 ms of tone */
#define GAP_MS       110
#define BURST_BEEPS  3
#define BURST_GAP_MS 1600
#define MAX_BURSTS   12                 /* ~30 s, then it gives up on its own */
#define RAMP_FRAMES  48                 /* fade in/out: kills the edge click */

static TaskHandle_t     s_alert_task;
static volatile bool    s_alert_run;
static int16_t          s_tone[CHUNK_FRAMES * 2];   /* stereo interleaved */

static void tone_fill(void)
{
    for (int i = 0; i < CHUNK_FRAMES; i++) {
        float ph = 2.0f * (float)M_PI * (float)TONE_HZ * (float)i / (float)TONE_SR;
        int16_t v = (int16_t)(sinf(ph) * 9000.0f);   /* headroom: the codec
                                                      * volume is applied after */
        s_tone[i * 2] = v;
        s_tone[i * 2 + 1] = v;
    }
}

/* Copy with a linear fade so the first and last chunk of a beep do not step
 * from silence to full amplitude in one sample. */
static void write_chunk(bool fade_in, bool fade_out)
{
    int16_t buf[CHUNK_FRAMES * 2];
    memcpy(buf, s_tone, sizeof buf);
    if (fade_in || fade_out) {
        for (int i = 0; i < RAMP_FRAMES && i < CHUNK_FRAMES; i++) {
            float g = (float)i / (float)RAMP_FRAMES;
            int src = fade_in ? i : CHUNK_FRAMES - 1 - i;
            buf[src * 2] = (int16_t)(buf[src * 2] * g);
            buf[src * 2 + 1] = (int16_t)(buf[src * 2 + 1] * g);
        }
    }
    board_audio_play_write(buf, sizeof buf);
}

static void alert_task(void *arg)
{
    (void)arg;
    tone_fill();

    if (!board_audio_play_start(TONE_SR)) {
        /* Codec busy (Music or Recorder owns the channel) or absent. Nothing
         * to do but leave it alone — the notification still fires. */
        s_alert_run = false;
        s_alert_task = NULL;
        vTaskDelete(NULL);
        return;
    }

    for (int burst = 0; burst < MAX_BURSTS && s_alert_run; burst++) {
        for (int b = 0; b < BURST_BEEPS && s_alert_run; b++) {
            for (int c = 0; c < BEEP_CHUNKS && s_alert_run; c++)
                write_chunk(c == 0, c == BEEP_CHUNKS - 1);
            vTaskDelay(pdMS_TO_TICKS(GAP_MS));
        }
        for (int t = 0; t < BURST_GAP_MS / 50 && s_alert_run; t++)
            vTaskDelay(pdMS_TO_TICKS(50));   /* sliced so stopping is prompt */
    }

    board_audio_play_stop();
    s_alert_run = false;
    s_alert_task = NULL;
    vTaskDelete(NULL);
}

static void alert_begin(bool force)
{
    if (s_alert_task) return;
    /* Vibrate and Silent stay quiet — unless the caller is an alarm clock. */
    if (!force && !os_audio_sound_allowed()) return;
    if (!board_audio_ready()) return;
    s_alert_run = true;
    if (xTaskCreatePinnedToCore(alert_task, "alert", 3072, NULL, 4, &s_alert_task, 1) != pdPASS) {
        s_alert_run = false;
        s_alert_task = NULL;
    }
}

void os_audio_alert_start(void) { alert_begin(false); }

/* An alarm rings through Silent, the way every phone does.
 *
 * This is the one deliberate hole in the ringer policy, and it is narrow on
 * purpose: someone who sets a 06:45 alarm and then flicks the ringer to Silent
 * to get through a meeting has not asked to sleep in. Every other alert — the
 * timer, notifications — still goes through os_audio_alert_start() and still
 * obeys the switch. */
void os_audio_alarm_start(void) { alert_begin(true); }

void os_audio_alert_stop(void) { s_alert_run = false; }

bool os_audio_alert_active(void) { return s_alert_task != NULL; }
