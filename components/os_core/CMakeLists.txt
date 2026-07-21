idf_component_register(
    SRCS "os_core.c"
    INCLUDE_DIRS "include"
    REQUIRES lvgl__lvgl os_ui os_notify os_input os_ctrl os_time board svc_gnss nvs_flash
)
