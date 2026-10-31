/*
 * os_ctrl — the quick controls at the top of the notification shade (the Android
 * combined control center): radio, audio and brightness controls, plus the
 * foreground app's hardware activity. The shell installs this as
 * the shade's header builder.
 */
#pragma once

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Build the quick-control widgets into `parent` (the shade panel). */
void os_ctrl_build(lv_obj_t *parent);

/* Foreground hardware activity, published on the LVGL task. Strings must stay
 * alive until cleared. The app owns wording and lifetime; the shell owns its
 * status icon and control-centre presentation. NULL clears the activity. */
typedef struct {
    const char *icon;
    const char *name;
    const char *status;
    const char *stop_label;
    void (*stop)(void);
} os_ctrl_activity_t;
void os_ctrl_set_activity(const os_ctrl_activity_t *activity);
const os_ctrl_activity_t *os_ctrl_activity(void);
void os_ctrl_build_activity(lv_obj_t *parent);

#ifdef __cplusplus
}
#endif
