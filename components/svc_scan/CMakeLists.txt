idf_component_register(
    SRCS "svc_scan.c" "svc_gatt.c"
    INCLUDE_DIRS "include"
    REQUIRES scan_table ble_adv scan_metrics odid rid_table coproc os_svc
)
