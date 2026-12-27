idf_component_register(
    SRCS "os_busy.c"
    INCLUDE_DIRS "include"
    REQUIRES os_label os_fmt os_palette assets lvgl__lvgl os_power os_ui
)
