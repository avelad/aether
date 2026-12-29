idf_component_register(
    SRCS "os_words.c"
    INCLUDE_DIRS "include"
    REQUIRES os_i18n
)

# String tables from i18n/<PREFIX>/*.json, regenerated on every build.
include("${CMAKE_SOURCE_DIR}/cmake/aether_i18n.cmake")
aether_i18n_generate(${COMPONENT_LIB})
