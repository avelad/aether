if(NOT SDKCONFIG MATCHES "sdkconfig.t_display_p4_air$")
    idf_component_register()
    return()
endif()
idf_component_register(SRCS "svc_infrared.c" "svc_infrared_universal.c" INCLUDE_DIRS "include"
    REQUIRES infrared board subghz_library os_fetch)
