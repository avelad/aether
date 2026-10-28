idf_component_register(
    SRCS "os_screenshot.c"
    INCLUDE_DIRS "include"
    REQUIRES os_storage board lvgl__lvgl os_i18n os_notify
)

# String tables from i18n/<PREFIX>/*.json, regenerated on every build.
include("${CMAKE_SOURCE_DIR}/cmake/aether_i18n.cmake")
aether_i18n_generate(${COMPONENT_LIB})
