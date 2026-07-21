/*
 * os_ctrl — the quick controls at the top of the notification shade (the Android
 * combined control center): a 3-state ringer, rotation lock, Remote ID / Meshtastic
 * background toggles, and brightness + volume sliders. The shell installs this as
 * the shade's header builder.
 */
#pragma once

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Build the quick-control widgets into `parent` (the shade panel). */
void os_ctrl_build(lv_obj_t *parent);

#ifdef __cplusplus
}
#endif
