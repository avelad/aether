idf_component_register(
    SRCS "os_ring.c" "ring_queue.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "."
    REQUIRES os_label lvgl__lvgl assets os_metrics
    PRIV_REQUIRES os_button os_box os_palette os_audio os_haptic os_nowplaying os_power
)
