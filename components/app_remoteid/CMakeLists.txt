idf_component_register(
    SRCS "app_remoteid.c"
    INCLUDE_DIRS "include"
    REQUIRES os_notify app_maps assets lvgl__lvgl os_core os_haptic os_i18n svc_scan rid_table odid
)
