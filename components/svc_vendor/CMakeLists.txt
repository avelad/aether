idf_component_register(
    SRCS "svc_vendor.c"
    INCLUDE_DIRS "include"
    REQUIRES vendor_db os_storage fatfs svc_net esp_http_client esp-tls mbedtls
)
