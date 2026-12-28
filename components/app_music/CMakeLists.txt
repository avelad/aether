idf_component_register(
    SRCS "app_music.c"
    INCLUDE_DIRS "include"
    REQUIRES os_loading os_label os_fmt os_text os_metrics os_dirwalk assets lvgl__lvgl os_core os_i18n os_list os_nowplaying os_audio os_ui board image_decode chmorgan__esp-libhelix-mp3
    PRIV_REQUIRES os_button os_words os_box
)

# String tables from i18n/<PREFIX>/*.json, regenerated on every build.
include("${CMAKE_SOURCE_DIR}/cmake/aether_i18n.cmake")
aether_i18n_generate(${COMPONENT_LIB})
