/* The original control centre remains the V1 translation unit. */
#define os_ctrl_build os_ctrl_base_build
#include "os_ctrl.c"
#undef os_ctrl_build
#include "os_volume.h"
void os_ctrl_build(lv_obj_t *parent)
{
    os_ctrl_base_build(parent);
    if (!os_volume_supported()) return;
    /* V2/AIR use their physical keys and lateral volume panel. Remove the
     * whole volume row so brightness and any media card close the gap. */
    lv_obj_t *box = lv_obj_get_child(parent, -1);
    for (int i = (int)lv_obj_get_child_count(box) - 1; i >= 0; i--) {
        lv_obj_t *row = lv_obj_get_child(box, i);
        if (lv_obj_get_child_count(row) < 2) continue;
        lv_obj_t *slider = lv_obj_get_child(row, 1);
        if (lv_obj_check_type(slider, &lv_slider_class)) {
            lv_obj_delete(row);
            break;
        }
    }
    os_volume_bind_shade(box);
}
