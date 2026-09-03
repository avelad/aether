idf_component_register(
    SRCS "magcal.c" "mag_heading.c" "os_magcal.c"
    INCLUDE_DIRS "include"
    REQUIRES lvgl__lvgl assets os_i18n os_modal os_metrics os_power board nvs_flash esp_timer
)

# String tables from i18n/<PREFIX>/*.json, regenerated on every build.
include("${CMAKE_SOURCE_DIR}/cmake/aether_i18n.cmake")
aether_i18n_generate(${COMPONENT_LIB})
