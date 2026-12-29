idf_component_register(
    SRCS "os_haptic.c"
    INCLUDE_DIRS "include"
    REQUIRES board os_audio os_ui nvs_flash lvgl__lvgl
)
