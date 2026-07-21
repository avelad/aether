idf_component_register(
    SRCS "os_notify.c"
    INCLUDE_DIRS "include"
    REQUIRES lvgl__lvgl os_ui os_haptic
)
