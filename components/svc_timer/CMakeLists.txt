idf_component_register(
    SRCS "svc_timer.c"
    INCLUDE_DIRS "include"
    REQUIRES esp_timer os_ring
)
