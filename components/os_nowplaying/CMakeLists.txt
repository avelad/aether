idf_component_register(
    SRCS "os_nowplaying.c"
    INCLUDE_DIRS "include"
    REQUIRES os_label assets lvgl__lvgl os_ui os_metrics os_notify os_lock image_decode
    PRIV_REQUIRES os_button os_box
)
