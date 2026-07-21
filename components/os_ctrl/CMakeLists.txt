idf_component_register(
    SRCS "os_ctrl.c"
    INCLUDE_DIRS "include"
    REQUIRES lvgl__lvgl os_power os_ui os_audio os_i18n svc_gnss nvs_flash
)
