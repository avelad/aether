/* Bounded DESFire read cryptography: no card/key/configuration writes. */
#include "flipper_desfire.h"
#include <mbedtls/aes.h>
#include <mbedtls/des.h>
#include <mbedtls/platform_util.h>
#include <stdlib.h>
#include <string.h>

static size_t block_size(const flipper_desfire_t *s)
{
    return s->cipher == NFC_DESFIRE_AES ? 16 : 8;
}
static bool stopped(const flipper_desfire_t *s)
{
    return s->stop && *s->stop;
}
static bool equal(const uint8_t *a, const uint8_t *b, size_t n)
{
    uint8_t diff = 0;
    for (size_t i = 0; i < n; i++) {
        diff |= a[i] ^ b[i];
    }
    return !diff;
}
void flipper_desfire_clear(flipper_desfire_t *s)
{
    mbedtls_platform_zeroize(s->key, sizeof s->key);
    mbedtls_platform_zeroize(s->iv, sizeof s->iv);
    mbedtls_platform_zeroize(s->ev2_mac_key, sizeof s->ev2_mac_key);
    memset(s->transaction, 0, sizeof s->transaction);
    s->counter = 0;
    s->ev2 = false;
    s->d40 = false;
    s->authenticated = false;
    s->key_number = 0xff;
}
static bool ecb(const flipper_desfire_t *s, bool encrypt, const uint8_t *in, uint8_t *out)
{
    int result = -1;
    if (s->cipher == NFC_DESFIRE_AES) {
        mbedtls_aes_context ctx;
        mbedtls_aes_init(&ctx);
        /* ESP-IDF's hardware AES maps both to esp_aes_setkey(); other mbedTLS builds differ. */
        // NOLINTBEGIN(bugprone-branch-clone): one function on ESP-IDF
        result =
            encrypt ? mbedtls_aes_setkey_enc(&ctx, s->key, 128) : mbedtls_aes_setkey_dec(&ctx, s->key, 128);
        // NOLINTEND(bugprone-branch-clone)
        if (!result) {
            result =
                mbedtls_aes_crypt_ecb(&ctx, encrypt ? MBEDTLS_AES_ENCRYPT : MBEDTLS_AES_DECRYPT, in, out);
        }
        mbedtls_aes_free(&ctx);
    } else if (s->cipher == NFC_DESFIRE_DES) {
        mbedtls_des_context ctx;
        mbedtls_des_init(&ctx);
        result = encrypt ? mbedtls_des_setkey_enc(&ctx, s->key) : mbedtls_des_setkey_dec(&ctx, s->key);
        if (!result) {
            result = mbedtls_des_crypt_ecb(&ctx, in, out);
        }
        mbedtls_des_free(&ctx);
    } else {
        mbedtls_des3_context ctx;
        mbedtls_des3_init(&ctx);
        if (s->cipher == NFC_DESFIRE_2K3DES) {
            result =
                encrypt ? mbedtls_des3_set2key_enc(&ctx, s->key) : mbedtls_des3_set2key_dec(&ctx, s->key);
        } else {
            result =
                encrypt ? mbedtls_des3_set3key_enc(&ctx, s->key) : mbedtls_des3_set3key_dec(&ctx, s->key);
        }
        if (!result) {
            result = mbedtls_des3_crypt_ecb(&ctx, in, out);
        }
        mbedtls_des3_free(&ctx);
    }
    return !result;
}
static bool cbc(flipper_desfire_t *s, uint8_t *data, size_t n, bool send, bool encrypt)
{
    size_t b = block_size(s);
    if (n % b) {
        return false;
    }
    uint8_t saved[16];
    uint8_t out[16];
    for (size_t p = 0; p < n; p += b) {
        if (send) {
            for (size_t i = 0; i < b; i++) {
                data[p + i] ^= s->iv[i];
            }
        } else {
            memcpy(saved, data + p, b);
        }
        if (!ecb(s, encrypt, data + p, out)) {
            return false;
        }
        if (send) {
            memcpy(s->iv, out, b);
        } else {
            for (size_t i = 0; i < b; i++) {
                out[i] ^= s->iv[i];
            }
            memcpy(s->iv, saved, b);
        }
        memcpy(data + p, out, b);
    }
    return true;
}
static void shift(uint8_t *data, size_t n)
{
    uint8_t carry = 0;
    for (size_t i = n; i; i--) {
        uint8_t next = data[i - 1] >> 7;
        data[i - 1] = (data[i - 1] << 1) | carry;
        carry = next;
    }
}
bool flipper_desfire_cmac(flipper_desfire_t *s, const uint8_t *data, size_t n, uint8_t mac[16])
{
    size_t b = block_size(s);
    uint8_t sub[16] = {0};
    uint8_t part[16];
    if (!ecb(s, true, sub, sub)) {
        return false;
    }
    bool high = sub[0] & 0x80;
    shift(sub, b);
    if (high) {
        sub[b - 1] ^= b == 16 ? 0x87 : 0x1b;
    }
    bool complete = n && !(n % b);
    if (!complete) {
        high = sub[0] & 0x80;
        shift(sub, b);
        if (high) {
            sub[b - 1] ^= b == 16 ? 0x87 : 0x1b;
        }
    }
    size_t prefix = n ? ((n - 1) / b) * b : 0;
    for (size_t p = 0; p < prefix; p += b) {
        memcpy(part, data + p, b);
        if (!cbc(s, part, b, true, true)) {
            return false;
        }
    }
    memset(part, 0, sizeof part);
    if (n > prefix) {
        memcpy(part, data + prefix, n - prefix);
    }
    if (!complete) {
        part[n - prefix] = 0x80;
    }
    for (size_t i = 0; i < b; i++) {
        part[i] ^= sub[i];
    }
    if (!cbc(s, part, b, true, true)) {
        return false;
    }
    memcpy(mac, s->iv, b);
    return true;
}
static bool frame(flipper_desfire_t *s, const uint8_t *tx, size_t n, uint8_t *rx, size_t cap, size_t *got)
{
    *got = 0;
    return !stopped(s) && s->exchange && s->exchange(s->context, tx, n, rx, cap, got) && *got <= cap;
}
static void rotate(uint8_t *p, size_t n)
{
    uint8_t first = p[0];
    memmove(p, p + 1, n - 1);
    p[n - 1] = first;
}

