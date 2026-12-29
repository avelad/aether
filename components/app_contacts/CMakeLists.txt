idf_component_register(
    SRCS "app_contacts.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES os_dropdown os_field os_item os_notice os_button os_words os_box
    REQUIRES os_copy os_label os_palette os_metrics assets lvgl__lvgl os_core os_empty os_i18n os_input os_list os_swipe
             os_store os_storage os_codeview vcard board
)

# String tables from i18n/<PREFIX>/*.json, regenerated on every build.
include("${CMAKE_SOURCE_DIR}/cmake/aether_i18n.cmake")
aether_i18n_generate(${COMPONENT_LIB})
