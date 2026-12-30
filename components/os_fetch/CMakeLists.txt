idf_component_register(
    SRCS "os_fetch.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES mbedtls esp_http_client svc_net os_storage
)
