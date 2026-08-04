idf_component_register(
    SRCS "os_codeview.c"
    INCLUDE_DIRS "include"
    REQUIRES codes lvgl__lvgl os_core os_i18n os_power board
)
