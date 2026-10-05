idf_component_register(
    SRCS "os_notify.c"
    INCLUDE_DIRS "include"
    REQUIRES assets lvgl__lvgl os_ui os_audio os_haptic os_power
)

