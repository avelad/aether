idf_component_register(
    SRCS "os_screenshot.c"
    INCLUDE_DIRS "include"
    REQUIRES os_storage board lvgl__lvgl os_i18n os_notify
)
