/* The original control centre remains the V1 translation unit. */
#define os_ctrl_build os_ctrl_base_build
#include "os_ctrl.c"
#undef os_ctrl_build
#include "os_volume.h"
void os_ctrl_build(lv_obj_t *parent)
{
    os_ctrl_base_build(parent);
    if (!os_volume_supported()) return;
    /* The final make_slider row is volume: icon first, slider second.
     * This seam is exercised by the simulator's volume suite. */
    lv_obj_t *box = lv_obj_get_child(parent, -1);
    lv_obj_t *row = lv_obj_get_child(box, -1);
    lv_obj_t *slider = lv_obj_get_child(row, 1);
    if (lv_obj_check_type(slider, &lv_slider_class)) os_volume_bind_control(slider);
}
