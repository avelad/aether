/* Private to os_ui and the simulator's os_ui_sim.c: the multi-touch half of a
 * pointer read callback. */
#pragma once

#include <stdbool.h>
#include "lvgl.h"
#include "board.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Once, on the pointer indev, right after lv_indev_create(). */
void os_ui_touch_init(lv_indev_t *indev);

/* Is os_ui_set_multitouch() on? */
bool os_ui_touch_multitouch(void);

/* Feed the `n` fingers down now (n == 0: none, which also releases any still
 * tracked) to LVGL's gesture recognisers, filling `data`'s gesture fields.
 * Returns whether the POINTER finger is down, with its raw, unrotated
 * coordinates in *x,*y: the caller sets data->point and data->state, after
 * this, since the recognisers write a state of their own. */
bool os_ui_touch_feed(lv_indev_t *indev, lv_indev_data_t *data,
                      const board_touch_point_t *pts, int n, int *x, int *y);

#ifdef __cplusplus
}
#endif
