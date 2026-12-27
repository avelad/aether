idf_component_register(
    SRCS "os_ui.c" "os_ui_label.c" "os_ui_touch.c" "os_glyph.c"
    INCLUDE_DIRS "include"
    REQUIRES os_palette lvgl__lvgl board esp_lcd esp_timer nvs_flash assets emoji
)
