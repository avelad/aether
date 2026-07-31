idf_component_register(
    SRCS "app_ble.c"
    INCLUDE_DIRS "include"
    REQUIRES os_notify assets lvgl__lvgl os_core os_haptic os_i18n svc_scan scan_metrics scan_table ble_adv
)