static bool ev2_keys(flipper_desfire_t *s, const uint8_t a[16], const uint8_t b[16])
{
    uint8_t vector[32] = {0xa5, 0x5a, 0, 1, 0, 0x80};
    uint8_t enc[16];
    memcpy(vector + 6, a, 2);
    for (unsigned i = 0; i < 6; i++) {
        vector[8 + i] = a[2 + i] ^ b[i];
    }
    memcpy(vector + 14, b + 6, 10);
    memcpy(vector + 24, a + 8, 8);
    memset(s->iv, 0, sizeof s->iv);
    bool ok = flipper_desfire_cmac(s, vector, sizeof vector, enc);
    vector[0] = 0x5a;
    vector[1] = 0xa5;
    memset(s->iv, 0, sizeof s->iv);
    ok = ok && flipper_desfire_cmac(s, vector, sizeof vector, s->ev2_mac_key);
    if (ok) {
        memcpy(s->key, enc, 16);
    }
    mbedtls_platform_zeroize(enc, sizeof enc);
    mbedtls_platform_zeroize(vector, sizeof vector);
    memset(s->iv, 0, sizeof s->iv);
    return ok;
}

/* NXP MF2DL(H)x0, sections 9.1.4, 9.1.5 and 9.1.7. */
static bool authenticate_ev2(flipper_desfire_t *s, const nfc_desfire_key_t *key)
{
    const uint8_t start[] = {0x71, key->number, 0};
    uint8_t reply[33];
    uint8_t token[33] = {0xaf};
    uint8_t a[16];
    uint8_t b[16];
    uint8_t rotated[16];
    size_t got;
    bool ok = false;
    s->cipher = NFC_DESFIRE_AES;
    memcpy(s->key, key->bytes, 16);
    if (!frame(s, start, sizeof start, reply, sizeof reply, &got) || got != 17 || reply[0] != 0xaf) {
        goto done;
    }
    memcpy(b, reply + 1, 16);
    if (!cbc(s, b, 16, false, false)) {
        goto done;
    }
    s->random(s->random_context, a, 16);
    memcpy(token + 1, a, 16);
    memcpy(token + 17, b, 16);
    rotate(token + 17, 16);
    memcpy(rotated, a, 16);
    rotate(rotated, 16);
    memset(s->iv, 0, sizeof s->iv);
    if (!cbc(s, token + 1, 32, true, true) || !frame(s, token, sizeof token, reply, sizeof reply, &got) ||
        got != 33 || reply[0]) {
        goto done;
    }
    memset(s->iv, 0, sizeof s->iv);
    if (!cbc(s, reply + 1, 32, false, false) || !equal(rotated, reply + 5, 16) ||
        !equal(reply + 27, (const uint8_t[6]){0}, 6) || !ev2_keys(s, a, b)) {
        goto done;
    }
    memcpy(s->transaction, reply + 1, 4);
    s->ev2 = s->authenticated = true;
    s->key_number = key->number;
    ok = true;
done:
    mbedtls_platform_zeroize(reply, sizeof reply);
    mbedtls_platform_zeroize(token, sizeof token);
    mbedtls_platform_zeroize(a, sizeof a);
    mbedtls_platform_zeroize(b, sizeof b);
    mbedtls_platform_zeroize(rotated, sizeof rotated);
    if (!ok) {
        flipper_desfire_clear(s);
    }
    return ok;
}

