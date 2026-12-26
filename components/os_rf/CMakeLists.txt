# Receiving with the board's radios, for apps (os_rf.h, API 1.3).
idf_component_register(
    SRCS "os_rf.c" "os_rf_check.c" "os_rf_cut.c" "os_rf_iq.c" "os_rf_pulses.c" "os_rf_ring.c" "os_rf_wmbus.c"
    INCLUDE_DIRS "include"
    REQUIRES board
    PRIV_REQUIRES os_svc os_update rid_link svc_sdr
)
