idf_component_register(
    SRCS "os_swipe.c"
    INCLUDE_DIRS "include"
    REQUIRES os_palette assets lvgl__lvgl os_ui os_haptic os_metrics
)
