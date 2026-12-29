idf_component_register(
    SRCS "os_box.c"
    INCLUDE_DIRS "include"
    REQUIRES lvgl__lvgl
    PRIV_REQUIRES os_copy assets os_label os_metrics os_palette
)
