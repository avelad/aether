idf_component_register(
    SRCS "app_main.c"
    INCLUDE_DIRS "."
    REQUIRES board os_ui os_core nvs_flash app_launcher app_compass
)
