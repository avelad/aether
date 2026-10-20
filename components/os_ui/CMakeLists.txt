idf_component_register(
    SRCS "os_ui.c" "os_ui_label.c" "os_ui_touch.c"
    INCLUDE_DIRS "include"
    REQUIRES lvgl__lvgl board esp_lcd esp_timer nvs_flash assets emoji
)
