# Meshtastic Crypto subset

Verbatim files from https://github.com/meshtastic/Crypto at
`1c817c2f27aa4593e07d0f7e13b3dbf8d980bcae`, the ESP32-P4 dependency
of Meshtastic firmware `v2.8.2.d5f1619`.

Only XEdDSA/Ed25519, Curve25519, SHA512, Hash, Crypto, BigNumberUtil,
RNG declarations and utility headers are carried. MIT license notices are
in the source files; XEdDSA's field operations are public-domain SUPERCOP code.
The ESP-IDF/host RNG seam and the protocol envelope live in
`components/meshtastic/mesh_sign.cpp`; no Arduino runtime is linked.
