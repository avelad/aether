idf_component_register(
    SRCS "mesh_packet.c" "mesh_crypto.c" "mesh_crypt.c" "mesh_proto.c" "mesh_paging.c" "mesh_msg.c" "mesh_msg_pkc.c" "mesh_router.c" "mesh_presets.c" "mesh_config.c" "mesh_profiles.c" "mesh_position.c" "mesh_url.c" "mesh_nodedb.c" "mesh_hw_model.c" "mesh_msgs.c" "mesh_waypoints.c" "mesh_pkc.c" "mesh_phy_board.c"
# THE RADIO, AND ONLY ONE OF THEM. mesh_phy() is defined by exactly one
# translation unit: the board-backed PHY here, the fake in the simulator and the host
# tests. Linking both is a duplicate-symbol error, which is the failure mode
# this arrangement wants -- silently getting the wrong radio would not be.
    REQUIRES mbedtls os_store board os_storage esp_timer
    INCLUDE_DIRS "include"
)
