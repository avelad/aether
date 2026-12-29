idf_component_register(
    SRCS "app_alarms.c"
    INCLUDE_DIRS "include"
    REQUIRES os_confirm os_label os_palette os_metrics svc_alarms alarm_sched assets os_ui lvgl__lvgl os_core os_list os_i18n os_input os_time os_ring os_modal os_empty
    PRIV_REQUIRES os_dropdown os_field os_item os_switch os_button os_words os_box
)

# String tables from i18n/<PREFIX>/*.json, regenerated on every build.
include("${CMAKE_SOURCE_DIR}/cmake/aether_i18n.cmake")
aether_i18n_generate(${COMPONENT_LIB})
