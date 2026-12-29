idf_component_register(
    SRCS "app_subghz.c" "subghz_workbench.c" "subghz_detection.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES os_field os_item os_slider os_switch os_button os_words os_box
    REQUIRES os_label os_confirm os_loading os_chips os_tabs os_palette os_fmt os_signal assets lvgl__lvgl os_core os_i18n os_haptic os_swipe os_empty
             os_metrics os_modal os_input os_power board flipper_subghz subghz_library
)

# String tables from i18n/<PREFIX>/*.json, regenerated on every build.
include("${CMAKE_SOURCE_DIR}/cmake/aether_i18n.cmake")
aether_i18n_generate(${COMPONENT_LIB})
