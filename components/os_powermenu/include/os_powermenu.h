/*
 * os_powermenu — switch off and restart, the sheet a long press opens.
 *
 * Switching off goes through board_prepare_power_off(), which unmounts the
 * microSD, cuts the rails and drives the reset lines to a safe level.
 *
 *   - There is no "Cancel" row: a tap outside closes it, as in every sheet.
 *   - The confirmation is in the row. It arms, and asks for a second tap; it
 *     disarms itself after ARM_MS, so a sheet left open is not a loaded one.
 *   - The progress screen names the card, because while it is being unmounted
 *     is when nobody should pull the cable.
 */
#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* How long an armed row stays armed. */
#define OS_POWERMENU_ARM_MS 3000

/* Open the sheet. A second call while it is open does nothing — one long press
 * per menu. */
void os_powermenu_open(void);

/* True while it is up. os_modal owns the real state; this asks it. */
bool os_powermenu_is_open(void);

/* Close without acting. */
void os_powermenu_close(void);

/* --- the way in, on a board with no power button ---------------------------
 *
 * This sheet was built for a long press of the power key, and the key's GPIO
 * was never identified -- OS_POWER_BUTTON_GPIO is still -1, so the task that
 * would poll it does not start. On this hardware there is nothing to hold: the
 * board has no such button. So the panel had a complete implementation, an
 * armed confirmation and a curtain, and no way for anybody to reach it.
 *
 * It is an app instead. Registered last so it lands at the end of the home
 * grid, where a thing used once a day belongs. Opening it opens the sheet; when
 * the sheet closes, by either button or by tapping outside, the launcher comes
 * back rather than leaving somebody on a blank screen. */
void os_powermenu_register_app(void);

#ifdef __cplusplus
}
#endif
