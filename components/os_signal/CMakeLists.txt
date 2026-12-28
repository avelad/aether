idf_component_register(
    SRCS "os_signal.c"
    INCLUDE_DIRS "include"
    REQUIRES lvgl__lvgl
    PRIV_REQUIRES os_box os_palette assets os_fmt
)
