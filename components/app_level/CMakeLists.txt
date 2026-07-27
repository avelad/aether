idf_component_register(
    SRCS "app_level.c"
    INCLUDE_DIRS "include"
    REQUIRES assets lvgl__lvgl os_core os_haptic os_i18n board nvs_flash esp_timer
)
