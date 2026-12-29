idf_component_register(
    SRCS "app_level.c"
    INCLUDE_DIRS "include"
    REQUIRES os_palette assets lvgl__lvgl os_core os_haptic os_i18n nvs_flash esp_timer os_power svc_motion
    PRIV_REQUIRES os_ui os_box os_label
)

# String tables from i18n/<PREFIX>/*.json, regenerated on every build.
include("${CMAKE_SOURCE_DIR}/cmake/aether_i18n.cmake")
aether_i18n_generate(${COMPONENT_LIB})
