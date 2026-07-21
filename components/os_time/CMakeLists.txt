idf_component_register(
    SRCS "os_time.c"
    INCLUDE_DIRS "include"
    REQUIRES os_i18n board nvs_flash
)
