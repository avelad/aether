idf_component_register(
    SRCS "app_meshtastic.c"
    INCLUDE_DIRS "include"
    REQUIRES os_notice os_confirm os_label os_loading os_tabs os_palette os_chips os_fmt os_signal os_codeinfo os_swipe os_metrics app_maps app_settings emoji svc_gnss lvgl__lvgl assets meshtastic svc_mesh os_modal os_core os_i18n os_input os_list os_notify os_time os_ui os_clipboard os_codeview os_lock os_power os_ring esp_timer board
    PRIV_REQUIRES os_copy os_dropdown os_field os_item os_switch os_button os_words os_box
)

# String tables from i18n/<PREFIX>/*.json, regenerated on every build.
include("${CMAKE_SOURCE_DIR}/cmake/aether_i18n.cmake")
aether_i18n_generate(${COMPONENT_LIB})
