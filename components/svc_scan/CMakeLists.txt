idf_component_register(
    SRCS "svc_scan.c"
    INCLUDE_DIRS "include"
    REQUIRES scan_table ble_adv scan_metrics
)
