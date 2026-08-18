idf_component_register(
    SRCS "app_compass.c"
    INCLUDE_DIRS "include"
    REQUIRES os_metrics svc_gnss assets lvgl__lvgl os_core os_i18n board nvs_flash esp_timer os_magcal os_power
)

# String tables from i18n/<PREFIX>/*.json, regenerated on every build.
include("${CMAKE_SOURCE_DIR}/cmake/aether_i18n.cmake")
aether_i18n_generate(${COMPONENT_LIB})
