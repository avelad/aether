idf_component_register(
    SRCS "os_input.c"
    INCLUDE_DIRS "include"
    REQUIRES os_palette assets lvgl__lvgl os_i18n os_haptic emoji os_ui os_power os_text board nvs_flash
)
