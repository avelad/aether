#pragma once
#include <stdbool.h>
#include "lvgl.h"
/* V2/AIR only. LVGL owns the controls; lower-priority workers poll GPIOs,
 * apply hardware volume and save after five unchanged seconds. */
bool os_volume_supported(void);
void os_volume_init(int initial, bool (*persist)(int));
int os_volume_value(void);
void os_volume_set(int percent);
void os_volume_bind_control(lv_obj_t *slider);
bool os_volume_panel_visible(void);
/* Settings already depends on power and lock; registering readers avoids an
 * audio -> volume -> shell -> control-centre -> audio dependency cycle. */
void os_volume_set_ui_readers(bool (*screen_on)(void), bool (*locked)(void),
                              lv_obj_t *(*settings_control)(void),
                              bool (*navigation_visible)(void));
/* Variant UI adapters preserve the original V1 translation units. */
lv_obj_t *os_volume_settings_control(void);
