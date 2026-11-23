#include "os_audio.h"

#include <math.h>
#include <string.h>

#include "board.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "os_ui.h"
#include "esp_attr.h"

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

static int s_volume = OS_AUDIO_DEFAULT_VOLUME;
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
    if (nvs_open("audio", NVS_READONLY, &h) != ESP_OK) {
        return fallback;
    }
    int32_t v = fallback;
    nvs_get_i32(h, key, &v);
    nvs_close(h);
    return v;
}

void os_audio_init(void)
{
    s_volume = load("vol", OS_AUDIO_DEFAULT_VOLUME);
    if (s_volume < 0) {
        s_volume = 0;
    }
    if (s_volume > 100) {
        s_volume = 100;
    }
    int32_t r = load("ring", OS_RINGER_SOUND);
    s_ringer = (r >= 0 && r < OS_RINGER_COUNT) ? (os_ringer_t)r : OS_RINGER_SOUND;
    board_set_volume((uint8_t)s_volume);
}

int os_audio_volume(void)
{
    return s_volume;
}

void os_audio_set_volume(int percent)
{
    if (percent < 0) {
        percent = 0;
    }
    if (percent > 100) {
        percent = 100;
    }
    s_volume = percent;
    board_set_volume((uint8_t)percent);
    save("vol", percent);
}

os_ringer_t os_audio_ringer(void)
{
    return s_ringer;
}

void os_audio_set_ringer(os_ringer_t mode)
{
    if (mode < 0 || mode >= OS_RINGER_COUNT) {
        return;
    }
    s_ringer = mode;
    save("ring", (int32_t)mode);
}

/* MOST INTRUSIVE TO LEAST, and NOT the enumeration's order.
 *
 * The tile is a way to turn things down in a hurry, so the cycle has to go
 * downwards; the enumeration cannot, because its numbers are on disk. One
 * table, shared with the Settings menu, so the two never disagree about what
 * comes after what. */
const os_ringer_t OS_RINGER_ORDER[OS_RINGER_COUNT] = {
    OS_RINGER_SOUND,
    OS_RINGER_SOUND_ONLY,
    OS_RINGER_VIBRATE,
    OS_RINGER_SILENT,
};

int os_ringer_rank(os_ringer_t mode)
{
    for (int i = 0; i < OS_RINGER_COUNT; i++) {
        if (OS_RINGER_ORDER[i] == mode) {
            return i;
        }
    }
    return 0;
}

void os_audio_cycle_ringer(void)
{
    os_audio_set_ringer(OS_RINGER_ORDER[(os_ringer_rank(s_ringer) + 1) % OS_RINGER_COUNT]);
}

bool os_audio_sound_allowed(void)
{
    return s_ringer == OS_RINGER_SOUND || s_ringer == OS_RINGER_SOUND_ONLY;
}

bool os_audio_vibrate_allowed(void)
{
    return s_ringer == OS_RINGER_SOUND || s_ringer == OS_RINGER_VIBRATE;
}

/* --- alert tone ------------------------------------------------------------
 *
 * NOBODY COULD HEAR IT, and there were two reasons rather than one.
 *
 * AMPLITUDE. The sine was written at 9000 of 32767 -- eleven decibels below
 * full scale -- with a comment about leaving the codec headroom. Music decodes
 * at full scale, so an alert sat eleven dB under everything else the device
 * plays and vanished at any sensible speaker volume. The headroom argument is
 * real but eleven dB of it is a giveaway; three is enough.
 *
 * FREQUENCY. 1 kHz was chosen because 16 kHz divides by it exactly, which
 * matters -- a chunk holding whole cycles loops with no phase step, and that is
 * what stops a repeated buffer clicking on every seam. But a speaker this size
 * is poor at 1 kHz: its response climbs into the low thousands, and human
 * hearing is most sensitive between 2 and 5 kHz. The tone was in the weakest
 * part of both.
 *
 * 2000 Hz and 3200 Hz divide 16000 exactly too -- 8 and 5 samples per cycle --
 * so the no-click property survives. Alternating them is what makes this
 * audible without being loud: a two-tone chirp is heard as a signal where a
 * flat beep of the same level is heard as a hum, which is the difference
 * between "audible" and "annoying".
 */

#define TONE_SR      16000
#define TONE_LO_HZ   2000               /* 8 samples per cycle, exact */
#define TONE_HI_HZ   3200               /* 5 samples per cycle, exact */
#define TONE_AMP     24000.0f           /* about -2.7 dBFS */
#define CHUNK_FRAMES (TONE_SR / 100)    /* 10 ms */
#define BEEP_CHUNKS  15                 /* 150 ms of tone */
#define GAP_MS       110
#define BURST_BEEPS  3
#define BURST_GAP_MS 1600
#define MAX_BURSTS   12                 /* ~30 s, then it gives up on its own */
#define RAMP_FRAMES  48                 /* fade in/out: kills the edge click */

static TaskHandle_t s_alert_task;
/* The shape of the tone in flight: how many bursts, how many beeps each.
 * Written before the worker starts and read only by it. */
static uint8_t s_bursts, s_beeps;
static volatile bool s_alert_run;
EXT_RAM_BSS_ATTR static int16_t s_tone[2][CHUNK_FRAMES * 2];   /* low, high; stereo */

static void tone_fill(void)
{
    static const int hz[2] = {TONE_LO_HZ, TONE_HI_HZ};
    for (int t = 0; t < 2; t++) {
        for (int i = 0; i < CHUNK_FRAMES; i++) {
            const float ph = 2.0f * (float)M_PI * (float)hz[t] * (float)i / (float)TONE_SR;
            const int16_t v = (int16_t)(sinf(ph) * TONE_AMP);
            s_tone[t][i * 2] = v;
            s_tone[t][i * 2 + 1] = v;
        }
    }
}

