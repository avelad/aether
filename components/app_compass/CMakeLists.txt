idf_component_register(
    SRCS "app_compass.c"
    INCLUDE_DIRS "include"
    REQUIRES lvgl__lvgl os_core board nvs_flash esp_timer
)
