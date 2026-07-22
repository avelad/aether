idf_component_register(
    SRCS "app_calendar.c"
    INCLUDE_DIRS "include"
    REQUIRES assets cal_dates lvgl__lvgl os_core os_haptic os_i18n os_time
)
