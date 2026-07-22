idf_component_register(
    SRCS "app_timer.c"
    INCLUDE_DIRS "include"
    REQUIRES assets chrono lvgl__lvgl os_core os_haptic os_i18n os_time svc_timer
)
