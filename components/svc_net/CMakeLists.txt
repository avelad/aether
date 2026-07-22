idf_component_register(
    SRCS "svc_net.c"
    INCLUDE_DIRS "include"
    REQUIRES os_setup board os_time esp_eth esp_netif esp_event lwip
)
