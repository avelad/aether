idf_component_register(
    SRCS "app_launcher.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES os_box os_words
    REQUIRES os_label os_palette os_modal os_svc os_haptic assets lvgl__lvgl os_core os_ui os_time os_i18n board svc_gnss svc_net nvs_flash
)

# String tables from i18n/<PREFIX>/*.json, regenerated on every build.
include("${CMAKE_SOURCE_DIR}/cmake/aether_i18n.cmake")
aether_i18n_generate(${COMPONENT_LIB})
