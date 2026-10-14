set(NET_WIRED "svc_net.c")
set(NET_ETH_REQUIRES esp_eth)
set(NET_GPIO_REQUIRES esp_driver_gpio)
set(NET_USB_REQUIRES)
if(SDKCONFIG MATCHES "sdkconfig.t_display_p4_air$")
    set(NET_WIRED "net_air.c")
    set(NET_ETH_REQUIRES)
    set(NET_GPIO_REQUIRES)
elseif(SDKCONFIG MATCHES "sdkconfig.t_display_p4_v2$")
    set(NET_WIRED "net_usb.cpp" "usb_ethernet_manager.cpp" "usb_ethernet_transport.cpp")
    list(APPEND NET_USB_REQUIRES svc_usb_host)
    # CONFIG values are available after the component manager's first pass.
    # Do not require optional registry components during Kconfig bootstrap.
    if(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4 AND CONFIG_LILYGO_DEVICE_DRIVER_DEVICE_VERSION_V2)
        list(APPEND NET_USB_REQUIRES espressif__iot_usbh_ecm espressif__iot_eth espressif__iot_usbh_cdc)
    endif()
endif()
idf_component_register(
    SRCS ${NET_WIRED} "svc_net_wifi.c" "net_creds.c" "net_hosted.c"
    INCLUDE_DIRS "include"
    REQUIRES ${NET_USB_REQUIRES} os_store os_setup os_svc board os_time nvs_flash ${NET_ETH_REQUIRES} esp_netif esp_event lwip coproc svc_scan ${NET_GPIO_REQUIRES}
)

if(SDKCONFIG MATCHES "sdkconfig.t_display_p4_v2$")
    foreach(symbol usb_host_client_register usb_host_client_handle_events
                   usb_host_transfer_submit usbh_cdc_send_custom_request)
        target_link_options(${COMPONENT_LIB} INTERFACE
            "LINKER:--wrap=${symbol}" "LINKER:--undefined=__wrap_${symbol}")
    endforeach()
endif()
