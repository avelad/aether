/*
 * os_screenshot — capture the screen to the microSD.
 *
 * JPEG, through the P4's hardware encoder, for the reasons that matter here:
 * it is the same path the Camera already uses, it costs no new encoder code,
 * and it turns a ~1.9 MB raw frame into roughly 150 KB. The trade is that JPEG
 * is lossy and fine UI text is its worst case, so the quality is set higher
 * than a photo would need.
 *
 * Shots land in /sdcard/DCIM alongside camera photos, so the Gallery lists
 * them with no extra work.
 */
#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* False when there is no card to write to — the control that triggers this
 * should not be offered at all in that case. */
bool os_screenshot_available(void);

/* Capture in `delay_seconds`, giving the user time to get the screen into the
 * state worth capturing (the control centre closes itself first, otherwise
 * every screenshot would be of the control centre). */
void os_screenshot_request(int delay_seconds);

#ifdef __cplusplus
}
#endif
