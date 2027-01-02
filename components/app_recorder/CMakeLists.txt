idf_component_register(
    SRCS "app_recorder.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES os_box os_item os_button os_words
    REQUIRES os_label os_palette os_power os_storage os_swipe assets lvgl__lvgl os_core os_empty os_i18n os_time os_ui board
)

# String tables from i18n/<PREFIX>/*.json, regenerated on every build.
include("${CMAKE_SOURCE_DIR}/cmake/aether_i18n.cmake")
aether_i18n_generate(${COMPONENT_LIB})
