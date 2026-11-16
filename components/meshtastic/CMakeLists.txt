idf_component_register(
    SRCS "mesh_discovery.c" "mesh_history.c" "mesh_beacon.c" "mesh_telemetry.c" "mesh_access.c" "mesh_air_policy.c" "mesh_sign.cpp" "mesh_security.c" "mesh_identity.c" "mesh_packet.c" "mesh_crypto.c" "mesh_crypt.c" "mesh_proto.c" "mesh_paging.c" "mesh_msg.c" "mesh_msg_pkc.c" "mesh_router.c" "mesh_presets.c" "mesh_config.c" "mesh_profiles.c" "mesh_position.c" "mesh_url.c" "mesh_nodedb.c" "mesh_hw_model.c" "mesh_msgs.c" "mesh_waypoints.c" "mesh_geofence.c" "mesh_pkc.c" "mesh_phy_board.c"
# THE RADIO, AND ONLY ONE OF THEM. mesh_phy() is defined by exactly one
# translation unit: the board-backed PHY here, the fake in the simulator and the host
# tests. Linking both is a duplicate-symbol error, which is the failure mode
# this arrangement wants -- silently getting the wrong radio would not be.
    REQUIRES mbedtls os_store board os_storage esp_timer
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "../../libraries/meshtastic-crypto"
)

set(MESH_CRYPTO_ROOT ${CMAKE_CURRENT_LIST_DIR}/../../libraries/meshtastic-crypto)
foreach(unit XEdDSA Ed25519 Curve25519 SHA512 Hash Crypto BigNumberUtil)
    target_sources(${COMPONENT_LIB} PRIVATE ${MESH_CRYPTO_ROOT}/${unit}.cpp)
endforeach()
