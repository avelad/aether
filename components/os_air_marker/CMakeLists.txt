idf_component_register(
    SRCS "os_air_marker.c"
    INCLUDE_DIRS "include"
    REQUIRES adsb lvgl__lvgl rid_table svc_air
)
