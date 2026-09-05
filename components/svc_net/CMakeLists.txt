idf_component_register(
    SRCS "svc_net.c" "svc_net_wifi.c" "net_creds.c" "net_hosted.c"
    INCLUDE_DIRS "include"
    REQUIRES os_store os_setup board os_time nvs_flash esp_eth esp_netif esp_event lwip coproc svc_scan
)