static void derive_legacy_key(flipper_desfire_t *s, const uint8_t *a, const uint8_t *b)
{
    mbedtls_platform_zeroize(s->key, sizeof s->key);
    memcpy(s->key, a, 4);
    memcpy(s->key + 4, b, 4);
    if (s->cipher == NFC_DESFIRE_2K3DES) {
        memcpy(s->key + 8, a + 4, 4);
        memcpy(s->key + 12, b + 4, 4);
    } else if (s->cipher == NFC_DESFIRE_AES) {
        memcpy(s->key + 8, a + 12, 4);
        memcpy(s->key + 12, b + 12, 4);
    } else if (s->cipher == NFC_DESFIRE_3K3DES) {
        memcpy(s->key + 8, a + 6, 4);
        memcpy(s->key + 12, b + 6, 4);
        memcpy(s->key + 16, a + 12, 4);
        memcpy(s->key + 20, b + 12, 4);
    }
    memset(s->iv, 0, sizeof s->iv);
}

size_t flipper_desfire_target_nonce_size(nfc_desfire_cipher_t cipher)
{
    return cipher <= NFC_DESFIRE_2K3DES ? 8 : 16;
}

bool flipper_desfire_target_challenge(flipper_desfire_t *s, const nfc_desfire_key_t *key, bool d40,
    bool nonfirst, const uint8_t *challenge, uint8_t *encrypted)
{
    if (nonfirst && (!s->authenticated || !s->ev2 || key->cipher != NFC_DESFIRE_AES_EV2)) {
        return false;
    }
    uint8_t transaction[4];
    memcpy(transaction, s->transaction, sizeof transaction);
    uint16_t counter = s->counter;
    flipper_desfire_clear(s);
    if (nonfirst) {
        memcpy(s->transaction, transaction, sizeof transaction);
        s->counter = counter;
    }
    s->ev2 = key->cipher == NFC_DESFIRE_AES_EV2;
    s->d40 = d40;
    s->cipher = s->ev2 ? NFC_DESFIRE_AES : key->cipher;
    s->key_number = key->number;
    memcpy(s->key, key->bytes, sizeof s->key);
    size_t n = flipper_desfire_target_nonce_size(s->cipher);
    memcpy(encrypted, challenge, n);
    if (cbc(s, encrypted, n, true, true)) {
        return true;
    }
    flipper_desfire_clear(s);
    return false;
}

