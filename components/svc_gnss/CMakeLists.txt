idf_component_register(
    SRCS "gnss_parser.c" "svc_gnss.c"
    INCLUDE_DIRS "include"
    REQUIRES board nvs_flash esp_timer
)
