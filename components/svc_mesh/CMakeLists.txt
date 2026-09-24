idf_component_register(
    SRCS "svc_mesh.c"
    INCLUDE_DIRS "include"
    REQUIRES meshtastic board svc_gnss os_notify os_svc os_i18n nvs_flash esp_timer
)
