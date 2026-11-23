/* V2/AIR expose volume through the physical keys and lateral panel. */
#define OS_CTRL_VOLUME_KEYS 1
#define os_ctrl_build       os_ctrl_base_build
#include "os_ctrl.c" // NOLINT(bugprone-suspicious-include): this file is that unit, renamed
#undef os_ctrl_build
void os_ctrl_build(lv_obj_t *parent)
{
    os_ctrl_base_build(parent);
    if (os_volume_supported()) {
        os_volume_bind_shade(lv_obj_get_child(parent, -1));
    }
}