bool flipper_desfire_target_accept(flipper_desfire_t *s, const uint8_t *challenge,
    const uint8_t *capabilities, const uint8_t *transaction, uint8_t token[32])
{
    uint8_t a[16];
    uint8_t rotated[16];
    const size_t n = flipper_desfire_target_nonce_size(s->cipher);
    const bool d40 = s->d40;
    memcpy(rotated, challenge, n);
    rotate(rotated, n);
    if (d40 || s->ev2) {
        memset(s->iv, 0, sizeof s->iv);
    }
    /* D40 uses the DES decrypt primitive on the reader's outgoing token. */
    bool ok = cbc(s, token, 2 * n, false, d40) && equal(rotated, token + n, n);
    if (ok) {
        memcpy(a, token, n);
        memcpy(rotated, a, n);
        rotate(rotated, n);
        size_t reply_size = n;
        if (s->ev2 && transaction) {
            memcpy(token, transaction, 4);
            memcpy(token + 4, rotated, n);
            memset(token + 20, 0, 6);
            memcpy(token + 26, capabilities, 6);
            reply_size = 32;
            memcpy(s->transaction, transaction, 4);
        } else {
            memcpy(token, rotated, n);
        }
        if (d40 || s->ev2) {
            memset(s->iv, 0, sizeof s->iv);
        }
        ok = cbc(s, token, reply_size, true, true);
        if (ok && s->ev2) {
            ok = ev2_keys(s, a, challenge);
        } else if (ok) {
            derive_legacy_key(s, a, challenge);
        }
    }
    if (ok) {
        s->authenticated = true;
    } else {
        flipper_desfire_clear(s);
    }
    mbedtls_platform_zeroize(a, sizeof a);
    mbedtls_platform_zeroize(rotated, sizeof rotated);
    return ok;
}

bool flipper_desfire_authenticate(flipper_desfire_t *s, const nfc_desfire_key_t *key)
{
    if (!s || !key || !s->random || key->number > 13 || key->cipher < NFC_DESFIRE_DES ||
        key->cipher > NFC_DESFIRE_AES_EV2) {
        return false;
    }
    flipper_desfire_clear(s);
    if (key->cipher == NFC_DESFIRE_AES_EV2) {
        return authenticate_ev2(s, key);
    }
    s->cipher = key->cipher;
    memcpy(s->key, key->bytes, sizeof s->key);
    bool legacy = s->cipher <= NFC_DESFIRE_2K3DES;
    s->d40 = legacy;
    /* AuthenticateAES, the legacy Authenticate, or AuthenticateISO. */
    uint8_t op = 0x1a;
    if (s->cipher == NFC_DESFIRE_AES) {
        op = 0xaa;
    } else if (legacy) {
        op = 0x0a;
    }
    uint8_t cmd[] = {op, key->number};
    uint8_t reply[17];
    uint8_t a[16];
    uint8_t b[16];
    uint8_t token[33];
    size_t got = 0;
    size_t n = legacy ? 8 : 16;
    bool ok = false;
    if (!frame(s, cmd, sizeof cmd, reply, sizeof reply, &got) || got != n + 1 || reply[0] != 0xaf) {
        goto done;
    }
    memcpy(b, reply + 1, n);
    if (!cbc(s, b, n, false, false)) {
        goto done;
    }
    s->random(s->random_context, a, n);
    token[0] = 0xaf;
    memcpy(token + 1, a, n);
    memcpy(token + 1 + n, b, n);
    rotate(token + 1 + n, n);
    if (legacy) {
        memset(s->iv, 0, sizeof s->iv);
    }
    if (!cbc(s, token + 1, 2 * n, true, !legacy) || !frame(s, token, 2 * n + 1, reply, sizeof reply, &got) ||
        got != n + 1 || reply[0]) {
        goto done;
    }
    if (legacy) {
        memset(s->iv, 0, sizeof s->iv);
    }
    if (!cbc(s, reply + 1, n, false, false)) {
        goto done;
    }
    rotate(a, n);
    if (!equal(a, reply + 1, n)) {
        goto done;
    }
    /* Undo the rotation before deriving the DESFire session key. */
    uint8_t last = a[n - 1];
    memmove(a + 1, a, n - 1);
    a[0] = last;
    derive_legacy_key(s, a, b);
    s->authenticated = true;
    s->key_number = key->number;
    ok = true;
done:
    mbedtls_platform_zeroize(a, sizeof a);
    mbedtls_platform_zeroize(b, sizeof b);
    mbedtls_platform_zeroize(token, sizeof token);
    mbedtls_platform_zeroize(reply, sizeof reply);
    if (!ok) {
        flipper_desfire_clear(s);
    }
    return ok;
}
static uint32_t crc32(const uint8_t *data, size_t n)
{
    uint32_t crc = UINT32_MAX;
    for (size_t i = 0; i < n; i++) {
        crc ^= data[i];
        for (unsigned bit = 0; bit < 8; bit++) {
            crc = (crc >> 1) ^ (0xedb88320u & -(crc & 1));
        }
    }
    return crc;
}
static uint16_t crc16(const uint8_t *data, size_t n)
{
    uint16_t crc = 0x6363;
    for (size_t i = 0; i < n; i++) {
        uint8_t b = data[i] ^ (uint8_t)crc;
        b ^= b << 4;
        crc = (crc >> 8) ^ ((uint16_t)b << 8) ^ ((uint16_t)b << 3) ^ (b >> 4);
    }
    return crc;
}
static bool d40_mac(flipper_desfire_t *s, const uint8_t *data, size_t size, uint8_t mac[16])
{
    memset(s->iv, 0, sizeof s->iv);
    size_t offset = 0;
    do {
        size_t take = size - offset;
        if (take > 8) {
            take = 8;
        }
        memset(mac, 0, 8);
        if (take) {
            memcpy(mac, data + offset, take);
        }
        if (!cbc(s, mac, 8, true, true)) {
            return false;
        }
        offset += take;
    } while (offset < size);
    return true;
}

