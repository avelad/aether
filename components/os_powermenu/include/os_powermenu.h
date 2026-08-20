/*
 * os_powermenu — apagar y reiniciar, the sheet a long press opens.
 *
 * WHY IT EXISTS AT ALL. `board_prepare_power_off()` unmounts the microSD, cuts
 * the co-processor, camera and Ethernet rails and drives every reset line to a
 * safe level. Until this screen there was nowhere to call it from: the only way
 * to switch this device off was to take its power away with the card mounted.
 *
 * WHAT THE MOCKUP DECIDED, and why each one is not arbitrary:
 *
 *   TWO ROWS, NO "CANCEL". os_modal closes on a tap outside, and that is its
 *   only exit in every other sheet in this OS. A row repeating what the scrim
 *   already does spends 96 px saying nothing.
 *
 *   THE CONFIRMATION IS IN THE ROW. UI-DESIGN §14: there is exactly ONE
 *   confirmation dialog in this OS and the other five destructive actions go
 *   through os_swipe, where the deliberate second tap IS the confirmation. A
 *   swipe cannot live in a sheet that already closes on gestures, so the row
 *   arms and asks for a second tap — the same idea without a new component.
 *   It disarms itself after ARM_MS so a sheet left open is not a sheet left
 *   with the power-off loaded.
 *
 *   THE PROGRESS SCREEN NAMES THE CARD. "Desmontando la tarjeta" is not
 *   decoration: that is precisely the moment nobody should pull the cable, and
 *   it is the difference between waiting two seconds and thinking it has hung.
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
