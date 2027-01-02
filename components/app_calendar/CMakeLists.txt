idf_component_register(
    SRCS "app_calendar.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES os_dropdown os_field os_item os_notice os_chips os_switch os_button os_box os_words
    REQUIRES os_notify os_confirm os_label os_palette os_metrics assets cal_dates lvgl__lvgl os_core os_ui os_i18n os_time svc_calendar ical os_input board
)

# String tables from i18n/<PREFIX>/*.json, regenerated on every build.
include("${CMAKE_SOURCE_DIR}/cmake/aether_i18n.cmake")
aether_i18n_generate(${COMPONENT_LIB})
