idf_component_register(
    SRCS "os_haptic.c"
    INCLUDE_DIRS "include"
    REQUIRES board os_audio nvs_flash
)
