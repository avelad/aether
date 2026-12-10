# The Ed25519 and SHA-512 units are compiled by the meshtastic component; this
# one uses them through its headers.
idf_component_register(
    SRCS "aeapp.c" "aeapp_sig.cpp"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "../../libraries/meshtastic-crypto"
    PRIV_REQUIRES meshtastic
)
