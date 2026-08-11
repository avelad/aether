idf_component_register(
    SRCS "mesh_packet.c" "mesh_crypto.c" "mesh_crypt.c" "mesh_proto.c" "mesh_msg.c" "mesh_router.c" "mesh_presets.c" "mesh_config.c" "mesh_position.c" "mesh_url.c" "mesh_nodedb.c" "mesh_msgs.c" "mesh_pkc.c"
    REQUIRES mbedtls os_store board
    INCLUDE_DIRS "include"
)
