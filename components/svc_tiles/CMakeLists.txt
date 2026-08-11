idf_component_register(
    SRCS "svc_tiles.c"
    INCLUDE_DIRS "include"
    REQUIRES os_storage board svc_net esp_http_client esp-tls nvs_flash
)
