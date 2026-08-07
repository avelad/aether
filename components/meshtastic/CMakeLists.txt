idf_component_register(
    SRCS "mesh_packet.c" "mesh_crypto.c" "mesh_crypt.c" "mesh_proto.c"
    REQUIRES mbedtls
    INCLUDE_DIRS "include"
)
