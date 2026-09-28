idf_component_register(
    SRCS "app_launcher.c"
    INCLUDE_DIRS "include"
    REQUIRES os_modal os_svc os_haptic assets lvgl__lvgl os_core os_ui os_time os_i18n board svc_gnss svc_net nvs_flash
)
