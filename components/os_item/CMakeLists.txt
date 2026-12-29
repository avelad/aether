idf_component_register(
    SRCS "os_item.c"
    INCLUDE_DIRS "include"
    REQUIRES lvgl__lvgl
    PRIV_REQUIRES assets os_box os_label os_metrics os_palette os_swipe
)
