idf_component_register(
    SRCS "os_lock.c"
    INCLUDE_DIRS "include"
    REQUIRES os_palette assets lvgl__lvgl os_metrics os_ui os_input board os_power os_setup os_i18n os_notify os_nowplaying os_time nvs_flash
    PRIV_REQUIRES os_button os_box
)

# String tables from i18n/<PREFIX>/*.json, regenerated on every build.
include("${CMAKE_SOURCE_DIR}/cmake/aether_i18n.cmake")
aether_i18n_generate(${COMPONENT_LIB})
