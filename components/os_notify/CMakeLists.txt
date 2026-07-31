idf_component_register(
    SRCS "os_notify.c"
    INCLUDE_DIRS "include"
    REQUIRES assets lvgl__lvgl os_ui os_i18n os_haptic
)

# String tables from i18n/<PREFIX>/*.json, regenerated on every build.
include("${CMAKE_SOURCE_DIR}/cmake/aether_i18n.cmake")
aether_i18n_generate(${COMPONENT_LIB})
