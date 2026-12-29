idf_component_register(
    SRCS "app_timer.c"
    INCLUDE_DIRS "include"
    REQUIRES os_palette os_fmt os_metrics assets chrono lvgl__lvgl os_core os_haptic os_i18n os_ui os_ring os_time svc_timer
    PRIV_REQUIRES os_button os_words os_label os_box
)

# String tables from i18n/<PREFIX>/*.json, regenerated on every build.
include("${CMAKE_SOURCE_DIR}/cmake/aether_i18n.cmake")
aether_i18n_generate(${COMPONENT_LIB})
