idf_component_register(
    SRCS "os_empty.c"
    INCLUDE_DIRS "include"
    REQUIRES lvgl__lvgl
    PRIV_REQUIRES os_label assets os_palette
)
