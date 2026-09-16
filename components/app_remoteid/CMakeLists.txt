idf_component_register(
    SRCS "app_remoteid.c"
    INCLUDE_DIRS "include"
    REQUIRES os_power os_empty os_notify os_metrics app_maps assets lvgl__lvgl os_core os_haptic os_i18n svc_scan rid_table odid
)

# String tables from i18n/<PREFIX>/*.json, regenerated on every build.
include("${CMAKE_SOURCE_DIR}/cmake/aether_i18n.cmake")
aether_i18n_generate(${COMPONENT_LIB})
