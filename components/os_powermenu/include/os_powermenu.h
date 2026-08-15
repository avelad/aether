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

#ifdef __cplusplus
}
#endif
