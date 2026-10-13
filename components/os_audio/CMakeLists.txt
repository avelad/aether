set(AUDIO_SOURCE "os_audio.c")
set(AUDIO_REQUIRES board nvs_flash os_ui)
if(SDKCONFIG MATCHES "sdkconfig.t_display_p4_(v2|air)$")
    set(AUDIO_SOURCE "os_audio_volume.c")
    list(APPEND AUDIO_REQUIRES os_volume)
endif()
idf_component_register(
    SRCS ${AUDIO_SOURCE}
    INCLUDE_DIRS "include"
    REQUIRES ${AUDIO_REQUIRES}
)
