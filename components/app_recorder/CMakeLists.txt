idf_component_register(
    SRCS "app_recorder.c"
    INCLUDE_DIRS "include"
    REQUIRES os_swipe assets lvgl__lvgl os_core os_i18n os_time board
)
