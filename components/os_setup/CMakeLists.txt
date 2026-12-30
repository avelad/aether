idf_component_register(
    SRCS "os_setup.c"
    INCLUDE_DIRS "include"
    REQUIRES os_loading os_palette assets lvgl__lvgl os_ui os_input os_i18n nvs_flash os_magcal os_modal os_metrics os_time os_power board
    PRIV_REQUIRES os_dropdown os_field os_button os_label os_box os_words
)

# String tables from i18n/<PREFIX>/*.json, regenerated on every build.
include("${CMAKE_SOURCE_DIR}/cmake/aether_i18n.cmake")
aether_i18n_generate(${COMPONENT_LIB})
