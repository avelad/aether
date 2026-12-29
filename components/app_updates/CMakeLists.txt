idf_component_register(
    SRCS "app_updates.c"
    INCLUDE_DIRS "include"
    REQUIRES os_label os_loading os_chips os_palette esp_timer os_fmt assets lvgl__lvgl os_core os_i18n os_modal os_metrics os_time os_update fw_image board
    PRIV_REQUIRES os_item os_switch os_button os_words os_box
)

# String tables from i18n/<PREFIX>/*.json, regenerated on every build.
include("${CMAKE_SOURCE_DIR}/cmake/aether_i18n.cmake")
aether_i18n_generate(${COMPONENT_LIB})