static uint32_t response_crc32(const uint8_t *data, size_t size)
{
    uint32_t crc = crc32(data, size);
    /* A successful EV1 response includes the zero status byte in its CRC. */
    for (unsigned bit = 0; bit < 8; bit++) {
        crc = (crc >> 1) ^ (0xedb88320u & -(crc & 1));
    }
    return crc;
}

bool flipper_desfire_legacy_protect_reply(
    flipper_desfire_t *s, uint8_t mode, uint8_t *data, size_t capacity, size_t *length)
{
    size_t n = *length;
    const bool d40 = s->d40;
    if (n > capacity) {
        return false;
    }
    if (mode == 3) {
        const size_t crc_size = d40 ? 2 : 4;
        const size_t b = block_size(s);
        const size_t padded = (n + crc_size + b - 1) / b * b;
        if (padded > capacity) {
            return false;
        }
        uint32_t crc = d40 ? crc16(data, n) : response_crc32(data, n);
        for (size_t i = 0; i < crc_size; i++) {
            data[n + i] = (uint8_t)(crc >> (8 * i));
        }
        memset(data + n + crc_size, 0, padded - n - crc_size);
        if (d40) {
            memset(s->iv, 0, sizeof s->iv);
        }
        if (!cbc(s, data, padded, true, true)) {
            return false;
        }
        *length = padded;
    } else if (!d40 || mode) {
        const size_t mac_size = d40 ? 4 : 8;
        uint8_t mac[16];
        if (capacity - n < mac_size) {
            return false;
        }
        if (d40) {
            if (!d40_mac(s, data, n, mac)) {
                return false;
            }
        } else {
            data[n] = 0;
            if (!flipper_desfire_cmac(s, data, n + 1, mac)) {
                return false;
            }
        }
        memcpy(data + n, mac, mac_size);
        *length = n + mac_size;
    }
    return true;
}

/* Whether the plaintext ends at p: its CRC checks and only padding follows. */
static bool plain_end(const uint8_t *data, size_t p, size_t n, bool legacy)
{
    size_t crc_size = legacy ? 2 : 4;
    bool valid;
    if (legacy) {
        valid = crc16(data, p + 2) == 0;
    } else {
        uint32_t crc = response_crc32(data, p);
        valid = true;
        for (unsigned i = 0; i < 4; i++) {
            if (data[p + i] != (uint8_t)(crc >> (8 * i))) {
                valid = false;
            }
        }
    }
    if (!valid) {
        return false;
    }
    for (size_t i = p + crc_size; i < n; i++) {
        if (data[i] && !(i == p + crc_size && data[i] == 0x80)) {
            valid = false;
        }
    }
    return valid;
}

/* Fully enciphered: decrypt, then find the plaintext end whose CRC and padding both check. */
static bool unprotect_enc(flipper_desfire_t *s, uint8_t *data, size_t *size, size_t expected)
{
    size_t n = *size;
    size_t b = block_size(s);
    bool legacy = s->d40;
    if (legacy) {
        memset(s->iv, 0, sizeof s->iv);
    }
    if (!cbc(s, data, n, false, false)) {
        return false;
    }
    size_t crc_size = legacy ? 2 : 4;
    size_t first;
    if (expected) {
        first = expected;
    } else if (n > b + crc_size) {
        first = n - b - crc_size;
    } else {
        first = 0;
    }
    for (size_t p = first; p + crc_size <= n && (!expected || p == expected); p++) {
        if (plain_end(data, p, n, legacy)) {
            *size = p;
            return true;
        }
    }
    return false;
}

