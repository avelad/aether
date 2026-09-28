idf_component_register(
    SRCS "os_list.c"
    INCLUDE_DIRS "include"
    REQUIRES lvgl__lvgl os_i18n os_metrics os_ui
)
