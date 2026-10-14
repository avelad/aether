if(SDKCONFIG MATCHES "sdkconfig.t_display_p4_v2$")
    idf_component_register(SRCS "usb_host_service.cpp" INCLUDE_DIRS "include"
                           REQUIRES usb esp_event)
else()
    idf_component_register()
endif()
