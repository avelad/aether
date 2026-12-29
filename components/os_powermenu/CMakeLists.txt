idf_component_register(
    SRCS "os_powermenu.c"
    INCLUDE_DIRS "include"
    REQUIRES os_palette assets lvgl__lvgl board os_busy os_core os_haptic os_i18n os_metrics os_modal os_ui
    PRIV_REQUIRES os_label
)

# String tables from i18n/<PREFIX>/*.json, regenerated on every build.
include("${CMAKE_SOURCE_DIR}/cmake/aether_i18n.cmake")
aether_i18n_generate(${COMPONENT_LIB})
