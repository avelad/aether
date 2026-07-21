idf_component_register(
    SRCS "app_settings.c"
    INCLUDE_DIRS "include"
    REQUIRES lvgl__lvgl os_core os_power os_ui os_i18n os_input os_lock svc_net app_launcher board
)
