idf_component_register(
    SRCS "os_slider.c"
    INCLUDE_DIRS "include"
    REQUIRES lvgl__lvgl
    PRIV_REQUIRES os_box os_metrics os_palette
)