static bool unprotect(flipper_desfire_t *s, uint8_t mode, uint8_t *data, size_t *size, size_t expected)
{
    size_t n = *size;
    bool legacy = s->d40;
    if (!s->authenticated || !n) {
        return true;
    }
    if (mode == 3) {
        return unprotect_enc(s, data, size, expected);
    }
    if (legacy) {
        if (!mode) {
            return true;
        }
        if (n < 4) {
            return false;
        }
        size_t plain = n - 4;
        uint8_t mac[16];
        if (!d40_mac(s, data, plain, mac) || !equal(mac, data + plain, 4)) {
            return false;
        }
        *size = plain;
        return true;
    }
    if (n < 8) {
        return false;
    }
    size_t plain = n - 8;
    uint8_t received[8];
    uint8_t mac[16];
    memcpy(received, data + plain, 8);
    data[plain] = 0;
    if (!flipper_desfire_cmac(s, data, plain + 1, mac) || !equal(mac, received, 8)) {
        return false;
    }
    *size = plain;
    return true;
}

static void ev2_prefix(const flipper_desfire_t *s, uint8_t code, uint8_t out[7])
{
    out[0] = code;
    out[1] = (uint8_t)s->counter;
    out[2] = s->counter >> 8;
    memcpy(out + 3, s->transaction, 4);
}

static bool ev2_mac(const flipper_desfire_t *s, const uint8_t *data, size_t size, uint8_t out[8])
{
    flipper_desfire_t mac = {.cipher = NFC_DESFIRE_AES};
    uint8_t full[16];
    memcpy(mac.key, s->ev2_mac_key, 16);
    bool ok = flipper_desfire_cmac(&mac, data, size, full);
    if (ok) {
        for (unsigned i = 0; i < 8; i++) {
            out[i] = full[2 * i + 1];
        }
    }
    flipper_desfire_clear(&mac);
    mbedtls_platform_zeroize(full, sizeof full);
    return ok;
}

static bool ev2_crypt(flipper_desfire_t *s, bool command, bool encrypt, uint8_t *data, size_t size)
{
    uint8_t iv[16] = {command ? 0xa5 : 0x5a, command ? 0x5a : 0xa5};
    memcpy(iv + 2, s->transaction, 4);
    iv[6] = (uint8_t)s->counter;
    iv[7] = s->counter >> 8;
    return ecb(s, true, iv, s->iv) && cbc(s, data, size, encrypt, encrypt);
}

bool flipper_desfire_ev2_check_command(
    flipper_desfire_t *s, const uint8_t *cmd, size_t length, size_t plain_length, uint8_t mode)
{
    uint8_t mac_input[14];
    uint8_t mac[8];
    if (!s->ev2 || !plain_length || plain_length > 8 || s->counter == UINT16_MAX ||
        length != plain_length + (mode ? 8u : 0u)) {
        return false;
    }
    if (mode) {
        ev2_prefix(s, cmd[0], mac_input);
        memcpy(mac_input + 7, cmd + 1, plain_length - 1);
        if (!ev2_mac(s, mac_input, plain_length + 6, mac) || !equal(mac, cmd + plain_length, 8)) {
            return false;
        }
    }
    s->counter++;
    return true;
}

bool flipper_desfire_ev2_protect_reply(
    flipper_desfire_t *s, uint8_t mode, uint8_t *data, size_t capacity, size_t *length)
{
    /* data has room for the seven-byte MAC prefix before its payload. */
    size_t size = *length;
    if (!mode || capacity < 15 || size > capacity - 15) {
        return false;
    }
    if (mode == 3 && size) {
        size_t padded = (size + 16) & ~(size_t)15;
        if (padded > capacity - 15) {
            return false;
        }
        data[7 + size] = 0x80;
        memset(data + 8 + size, 0, padded - size - 1);
        if (!ev2_crypt(s, false, true, data + 7, padded)) {
            return false;
        }
        size = padded;
    }
    ev2_prefix(s, 0, data);
    if (!ev2_mac(s, data, size + 7, data + size + 7)) {
        return false;
    }
    *length = size + 8;
    return true;
}

