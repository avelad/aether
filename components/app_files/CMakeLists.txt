idf_component_register(
    SRCS "app_files.c"
    INCLUDE_DIRS "include"
    REQUIRES os_text os_dirwalk os_swipe assets lvgl__lvgl os_core os_i18n os_list board image_decode
)

# String tables from i18n/<PREFIX>/*.json, regenerated on every build.
include("${CMAKE_SOURCE_DIR}/cmake/aether_i18n.cmake")
aether_i18n_generate(${COMPONENT_LIB})
