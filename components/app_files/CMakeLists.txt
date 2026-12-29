idf_component_register(
    SRCS "app_files.c" "files_worker.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES os_field os_item os_button os_words os_box
    REQUIRES os_label os_confirm os_loading os_palette os_chips os_fmt file_ops os_text os_dirwalk os_metrics os_storage os_input os_modal os_empty
             assets lvgl__lvgl os_core os_i18n os_list os_ui board image_decode app_music app_gallery
)

# String tables from i18n/<PREFIX>/*.json, regenerated on every build.
include("${CMAKE_SOURCE_DIR}/cmake/aether_i18n.cmake")
aether_i18n_generate(${COMPONENT_LIB})
