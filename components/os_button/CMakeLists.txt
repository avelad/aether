idf_component_register(
    SRCS "os_button.c"
    INCLUDE_DIRS "include"
    REQUIRES lvgl__lvgl
    PRIV_REQUIRES assets os_box os_metrics os_palette
)
