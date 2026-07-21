idf_component_register(
    SRCS "app_gpsinfo.c"
    INCLUDE_DIRS "include"
    REQUIRES lvgl__lvgl os_core os_i18n os_list svc_gnss board
)
