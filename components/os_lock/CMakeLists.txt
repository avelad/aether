idf_component_register(
    SRCS "os_lock.c"
    INCLUDE_DIRS "include"
    REQUIRES assets lvgl__lvgl os_ui os_power os_setup os_i18n os_time nvs_flash
)
