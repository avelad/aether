idf_component_register(
    SRCS "os_audio.c"
    INCLUDE_DIRS "include"
    REQUIRES board nvs_flash os_ui
)
