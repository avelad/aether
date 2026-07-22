idf_component_register(
    SRCS "app_music.c"
    INCLUDE_DIRS "include"
    REQUIRES assets lvgl__lvgl os_core os_i18n os_list os_audio board chmorgan__esp-libhelix-mp3
)
