idf_component_register(
    SRCS "app_camera.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES os_button os_words
    REQUIRES os_palette os_power os_metrics os_storage assets lvgl__lvgl os_core os_i18n os_time app_gallery board os_ui
             codes os_codeinfo
)

# String tables from i18n/<PREFIX>/*.json, regenerated on every build.
include("${CMAKE_SOURCE_DIR}/cmake/aether_i18n.cmake")
aether_i18n_generate(${COMPONENT_LIB})
