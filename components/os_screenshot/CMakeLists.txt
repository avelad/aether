idf_component_register(
    SRCS "os_screenshot.c"
    INCLUDE_DIRS "include"
    REQUIRES board lvgl__lvgl os_i18n os_notify
)
