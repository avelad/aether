idf_component_register(
    SRCS "app_stopwatch.c"
    INCLUDE_DIRS "include"
    REQUIRES os_palette os_fmt os_power os_metrics assets chrono esp_timer lvgl__lvgl os_core os_haptic os_i18n
    PRIV_REQUIRES os_button os_words os_box os_label
)

# String tables from i18n/<PREFIX>/*.json, regenerated on every build.
include("${CMAKE_SOURCE_DIR}/cmake/aether_i18n.cmake")
aether_i18n_generate(${COMPONENT_LIB})
