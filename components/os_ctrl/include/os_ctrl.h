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

/* Stable IDs: stored independently of hardware availability and visual order. */
typedef enum {
    OS_CTRL_WIFI,
    OS_CTRL_BT,
    OS_CTRL_MESH,
    OS_CTRL_GNSS,
    OS_CTRL_TRAFFIC,
    OS_CTRL_SOUND,
    OS_CTRL_AIRPLANE,
    OS_CTRL_ROTATE,
    OS_CTRL_SCREENSHOT,
    OS_CTRL_COUNT
} os_ctrl_item_t;
typedef enum {
    OS_CTRL_BRIGHTNESS,
    OS_CTRL_VOLUME,
    OS_CTRL_MEDIA,
    OS_CTRL_BLOCK_COUNT
} os_ctrl_block_t;
typedef struct {
    uint8_t order[OS_CTRL_COUNT];
    uint16_t visible;
    uint8_t blocks;
} os_ctrl_layout_t;

/* LVGL-task API. Mutations return false on storage failure and keep the
 * current layout intact. Hiding a tile never changes the service it controls. */
const os_ctrl_layout_t *os_ctrl_layout(void);
bool os_ctrl_set_visible(os_ctrl_item_t item, bool visible);
bool os_ctrl_move(os_ctrl_item_t item, int position);
bool os_ctrl_set_block(os_ctrl_block_t block, bool visible);
bool os_ctrl_reset_layout(void);
const char *os_ctrl_item_name(os_ctrl_item_t item);
const char *os_ctrl_item_icon(os_ctrl_item_t item);
bool os_ctrl_item_available(os_ctrl_item_t item);
bool os_ctrl_block_available(os_ctrl_block_t block);

/* Once a second from the status bar's tick, on the LVGL task: tells the user,
 * with one notification, when the LR2021 is lent and Meshtastic or the ADS-B
 * receiver pauses for it, and takes the notification back when they resume. */
void os_ctrl_chip_tick(void);

#ifdef __cplusplus
}
#endif
