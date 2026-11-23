/*
 * The channel cipher: AES-CTR over a payload, keyed and nonced by mesh_crypto.c.
 *
 * Separate from mesh_crypto.c on purpose. That file is pure arithmetic on bytes
 * and builds anywhere with no dependencies, which is what lets the parts we can
 * get wrong be tested with a plain compiler. This file is the thin call into
 * mbedTLS, because a project should not carry its own AES.
 *
 * WHY CTR IS SYMMETRIC. Counter mode encrypts a keystream and XORs it with the
 * data, so encrypting twice returns the original — the firmware exploits this
 * too (CryptoEngine::decrypt just calls encryptPacket). There is one decrypt
 * function here and it is the encrypt function, which is not a shortcut but the
 * definition of the mode.
 *
 * WHAT CTR DOES NOT GIVE YOU. No authentication whatsoever. A flipped bit in
 * the ciphertext flips exactly that bit in the plaintext with no error
 * anywhere, so a corrupted packet decodes to plausible-looking rubbish rather
 * than failing. The protobuf parse downstream is the only thing that catches
 * it, and it catches most but not all. Never treat a successful decrypt as
 * evidence the sender is who the header says.
 *
 * REUSING A NONCE IS FATAL. The nonce is (packet id, sender), so two packets
 * from one node with the same id use one keystream, and XORing the two
 * ciphertexts cancels the key. Packet ids must be random or strictly
 * increasing, never restarted from zero at boot — see mesh_packet_id().
 */
#include "mesh_crypt.h"

#include <string.h>

#include "mbedtls/aes.h"
#include "mbedtls/ccm.h"

bool mesh_crypt_ctr(
    const uint8_t *key, size_t key_len, const uint8_t nonce[MESH_NONCE_LEN], uint8_t *data, size_t len)
{
    if (!data && len > 0) {
        return false;
    }
    if (!nonce) {
        return false;
    }
    if (len == 0) {
        return true;              /* nothing to do, not a failure */
    }

    /* A zero-length key means the channel is in clear text. That is a state the
     * caller chose, not an error, and the data is left exactly as it is. */
    if (key_len == 0) {
        return true;
    }
    if (!key || (key_len != 16 && key_len != 32)) {
        return false;
    }

    mbedtls_aes_context ctx;
    mbedtls_aes_init(&ctx);

    bool ok = false;
    /* CTR encrypts with the FORWARD cipher in both directions, so setkey_enc is
     * correct even when decrypting. setkey_dec would silently produce rubbish. */
    if (mbedtls_aes_setkey_enc(&ctx, key, (unsigned)(key_len * 8)) == 0) {
        /* nc_off must start at 0 and the counter is the nonce itself. mbedTLS
         * increments the whole 16-byte block; the firmware increments only the
         * low four bytes. Those agree here and cannot diverge: the nonce's last
         * four bytes are zero and a LoRa frame is at most 255 bytes, so the
         * counter reaches 15 and can never carry out of byte 12. */
        size_t nc_off = 0;
        uint8_t counter[MESH_NONCE_LEN];
        uint8_t stream_block[16] = {0};
        memcpy(counter, nonce, MESH_NONCE_LEN);

        ok = mbedtls_aes_crypt_ctr(&ctx, len, &nc_off, counter, stream_block, data, data) == 0;

        /* The keystream block is key-equivalent for its counter value. */
        memset(stream_block, 0, sizeof stream_block);
        memset(counter, 0, sizeof counter);
    }

    mbedtls_aes_free(&ctx);
    return ok;
}

bool mesh_crypt_ccm(bool encrypt, const uint8_t *key, size_t key_len, uint32_t from, uint32_t to, uint32_t id,
    const uint8_t *in, size_t len, uint8_t *out, size_t cap)
{
    if (!key || (key_len != 16 && key_len != 32) || !in || !out || (!encrypt && len <= MESH_AEAD_TAG_LEN)) {
        return false;
    }
    const size_t body = encrypt ? len : len - MESH_AEAD_TAG_LEN;
    if (body > 239 || cap < body + (encrypt ? MESH_AEAD_TAG_LEN : 0)) {
        return false;
    }
    uint8_t nonce[MESH_NONCE_LEN];
    uint8_t aad[8];
    uint8_t scratch[239];
    mesh_nonce(from, id, nonce);
    for (size_t b = 0; b < 4; b++) {
        aad[b] = (uint8_t)(from >> (8 * b));
        aad[4 + b] = (uint8_t)(to >> (8 * b));
    }
    /* mbedTLS authenticated decrypt allows only specific overlap distances.
     * A separate input also makes the exact same path work on its HW engine. */
    if (body) {
        memcpy(scratch, in, body);
    }
    mbedtls_ccm_context ctx;
    mbedtls_ccm_init(&ctx);
    bool ok = false;
    if (mbedtls_ccm_setkey(&ctx, MBEDTLS_CIPHER_ID_AES, key, (unsigned)key_len * 8) == 0) {
        if (encrypt) {
            ok = mbedtls_ccm_encrypt_and_tag(&ctx, body, nonce, 13, aad, sizeof aad, scratch, out, out + body,
                     MESH_AEAD_TAG_LEN) == 0;
        } else {
            ok = mbedtls_ccm_auth_decrypt(
                     &ctx, body, nonce, 13, aad, sizeof aad, scratch, out, in + body, MESH_AEAD_TAG_LEN) == 0;
        }
    }
    mbedtls_ccm_free(&ctx);
    memset(scratch, 0, sizeof scratch);
    if (!ok) {
        memset(out, 0, body);
    }
    return ok;
}
