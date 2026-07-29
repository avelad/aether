idf_component_register(
    SRCS "app_maps.c"
    INCLUDE_DIRS "include"
    REQUIRES svc_scan rid_table odid maptile assets lvgl__lvgl os_core os_haptic os_i18n svc_gnss svc_tiles board
)
