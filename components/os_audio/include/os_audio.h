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

/* THE NUMBERS ARE PERSISTED, so they are appended to and never reordered.
 *
 * SOUND_ONLY arrived fourth and belongs second in a menu -- most intrusive to
 * least is sound+buzz, sound, buzz, nothing -- but renumbering would silently
 * turn everybody who had chosen Vibrate into somebody who had chosen sound with
 * no buzz. The display order lives with the menu (see RINGER_ORDER in
 * app_settings), which is where an order that is about reading belongs. */
typedef enum {
    OS_RINGER_SOUND,      /* sounds + vibrate */
    OS_RINGER_VIBRATE,    /* no sounds, vibrate only */
    OS_RINGER_SILENT,     /* no sounds, no vibrate -- the banner, and nothing else */
    OS_RINGER_SOUND_ONLY, /* sounds, no vibrate */
    OS_RINGER_COUNT,
} os_ringer_t;

/* Load saved volume + ringer and apply the volume. Call once at boot. */
void os_audio_init(void);

int os_audio_volume(void);           /* 0..100 */
void os_audio_set_volume(int percent);/* apply to the codec + persist */

os_ringer_t os_audio_ringer(void);
void os_audio_set_ringer(os_ringer_t mode);  /* persist */

/* THE ORDER A PERSON READS AND CYCLES THROUGH: loudest first, then quieter,
 * ending at nothing. Deliberately not the enumeration's order, which is the
 * order the values were invented in and is on disk. Everything that shows the
 * four modes -- the Settings menu, the control-centre tile -- walks this, so
 * they cannot disagree about what comes after what. */
extern const os_ringer_t OS_RINGER_ORDER[OS_RINGER_COUNT];
int os_ringer_rank(os_ringer_t mode);        /* its index in OS_RINGER_ORDER */

void os_audio_cycle_ringer(void);            /* one step down that order, and wrap */

bool os_audio_sound_allowed(void);    /* Sound or Sound only */
bool os_audio_vibrate_allowed(void);  /* Sound or Vibrate */

/* --- alert tone ------------------------------------------------------------
 *
 * The OS had no way to make a sound at all: this is the only path, and every
 * future alert should come through it rather than opening the codec itself.
 *
 * The tone is synthesised, not loaded — no asset, no microSD dependency, so a
 * bare device with no card can still tell you a timer finished.
 *
 * The calls are safe from any task and non-blocking; the beeping runs on its
 * own worker. The ringer is honoured inside: Silent plays nothing, and Vibrate
 * plays nothing here (the haptic is the caller's business). If the codec is
 * busy — Music playing, Recorder capturing, playback and capture share one I2S
 * channel — the tone is skipped rather than fought over.
 */

/* Ends whatever tone is sounding: an alarm or a chirp. */
void os_audio_alert_stop(void);

/* ONE CHIRP, FOR SOMETHING THAT HAS HAPPENED rather than something that is
 * still waiting for you.
 *
 * The difference from os_audio_alarm_start() is the shape and it is the whole
 * point: that one repeats for half a minute because a timer that finished has
 * to be dealt with, and a notification does not -- it is already in the shade
 * and it will still be there later. A message that beeped at somebody twelve
 * times would be a message they turn notifications off for.
 *
 * Obeys the ringer, does nothing if the codec is busy, and never blocks. */
void os_audio_notify(void);

/* Same tone, but it rings through Silent — for whatever os_ring puts on screen.
 *
 * The one deliberate hole in the ringer policy, and narrow on purpose: someone
 * who sets a 06:45 alarm, or a timer for the oven, and then flicks the ringer
 * to Silent for a meeting has not asked to miss it. os_ring is the only caller;
 * every notification keeps obeying the switch. Stop it with
 * os_audio_alert_stop() like any other. */
void os_audio_alarm_start(void);

/* True while a tone (alert, alarm or chirp) still holds its task. A start
 * while one is running is ignored, so a caller that wants its own tone from
 * the top stops the running one and starts once this reads false. */
bool os_audio_alert_busy(void);

#ifdef __cplusplus
}
#endif
