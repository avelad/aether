idf_component_register(
    SRCS "app_walkie.c" "walkie_radio.c"
    INCLUDE_DIRS "include"
    REQUIRES assets lvgl__lvgl nvs_flash os_audio os_core os_haptic os_i18n os_metrics os_modal os_power os_ui board walkie_engine esp_timer
)

# String tables from i18n/<PREFIX>/*.json, regenerated on every build.
include("${CMAKE_SOURCE_DIR}/cmake/aether_i18n.cmake")
aether_i18n_generate(${COMPONENT_LIB})
