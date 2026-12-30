idf_component_register(
    SRCS "svc_adsb.c" "svc_adsb_db.c"
    INCLUDE_DIRS "include"
    REQUIRES adsb board os_svc svc_gnss svc_net esp_http_client esp-tls mbedtls esp_rom os_storage
)
