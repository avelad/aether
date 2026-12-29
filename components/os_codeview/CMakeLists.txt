idf_component_register(
    SRCS "os_codeview.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES os_box
    REQUIRES os_palette codes lvgl__lvgl os_core os_i18n os_power board
)

# String tables from i18n/<PREFIX>/*.json, regenerated on every build.
include("${CMAKE_SOURCE_DIR}/cmake/aether_i18n.cmake")
aether_i18n_generate(${COMPONENT_LIB})
