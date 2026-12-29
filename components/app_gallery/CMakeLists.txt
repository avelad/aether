idf_component_register(
    SRCS "app_gallery.c" "gallery_image.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES os_box os_button os_words
    REQUIRES os_label os_confirm os_loading os_palette os_chips os_fmt os_text os_metrics os_dirwalk codes os_codeinfo os_modal os_ui assets lvgl__lvgl os_core os_empty os_i18n os_list board image_decode esp_timer
)

# String tables from i18n/<PREFIX>/*.json, regenerated on every build.
include("${CMAKE_SOURCE_DIR}/cmake/aether_i18n.cmake")
aether_i18n_generate(${COMPONENT_LIB})
