/*
 * os_busy — the screen is not yours right now.
 *
 * A full-screen curtain over everything, with a progress bar and a warning,
 * for the one class of operation this OS has that MUST NOT BE INTERRUPTED: a
 * firmware write -- the co-processor's, or the system's own (os_update). The P4 cannot put that chip into download mode,
 * so an image half-written and then abandoned costs a USB-TTL adapter and two
 * buttons on a device that may not be near a desk. Everything else in this OS
 * can be cancelled, backed out of, or simply left; this cannot.
 *
 * NOT AN os_modal, AND FOR THE SAME REASON THE POWER CURTAIN IS NOT ONE
 * (UI-DESIGN §14, §17): os_modal is a card over a scrim, and a scrim is a way
 * out. There is no way out of this. It is a full screen, like the ringing
 * alarm and the shutdown curtain, and it is on the top layer so that leaving
 * the screen that started the work does not leave the work unattended.
 *
 * WHAT IT BLOCKS, and by what mechanism rather than by convention:
 *   - touch, because it covers the panel and is clickable, so LVGL's hit test
 *     never reaches the app, the swipe rails or the status bar underneath;
 *   - the power menu, which asks os_busy_active() before opening -- a long
 *     press during a flash write is exactly the accident the warning is about;
 *   - the screen blanking, through a wake lock, because a warning nobody can
 *     see is not a warning.
 *
 * It does NOT block the hardware force-off. That is the user's last resort and
 * it is not ours to take away.
 *
 * ONE AT A TIME, and it is the caller's job to end it. Begin and end come in
 * pairs from the same screen; there is no timeout, because a transfer that is
 * slower than expected is still a transfer.
 *
 * LVGL TASK ONLY, like everything else that touches widgets. The worker doing
 * the writing publishes a percentage; the timer that renders it is what calls
 * in here.
 */
#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Raise the curtain. `icon` is an aether_icons glyph naming WHAT is being
 * written (the chip for the co-processor, the phone for the system; NULL is the
 * chip), `title` says what is happening, `warning` says what must not; both are
 * already localized -- this component owns no strings, because the thing that
 * knows what it is doing is the thing that should name it. `warning` may be
 * NULL. Calling it again while up only re-labels it. */
void os_busy_begin(const char *icon, const char *title, const char *warning);

/* Progress, 0..100, and a line under the title -- a file name, a stage. Either
 * may be left out: a negative percentage hides the number and leaves the bar
 * where it was, for the stretch of an operation nobody can measure. */
void os_busy_progress(int pct, const char *detail);

/* A notice in place of progress: hides the bar and the number, and wraps `text`
 * under the title. For a write nobody here will see the progress of, because
 * the chip is about to be taken over from the cable. os_busy_begin() brings the
 * bar back. */
void os_busy_notice(const char *text);

/* Down again. Safe when nothing is up. */
void os_busy_end(void);

/* Whether the device is in the middle of something uninterruptible. Anything
 * that could take the device away -- the power menu is the one that exists --
 * asks this first. */
bool os_busy_active(void);

#ifdef __cplusplus
}
#endif
