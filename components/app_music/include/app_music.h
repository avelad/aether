#pragma once
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Register the Music app (play WAV files off the microSD) with os_core. */
void app_music_register(void);
/* UI task: load the containing folder asynchronously, start this track and
 * show the existing now-playing view. The optional callback returns to the
 * caller on Back/Stop; false means loading failed. Home discards the return. */
bool app_music_play_file(const char *path, void (*on_return)(bool opened));
#ifdef __cplusplus
}
#endif
