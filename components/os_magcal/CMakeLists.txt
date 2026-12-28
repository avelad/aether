idf_component_register(
    SRCS "os_magcal.c"
    INCLUDE_DIRS "include"
    REQUIRES os_palette lvgl__lvgl assets os_i18n os_modal os_metrics os_power os_haptic svc_motion esp_timer
)

# String tables from i18n/<PREFIX>/*.json, regenerated on every build.
include("${CMAKE_SOURCE_DIR}/cmake/aether_i18n.cmake")
aether_i18n_generate(${COMPONENT_LIB})
