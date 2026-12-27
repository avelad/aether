if(SDKCONFIG MATCHES "sdkconfig.t_display_p4_(v2|air)$")
    idf_component_register(
        SRCS "os_volume.c" "volume_policy.c"
        INCLUDE_DIRS "include"
        REQUIRES os_palette os_fmt board assets os_metrics os_ui esp_timer)
else()
    # No object code, translations, worker or UI resources in a V1 image.
    idf_component_register(INCLUDE_DIRS "include")
endif()
