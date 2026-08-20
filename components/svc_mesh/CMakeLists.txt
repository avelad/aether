idf_component_register(
    SRCS "svc_mesh.c"
    INCLUDE_DIRS "include"
    REQUIRES meshtastic board os_svc esp_timer
)
