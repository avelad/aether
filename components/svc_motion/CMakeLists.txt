idf_component_register(
    SRCS "magcal.c" "mag_fusion.c" "svc_motion.c"
    INCLUDE_DIRS "include"
    REQUIRES board os_power nvs_flash esp_timer
)
