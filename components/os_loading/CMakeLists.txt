idf_component_register(
    SRCS "os_loading.c"
    INCLUDE_DIRS "include"
    REQUIRES lvgl__lvgl
    PRIV_REQUIRES os_label os_box assets os_fmt os_palette
)
