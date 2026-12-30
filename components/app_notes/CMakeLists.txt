idf_component_register(
    SRCS "app_notes.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES os_notice os_field os_item os_button os_box os_words
    REQUIRES os_copy os_confirm os_label os_palette os_metrics os_empty os_modal os_storage os_codeview os_swipe assets board lvgl__lvgl os_clipboard os_core os_haptic os_i18n
             os_input os_list os_text os_time
)

# String tables from i18n/<PREFIX>/*.json, regenerated on every build.
include("${CMAKE_SOURCE_DIR}/cmake/aether_i18n.cmake")
aether_i18n_generate(${COMPONENT_LIB})
