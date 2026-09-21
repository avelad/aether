idf_component_register(
    SRCS "app_subghz.c"
    INCLUDE_DIRS "include"
    REQUIRES assets lvgl__lvgl os_core os_i18n os_haptic os_swipe os_empty
             os_metrics os_modal board
)

# String tables from i18n/<PREFIX>/*.json, regenerated on every build.
include("${CMAKE_SOURCE_DIR}/cmake/aether_i18n.cmake")
aether_i18n_generate(${COMPONENT_LIB})
