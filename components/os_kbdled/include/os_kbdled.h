/*
 * os_kbdled — the keyboard accessory's three indicator LEDs, run by the OS.
 *
 *   RADIO (default)  green  = NFC, red = Sub-GHz, orange = 2.4 GHz.
 *                    Solid while the chip listens, a short wink when it hears
 *                    something (a tag, a decoded signal), a 5 Hz blink while
 *                    it transmits.
 *   KEYS             green  = Caps Lock, red = Fn held, orange = Alt held.
 *   OFF
 *
 * All three go dark while the screen is off, like the keyboard backlight: a lit
 * LED on a sleeping device is only a battery drain.
 *
 * ITS OWN TASK, NOT THE LVGL ONE. The LEDs sit on the XL9555, on the bit-banged
 * I2C bus the key matrix and the CC1101's antenna switch also use; a write can
 * wait behind either. It writes only when the answer changes, and backs off
 * after a failed write rather than hammering a bus somebody else is holding.
 *
 * The mode persists in NVS ("kbdled"/"mode").
 */
#pragma once

#include "os_kbdled_policy.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Load the mode and start the task. Call once, after os_power_init(). Safe on a
 * board with no accessory: the task finds nothing attached and writes nothing. */
void os_kbdled_init(void);

void             os_kbdled_set_mode(os_kbdled_mode_t mode);   /* persists */
os_kbdled_mode_t os_kbdled_mode(void);

#ifdef __cplusplus
}
#endif
