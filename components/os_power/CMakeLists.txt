idf_component_register(
    SRCS "os_power.c"
    INCLUDE_DIRS "include"
    REQUIRES lvgl__lvgl os_ui board esp_timer nvs_flash
)
