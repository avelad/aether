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

#ifdef __cplusplus
}
#endif
