idf_component_register(
    SRCS "os_busy.c"
    INCLUDE_DIRS "include"
    REQUIRES assets lvgl__lvgl os_power os_ui
)