/* Enciphers and MACs an EV2 command in place as its communication mode asks. */
static bool ev2_request(flipper_desfire_t *s, uint8_t *tx, size_t header_size, size_t input_size,
    uint8_t mode, uint8_t *mac_data, size_t *size)
{
    if (mode == 3 && input_size) {
        size_t padded = (input_size + 16) & ~(size_t)15;
        tx[*size] = 0x80;
        memset(tx + *size + 1, 0, padded - input_size - 1);
        if (!ev2_crypt(s, true, true, tx + header_size, padded)) {
            return false;
        }
        *size = header_size + padded;
    }
    if (mode) {
        ev2_prefix(s, tx[0], mac_data);
        memcpy(mac_data + 7, tx + 1, *size - 1);
        if (!ev2_mac(s, mac_data, *size + 6, tx + *size)) {
            return false;
        }
        *size += 8;
    }
    return true;
}

/* Checks the response MAC and, when enciphered, decrypts it and strips its padding. */
static bool ev2_response(flipper_desfire_t *s, uint8_t mode, uint8_t *data, size_t *total)
{
    uint8_t mac[8];

    if (*total < 8) {
        return false;
    }
    *total -= 8;
    ev2_prefix(s, 0, data);
    if (!ev2_mac(s, data, *total + 7, mac) || !equal(mac, data + 7 + *total, 8)) {
        return false;
    }
    if (mode == 3 && *total) {
        if (!ev2_crypt(s, false, false, data + 7, *total)) {
            return false;
        }
        const size_t floor = *total - 16;
        while (*total > floor && !data[7 + *total - 1]) {
            (*total)--;
        }
        if (*total == floor || data[7 + *total - 1] != 0x80) {
            return false;
        }
        (*total)--;
    }
    return true;
}

static int ev2_command(flipper_desfire_t *s, const uint8_t *header, size_t header_size, uint8_t mode,
    const uint8_t *input, size_t input_size, uint8_t *out, size_t cap, size_t *got)
{
    uint8_t tx[8 + NFC_DESFIRE_WRITE_MAX + 16 + 8];
    uint8_t mac_data[7 + sizeof tx];
    uint8_t rx[513];
    if (s->counter == UINT16_MAX || header_size > 8 || input_size > NFC_DESFIRE_WRITE_MAX) {
        flipper_desfire_clear(s);
        return -2;
    }
    uint8_t *data = malloc(cap + 39);
    if (!data) {
        return -1;
    }
    memcpy(tx, header, header_size);
    if (input_size) {
        memcpy(tx + header_size, input, input_size);
    }
    size_t size = header_size + input_size;
    int result = -2;
    size_t total = 0;
    if (!ev2_request(s, tx, header_size, input_size, mode, mac_data, &size)) {
        goto done;
    }
    s->counter++;
    const uint8_t more = 0xaf;
    const uint8_t *command = tx;
    result = -1;
    for (unsigned round = 0; round < 256; round++) {
        size_t n;
        if (!frame(s, command, size, rx, sizeof rx, &n) || !n) {
            break;
        }
        if (rx[0] && rx[0] != more) {
            result = rx[0];
            break;
        }
        if (n - 1 > cap + 32 - total) {
            break;
        }
        memcpy(data + 7 + total, rx + 1, n - 1);
        total += n - 1;
        if (!rx[0]) {
            if (mode) {
                result = -2;
                if (!ev2_response(s, mode, data, &total)) {
                    break;
                }
            }
            if (total > cap) {
                result = -1;
                break;
            }
            if (total) {
                memcpy(out, data + 7, total);
            }
            *got = total;
            result = 0;
            break;
        }
        command = &more;
        size = 1;
    }
done:
    mbedtls_platform_zeroize(data, cap + 39);
    free(data);
    mbedtls_platform_zeroize(tx, sizeof tx);
    mbedtls_platform_zeroize(mac_data, sizeof mac_data);
    mbedtls_platform_zeroize(rx, sizeof rx);
    if (result) {
        flipper_desfire_clear(s);
    }
    return result;
}

int flipper_desfire_ev2_write(
    flipper_desfire_t *s, uint8_t file, uint32_t offset, uint8_t mode, const uint8_t *data, size_t length)
{
    if (!s || !s->authenticated || !s->ev2 || file > 31 || offset > 0xffffff || !data || !length ||
        length > NFC_DESFIRE_WRITE_MAX || (mode != 0 && mode != 1 && mode != 3)) {
        return -1;
    }
    uint8_t header[] = {0x8d, file, (uint8_t)offset, (uint8_t)(offset >> 8), (uint8_t)(offset >> 16),
        (uint8_t)length, (uint8_t)(length >> 8), (uint8_t)(length >> 16)};
    size_t got = 0;
    return ev2_command(s, header, sizeof header, mode, data, length, NULL, 0, &got);
}

