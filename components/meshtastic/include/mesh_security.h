#pragma once

#include "mesh_msg.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    MESH_SIGNATURE_COMPATIBLE = 0,
    MESH_SIGNATURE_BALANCED = 1,
    MESH_SIGNATURE_STRICT = 2,
} mesh_signature_policy_t;

typedef enum {
    MESH_ACK_ABSENT = 0,
    MESH_ACK_VALID,
    MESH_ACK_INVALID,
    MESH_ACK_NO_KEY,
} mesh_ack_proof_t;

/* CRC-32/ISO-HDLC of the 32-byte X25519 public key (Meshtastic 2.8 identity). */
uint32_t mesh_node_id(const uint8_t public_key[32]);

/* Exact v2.8.2 signing envelope. Randomness is supplied by the caller; the
 * private key is an X25519 scalar, not an Ed25519 seed. No shared mutable state. */
bool mesh_sign(const uint8_t private_key[32], const mesh_header_t *header,
               const mesh_data_t *data, const uint8_t random[32], uint8_t signature[64]);
bool mesh_verify(const uint8_t public_key[32], const mesh_header_t *header,
                 const mesh_data_t *data);

/* Match the 2.8.2 exceptions: AEAD and PKI authenticate without XEdDSA;
 * traceroutes are rewritten by relays; routing/key verification bootstrap. */
bool mesh_signature_required(mesh_signature_policy_t policy, bool aead,
                              bool pki, uint32_t port);
bool mesh_should_sign(mesh_signature_policy_t policy, bool aead,
                       const mesh_header_t *header, const mesh_data_t *data);

/* ACK proof uses the pairwise SHA256(X25519) key, not the channel PSK.
 * Append/excise field 4 without re-encoding any unknown Routing fields. */
bool mesh_ack_attach(const uint8_t shared_key[32], uint32_t from, uint32_t to,
                      uint32_t request_id, uint8_t *routing, size_t *len, size_t cap);
mesh_ack_proof_t mesh_ack_verify(const uint8_t shared_key[32], uint32_t from,
                                  uint32_t to, uint32_t request_id,
                                  const uint8_t *routing, size_t len);

#ifdef __cplusplus
}
#endif
