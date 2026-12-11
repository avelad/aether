idf_component_register(
    SRCS "app_store.c"
    INCLUDE_DIRS "include"
    REQUIRES assets lvgl__lvgl os_core os_i18n os_metrics os_empty os_modal os_ui
    PRIV_REQUIRES os_appload os_fetch store_catalog image_decode
)

# String tables from i18n/<PREFIX>/*.json, regenerated on every build.
include("${CMAKE_SOURCE_DIR}/cmake/aether_i18n.cmake")
aether_i18n_generate(${COMPONENT_LIB})
