idf_component_register(
    SRCS "app_stopwatch.c"
    INCLUDE_DIRS "include"
    REQUIRES assets chrono esp_timer lvgl__lvgl os_core os_haptic os_i18n
)
