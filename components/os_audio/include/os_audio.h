/*
 * os_audio — media volume + the system ringer mode (Sound / Vibrate / Silent),
 * both persisted in NVS. The ringer governs whether the OS plays notification
 * sounds and/or vibrates; the volume is media/playback level (ES8311 DAC).
 */
#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    OS_RINGER_SOUND,    /* sounds + vibrate */
    OS_RINGER_VIBRATE,  /* no sounds, vibrate only */
    OS_RINGER_SILENT,   /* no sounds, no vibrate */
    OS_RINGER_COUNT,
} os_ringer_t;

/* Load saved volume + ringer and apply the volume. Call once at boot. */
void os_audio_init(void);

int  os_audio_volume(void);           /* 0..100 */
void os_audio_set_volume(int percent);/* apply to the codec + persist */

os_ringer_t os_audio_ringer(void);
void os_audio_set_ringer(os_ringer_t mode);  /* persist */
void os_audio_cycle_ringer(void);            /* Sound -> Vibrate -> Silent -> ... */

bool os_audio_sound_allowed(void);    /* ringer == Sound */
bool os_audio_vibrate_allowed(void);  /* ringer != Silent */

/* --- alert tone ------------------------------------------------------------
 *
 * The OS had no way to make a sound at all: this is the only path, and every
 * future alert should come through it rather than opening the codec itself.
 *
 * The tone is synthesised, not loaded — no asset, no microSD dependency, so a
 * bare device with no card can still tell you a timer finished.
 *
 * Both calls are safe from any task and non-blocking; the beeping runs on its
 * own worker. The ringer is honoured inside: Silent plays nothing, and Vibrate
 * plays nothing here (the haptic is the caller's business). If the codec is
 * busy — Music playing, Recorder capturing, playback and capture share one I2S
 * channel — the tone is skipped rather than fought over.
 */
void os_audio_alert_start(void);
void os_audio_alert_stop(void);
bool os_audio_alert_active(void);

/* Same tone, but it rings through Silent — for alarms only.
 *
 * The one deliberate hole in the ringer policy, and narrow on purpose: someone
 * who sets a 06:45 alarm and then flicks the ringer to Silent for a meeting has
 * not asked to sleep in. Every other alert keeps obeying the switch. Stop it
 * with os_audio_alert_stop() like any other. */
void os_audio_alarm_start(void);

#ifdef __cplusplus
}
#endif
