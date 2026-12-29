idf_component_register(
    SRCS "app_compass.c"
    INCLUDE_DIRS "include"
    REQUIRES os_palette os_metrics svc_gnss svc_motion assets lvgl__lvgl os_core os_fmt os_i18n os_power os_ui
    PRIV_REQUIRES os_box os_label
)

# String tables from i18n/<PREFIX>/*.json, regenerated on every build.
include("${CMAKE_SOURCE_DIR}/cmake/aether_i18n.cmake")
aether_i18n_generate(${COMPONENT_LIB})