int flipper_desfire_ev2_transaction(flipper_desfire_t *s, bool commit)
{
    if (!s || !s->ev2 || !s->authenticated) {
        return -1;
    }
    const uint8_t cmd[] = {commit ? 0xc7 : 0xa7, 0};
    size_t got = 0;
    return ev2_command(s, cmd, commit ? sizeof cmd : 1, 1, NULL, 0, NULL, 0, &got);
}

/* The read commands this session layer knows how to protect. */
static bool read_command_known(uint8_t command)
{
    switch (command) {
    case 0x60:
    case 0x6e:
    case 0x45:
    case 0x64:
    case 0x6a:
    case 0x5a:
    case 0x6f:
    case 0xf5:
    case 0xbd:
    case 0x6c:
    case 0xbb:
        return true;
    default:
        return false;
    }
}

static size_t expected_length(const uint8_t *tx, size_t size, size_t cap)
{
    size_t expected = 0;
    if (tx[0] == 0xbd && size == 8) {
        expected = (size_t)tx[5] | (size_t)tx[6] << 8 | (size_t)tx[7] << 16;
    } else if (tx[0] == 0x6c) {
        expected = 4;
    } else if (tx[0] == 0xbb) {
        expected = cap;
    }
    return expected;
}

/* File data operations carry the EV2 opcodes; authenticated directory commands use MACed mode. */
static int ev2_read(
    flipper_desfire_t *s, const uint8_t *tx, size_t size, uint8_t mode, uint8_t *out, size_t cap, size_t *got)
{
    if (size > 8) {
        return -1;
    }
    uint8_t header[8];
    memcpy(header, tx, size);
    if (tx[0] == 0xbd) {
        header[0] = 0xad;
    } else if (tx[0] == 0xbb) {
        header[0] = 0xab;
    } else if (tx[0] != 0x6c) {
        mode = 1;
    }
    return ev2_command(s, header, size, mode, NULL, 0, out, cap, got);
}

int flipper_desfire_read_command(
    flipper_desfire_t *s, const uint8_t *tx, size_t size, uint8_t mode, uint8_t *out, size_t cap, size_t *got)
{
    if (!s || !tx || !size || !out || !got || cap > 16384 || (mode != 0 && mode != 1 && mode != 3)) {
        return -1;
    }
    if (!read_command_known(tx[0])) {
        return -1;
    }
    *got = 0;
    uint8_t mac[16];
    size_t expected = expected_length(tx, size, cap);
    if (expected > cap) {
        return -1;
    }
    if (s->ev2) {
        /* SelectApplication ends the session. File data operations carry the
         * EV2 opcodes; authenticated directory commands use MACed mode. */
        if (tx[0] == 0x5a) {
            flipper_desfire_clear(s);
        } else {
            return ev2_read(s, tx, size, mode, out, cap, got);
        }
    }
    if (s->authenticated && !s->d40 && !flipper_desfire_cmac(s, tx, size, mac)) {
        return -2;
    }
    uint8_t *data = malloc(cap + 32);
    if (!data) {
        return -1;
    }
    uint8_t rx[513];
    uint8_t more = 0xaf;
    size_t total = 0;
    int result = -1;
    for (unsigned round = 0; round < 256; round++) {
        size_t n = 0;
        if (!frame(s, tx, size, rx, sizeof rx, &n) || !n) {
            break;
        }
        if (rx[0] && rx[0] != 0xaf) {
            result = rx[0];
            break;
        }
        if (n - 1 > cap + 32 - total) {
            break;
        }
        memcpy(data + total, rx + 1, n - 1);
        total += n - 1;
        if (!rx[0]) {
            if (!unprotect(s, mode, data, &total, expected)) {
                result = -2;
                break;
            }
            if (total > cap) {
                break;
            }
            memcpy(out, data, total);
            *got = total;
            result = 0;
            break;
        }
        tx = &more;
        size = 1;
    }
    mbedtls_platform_zeroize(data, cap + 32);
    free(data);
    if (result) {
        flipper_desfire_clear(s);
    }
    return result;
}