/* Copy with a linear fade so the first and last chunk of a beep do not step
 * from silence to full amplitude in one sample. */
static void write_chunk(int tone, bool fade_in, bool fade_out)
{
    int16_t buf[CHUNK_FRAMES * 2];
    memcpy(buf, s_tone[tone & 1], sizeof buf);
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

    /* AN ALARM TAKES THE CODEC ONLY ONCE THE PLAYER HAS LET GO OF IT.
     *
     * svc_alarms asks the player to stop, but that request only sets a flag;
     * the player's task gets round to board_audio_play_stop() a moment later.
     * Opening the codec in between was opening it for the player to close:
     * measured on V1, with a track playing, the tone ran for two
     * seconds, the music task's stop disabled the channel and slept the codec
     * under it, and every write after that failed -- an alarm showing on the
     * screen and making no sound. Bounded: a player that never lets go must
     * not cost the alarm altogether. A notification never gets here with the
     * codec open (alert_begin skips it), so this only ever waits for an alarm. */
    for (int i = 0; i < 150 && board_audio_play_open(); i++) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }

    if (!board_audio_play_start(TONE_SR)) {
        /* Codec busy (Music or Recorder owns the channel) or absent. Nothing
         * to do but leave it alone — the notification still fires. */
        s_alert_run = false;
        s_alert_task = NULL;
        vTaskDelete(NULL);
        return;
    }

    for (int burst = 0; burst < s_bursts && s_alert_run; burst++) {
        for (int b = 0; b < s_beeps && s_alert_run; b++) {
            /* Low then high within one beep: the pitch step is what the ear
             * picks out of a room, and it costs no extra loudness. */
            for (int c = 0; c < BEEP_CHUNKS && s_alert_run; c++) {
                write_chunk(c < BEEP_CHUNKS / 2 ? 0 : 1, c == 0, c == BEEP_CHUNKS - 1);
            }
            vTaskDelay(pdMS_TO_TICKS(GAP_MS));
        }
        /* Not after the last one: a single chirp that then held the codec
         * open for 1.6 s of silence would keep Music out of it for no reason,
         * and would make a notification feel like something still running. */
        if (burst + 1 >= s_bursts) {
            break;
        }
        for (int t = 0; t < BURST_GAP_MS / 50 && s_alert_run; t++) {
            vTaskDelay(pdMS_TO_TICKS(50));   /* sliced so stopping is prompt */
        }
    }

    board_audio_play_stop();
    s_alert_run = false;
    s_alert_task = NULL;
    vTaskDelete(NULL);
}

static void alert_begin(bool force, uint8_t bursts, uint8_t beeps)
{
    if (s_alert_task) {
        return;
    }
    /* Vibrate and Silent stay quiet — unless the caller is an alarm clock. */
    if (!force && !os_audio_sound_allowed()) {
        return;
    }
    if (!board_audio_ready()) {
        return;
    }

    /* NOT OVER A TRACK. This file said, from the day it was written, that "if
     * the codec is busy — Music playing, Recorder capturing — the tone is
     * skipped rather than fought over". Nothing checked, and the cost was not
     * a clash of sounds: board_audio_play_start() disables the I2S channel to
     * retune it and board_audio_play_stop() puts the codec to sleep, both
     * under the music task, which then hands samples to a channel that is not
     * running. That does not fail — it races to the end of the file, and the
     * player advances. "A notification sometimes skips a song."
     *
     * AN ALARM STILL RINGS. It is the one caller allowed to take the codec,
     * for the same reason it rings through Silent: somebody who set an alarm
     * and then put music on has not asked to sleep in. svc_alarms stops the
     * player first, so what it takes has already been given up. */
    if (!force && board_audio_play_open()) {
        return;
    }
    s_bursts = bursts;
    s_beeps = beeps;
    s_alert_run = true;
    if (xTaskCreatePinnedToCore(alert_task, "alert", 3072, NULL, OS_AUDIO_TASK_PRIO, &s_alert_task,
            OS_AUDIO_TASK_CORE) != pdPASS) {
        s_alert_run = false;
        s_alert_task = NULL;
    }
}

void os_audio_alert_start(void)
{
    alert_begin(false, MAX_BURSTS, BURST_BEEPS);
}

/* ONE BURST OF TWO, WHICH IS THE WHOLE DIFFERENCE.
 *
 * The same synthesis, the same codec handling, the same ringer policy -- a
 * notification is not a different sound, it is a different LENGTH. Half a
 * minute of beeping is right for a timer somebody has to act on and wrong for
 * a message that is already sitting in the shade; a device that did the former
 * for the latter is a device whose notifications get switched off.
 *
 * NOT QUEUED, EITHER. alert_begin() returns immediately if a tone is already
 * playing, so five messages arriving together make one chirp rather than
 * five -- which is what anybody would want and is free here. */
void os_audio_notify(void)
{
    alert_begin(false, 1, 2);
}

/* An alarm rings through Silent, the way every phone does -- and so, since
 * os_ring, does a finished timer: both take the screen until answered.
 *
 * This is the one deliberate hole in the ringer policy, and it is narrow on
 * purpose: someone who sets a 06:45 alarm and then flicks the ringer to Silent
 * to get through a meeting has not asked to sleep in. Notifications still
 * obey the switch. */
void os_audio_alarm_start(void)
{
    alert_begin(true, MAX_BURSTS, BURST_BEEPS);
}

bool os_audio_alert_busy(void)
{
    return s_alert_task != NULL;
}

void os_audio_alert_stop(void)
{
    s_alert_run = false;
}
