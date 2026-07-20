idf_component_register(
    SRCS "app_launcher.c"
    INCLUDE_DIRS "include"
    REQUIRES lvgl__lvgl os_core nvs_flash
)
