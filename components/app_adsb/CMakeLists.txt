idf_component_register(
    SRCS "app_adsb.c"
    INCLUDE_DIRS "include"
    REQUIRES os_power os_empty os_metrics os_svc app_maps assets lvgl__lvgl os_core
             os_haptic os_i18n svc_adsb svc_gnss adsb board
)

# String tables from i18n/<PREFIX>/*.json, regenerated on every build.
include("${CMAKE_SOURCE_DIR}/cmake/aether_i18n.cmake")
aether_i18n_generate(${COMPONENT_LIB})
