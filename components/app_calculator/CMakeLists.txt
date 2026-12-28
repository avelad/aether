idf_component_register(
    SRCS "app_calculator.c"
    INCLUDE_DIRS "include"
    REQUIRES os_chips os_palette os_fmt os_metrics os_modal os_empty conv_engine assets calc_engine lvgl__lvgl os_core os_haptic os_i18n os_input board nvs_flash
    PRIV_REQUIRES os_button os_label os_box
)

# String tables from i18n/<PREFIX>/*.json, regenerated on every build.
include("${CMAKE_SOURCE_DIR}/cmake/aether_i18n.cmake")
aether_i18n_generate(${COMPONENT_LIB})
