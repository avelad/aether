idf_component_register(
    SRCS "os_setup.c"
    INCLUDE_DIRS "include"
    REQUIRES assets lvgl__lvgl os_ui os_input os_i18n nvs_flash
)
