idf_component_register(
    SRCS "app_camera.c"
    INCLUDE_DIRS "include"
    REQUIRES assets lvgl__lvgl os_core os_i18n os_time app_gallery board
)
