idf_component_register(
    SRCS "app_calculator.c"
    INCLUDE_DIRS "include"
    REQUIRES conv_engine assets calc_engine lvgl__lvgl os_core os_haptic os_i18n nvs_flash
)
