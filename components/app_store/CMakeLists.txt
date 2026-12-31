idf_component_register(
    SRCS "app_store.c"
    INCLUDE_DIRS "include"
    REQUIRES os_label os_confirm os_loading os_fmt assets lvgl__lvgl os_core os_i18n os_metrics os_empty os_modal os_ui
    PRIV_REQUIRES board os_item os_button os_words os_box os_tabs os_palette esp_timer os_chips os_appload os_fetch store_catalog image_decode
)

# String tables from i18n/<PREFIX>/*.json, regenerated on every build.
include("${CMAKE_SOURCE_DIR}/cmake/aether_i18n.cmake")
aether_i18n_generate(${COMPONENT_LIB})
