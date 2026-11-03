/*
 * os_ctrl — the quick controls at the top of the notification shade (the Android
 * combined control center): radio, audio and brightness controls. The shell
 * installs this as the shade's header builder.
 */
#pragma once

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Build the quick-control widgets into `parent` (the shade panel). */
void os_ctrl_build(lv_obj_t *parent);

/* Once a second from the status bar's tick, on the LVGL task: tells the user,
 * with one notification, when the LR2021 is lent and Meshtastic or the ADS-B
 * receiver pauses for it, and takes the notification back when they resume. */
void os_ctrl_chip_tick(void);

#ifdef __cplusplus
}
#endif
