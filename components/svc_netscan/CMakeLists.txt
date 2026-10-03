idf_component_register(
    SRCS "svc_netscan.c" "dns_ptr.c" "net_ports.c"
    INCLUDE_DIRS "include"
    REQUIRES svc_net vendor_db esp_netif lwip esp_timer mdns
)
