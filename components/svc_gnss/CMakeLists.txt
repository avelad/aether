idf_component_register(
    SRCS "gnss_parser.c" "svc_gnss.c"
    INCLUDE_DIRS "include"
    REQUIRES board os_time nvs_flash esp_timer
)
