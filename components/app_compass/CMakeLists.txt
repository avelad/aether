idf_component_register(
    SRCS "app_compass.c"
    INCLUDE_DIRS "include"
    REQUIRES svc_gnss assets lvgl__lvgl os_core os_i18n board nvs_flash esp_timer
)
