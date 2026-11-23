/* Expose the semantic volume mirror without changing V1's translation unit. */
#define app_settings_register app_settings_base_register
#include "app_settings.c" // NOLINT(bugprone-suspicious-include): this file is that unit, renamed
#undef app_settings_register
#include "os_volume.h"
lv_obj_t *os_volume_settings_control(void)
{
    for (int i = 0; i < s_mirror_n; ++i) {
        if (s_mirror[i].kind == MIRROR_SLIDER && s_mirror[i].read == rd_volume) {
            return s_mirror[i].obj;
        }
    }
    return NULL;
}

static bool volume_navigation_visible(void)
{
    const char *app = os_app_current();
    return app && strcmp(app, "launcher") != 0 && !os_lock_is_locked();
}

void app_settings_register(void)
{
    app_settings_base_register();
    if (os_volume_supported()) {
        os_volume_set_ui_readers(
            os_power_screen_is_on, os_lock_is_locked, os_volume_settings_control, volume_navigation_visible);
    }
}
