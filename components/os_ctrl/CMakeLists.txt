idf_component_register(
    SRCS "os_ctrl.c"
    INCLUDE_DIRS "include"
    REQUIRES assets os_screenshot lvgl__lvgl os_power os_ui os_audio os_i18n os_nowplaying os_svc svc_gnss nvs_flash
)

# String tables from i18n/<PREFIX>/*.json, regenerated on every build.
include("${CMAKE_SOURCE_DIR}/cmake/aether_i18n.cmake")
aether_i18n_generate(${COMPONENT_LIB})
