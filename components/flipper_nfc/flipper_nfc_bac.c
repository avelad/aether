#include "flipper_nfc_bac.h"
#include "flipper_nfc_file_i.h"
#include "flipper_nfc_passport_i.h"
#include "flipper_nfc_chip_auth.h"
#include "flipper_nfc_passport_auth.h"
#include "flipper_desfire.h"
#include <mbedtls/aes.h>
#include <mbedtls/des.h>
#include <mbedtls/platform_util.h>
#include <mbedtls/sha1.h>
#include <stdlib.h>
#include <string.h>

const uint8_t flipper_passport_aid[] = {0xa0, 0, 0, 2, 0x47, 0x10, 1};

static bool equal(const uint8_t *a, const uint8_t *b, size_t size)
{
    uint8_t diff = 0;
    for (size_t i = 0; i < size; i++) {
        diff |= a[i] ^ b[i];
    }
    return diff == 0;
}

static bool derive(PassportSession *bac, const uint8_t seed[16])
{
    uint8_t input[20] = {0};
    uint8_t hash[20];
    memcpy(input, seed, 16);
    input[19] = 1;
    bool ok = mbedtls_sha1(input, sizeof input, hash) == 0;
    if (ok) {
        memcpy(bac->enc, hash, 16);
    }
    input[19] = 2;
    ok = ok && mbedtls_sha1(input, sizeof input, hash) == 0;
    if (ok) {
        memcpy(bac->mac, hash, 16);
        for (unsigned i = 0; i < 16; i += 8) {
            mbedtls_des_key_set_parity(bac->enc + i);
            mbedtls_des_key_set_parity(bac->mac + i);
        }
    }
    mbedtls_platform_zeroize(input, sizeof input);
    mbedtls_platform_zeroize(hash, sizeof hash);
    return ok;
}

bool flipper_passport_aes(
    const uint8_t key[16], bool encrypt, uint8_t iv[16], const uint8_t *in, uint8_t *out, size_t size)
{
    mbedtls_aes_context ctx;
    mbedtls_aes_init(&ctx);
    /* ESP-IDF's hardware AES maps both to esp_aes_setkey(); other mbedTLS builds differ. */
    // NOLINTNEXTLINE(bugprone-branch-clone): one function on ESP-IDF
    int rc = encrypt ? mbedtls_aes_setkey_enc(&ctx, key, 128) : mbedtls_aes_setkey_dec(&ctx, key, 128);
    if (!rc) {
        rc = mbedtls_aes_crypt_cbc(
            &ctx, encrypt ? MBEDTLS_AES_ENCRYPT : MBEDTLS_AES_DECRYPT, size, iv, in, out);
    }
    mbedtls_aes_free(&ctx);
    return rc == 0;
}

bool flipper_passport_cmac(const uint8_t key[16], const uint8_t *data, size_t size, uint8_t mac[8])
{
    flipper_desfire_t crypto = {.cipher = NFC_DESFIRE_AES};
    memcpy(crypto.key, key, 16);
    uint8_t full[16];
    bool ok = flipper_desfire_cmac(&crypto, data, size, full);
    if (ok) {
        memcpy(mac, full, 8);
    }
    flipper_desfire_clear(&crypto);
    mbedtls_platform_zeroize(full, sizeof full);
    return ok;
}

static bool crypt(const PassportSession *bac, bool encrypt, const uint8_t *in, uint8_t *out, size_t size)
{
    if (bac->aes) {
        uint8_t zero[16] = {0};
        uint8_t iv[16];
        return flipper_passport_aes(bac->enc, true, zero, bac->ssc, iv, 16) &&
               flipper_passport_aes(bac->enc, encrypt, iv, in, out, size);
    }
    mbedtls_des3_context ctx;
    uint8_t iv[8] = {0};
    mbedtls_des3_init(&ctx);
    int rc = encrypt ? mbedtls_des3_set2key_enc(&ctx, bac->enc) : mbedtls_des3_set2key_dec(&ctx, bac->enc);
    if (!rc) {
        rc = mbedtls_des3_crypt_cbc(
            &ctx, encrypt ? MBEDTLS_DES_ENCRYPT : MBEDTLS_DES_DECRYPT, size, iv, in, out);
    }
    mbedtls_des3_free(&ctx);
    return rc == 0;
}

/* ISO 9797-1 algorithm 3, padding method 2. */
static bool retail_mac(const PassportSession *bac, const uint8_t *data, size_t size, uint8_t mac[8])
{
    mbedtls_des_context ctx;
    uint8_t iv[8] = {0};
    uint8_t block[8] = {0};
    size_t full = size & ~(size_t)7;
    mbedtls_des_init(&ctx);
    int rc = mbedtls_des_setkey_enc(&ctx, bac->mac);
    for (size_t i = 0; !rc && i < full; i += 8) {
        rc = mbedtls_des_crypt_cbc(&ctx, MBEDTLS_DES_ENCRYPT, 8, iv, data + i, mac);
    }
    memcpy(block, data + full, size - full);
    block[size - full] = 0x80;
    if (!rc) {
        rc = mbedtls_des_crypt_cbc(&ctx, MBEDTLS_DES_ENCRYPT, 8, iv, block, mac);
    }
    if (!rc) {
        rc = mbedtls_des_setkey_dec(&ctx, bac->mac + 8);
    }
    if (!rc) {
        rc = mbedtls_des_crypt_ecb(&ctx, iv, block);
    }
    if (!rc) {
        rc = mbedtls_des_setkey_enc(&ctx, bac->mac);
    }
    if (!rc) {
        rc = mbedtls_des_crypt_ecb(&ctx, block, mac);
    }
    mbedtls_des_free(&ctx);
    mbedtls_platform_zeroize(block, sizeof block);
    return rc == 0;
}

bool flipper_passport_apdu(const flipper_type4_io_t *io, const uint8_t *tx, size_t tx_size, uint8_t *rx,
    size_t capacity, size_t *size)
{
    *size = 0;
    if ((io->stop && *io->stop) || !io->exchange(io->context, tx, tx_size, rx, capacity, size) || *size < 2 ||
        *size > capacity || rx[*size - 2] != 0x90 || rx[*size - 1] != 0) {
        return false;
    }
    *size -= 2;
    return true;
}

static bool authenticate(const flipper_type4_io_t *io, PassportSession *bac)
{
    uint8_t hash[20];
    uint8_t send[32];
    uint8_t received[32];
    uint8_t tx[46] = {0, 0x82, 0, 0, 40};
    uint8_t rx[258];
    uint8_t mac[8];
    size_t size;
    const uint8_t select[] = {0, 0xa4, 4, 0x0c, 7, 0xa0, 0, 0, 2, 0x47, 0x10, 1};
    const uint8_t challenge[] = {0, 0x84, 0, 0, 8};
    bool ok = false;
    if (mbedtls_sha1(io->request->iso_bac_mrz, NFC_ISO_BAC_MRZ_SIZE, hash) || !derive(bac, hash) ||
        !flipper_passport_apdu(io, select, sizeof select, rx, sizeof rx, &size) ||
        !flipper_passport_apdu(io, challenge, sizeof challenge, rx, sizeof rx, &size) || size != 8) {
        goto done;
    }
    io->random(io->random_context, send, 8);
    memcpy(send + 8, rx, 8);
    io->random(io->random_context, send + 16, 16);
    tx[45] = 40;
    if (!crypt(bac, true, send, tx + 5, 32) || !retail_mac(bac, tx + 5, 32, tx + 37) ||
        !flipper_passport_apdu(io, tx, sizeof tx, rx, sizeof rx, &size) || size != 40 ||
        !retail_mac(bac, rx, 32, mac) || !equal(mac, rx + 32, 8) || !crypt(bac, false, rx, received, 32) ||
        !equal(received, send + 8, 8) || !equal(received + 8, send, 8)) {
        goto done;
    }
    for (unsigned i = 0; i < 16; i++) {
        hash[i] = send[i + 16] ^ received[i + 16];
    }
    memcpy(bac->ssc, received + 4, 4);
    memcpy(bac->ssc + 4, received + 12, 4);
    ok = derive(bac, hash);
done:
    mbedtls_platform_zeroize(hash, sizeof hash);
    mbedtls_platform_zeroize(send, sizeof send);
    mbedtls_platform_zeroize(received, sizeof received);
    mbedtls_platform_zeroize(tx, sizeof tx);
    return ok;
}

static void advance(PassportSession *bac)
{
    for (unsigned i = bac->aes ? 16 : 8; i && !++bac->ssc[i - 1]; i--) {
    }
}

static bool secure_mac(const PassportSession *session, uint8_t *data, size_t size, uint8_t mac[8])
{
    if (!session->aes) {
        return retail_mac(session, data, size, mac);
    }
    size_t padded = (size + 16) & ~(size_t)15;
    data[size] = 0x80;
    memset(data + size + 1, 0, padded - size - 1);
    return flipper_passport_cmac(session->mac, data, padded, mac);
}

static bool unwrap(PassportSession *bac, bool odd, uint8_t *rx, size_t size, uint8_t *out, size_t expected)
{
    const uint8_t *at = rx;
    const uint8_t *encrypted = NULL;
    const uint8_t *value;
    size_t remaining = size;
    size_t length;
    size_t encrypted_size = 0;
    unsigned tag;
    const unsigned data_tag = odd ? 0x85 : 0x87;
    const size_t indicator = odd ? 0 : 1;
    const size_t block = bac->aes ? 16 : 8;
    if (remaining && *at == data_tag) {
        if (!flipper_nfc_iso_tlv(&at, &remaining, &tag, &value, &length) || length < block + indicator ||
            (!odd && value[0] != 1) || (length - indicator) % block || length > 144 + indicator) {
            return false;
        }
        encrypted = value + indicator;
        encrypted_size = length - indicator;
    }
    if (!flipper_nfc_iso_tlv(&at, &remaining, &tag, &value, &length) || tag != 0x99 || length != 2 ||
        value[0] != 0x90 || value[1] != 0) {
        return false;
    }
    size_t authenticated = (size_t)(at - rx);
    if (!flipper_nfc_iso_tlv(&at, &remaining, &tag, &value, &length) || tag != 0x8e || length != 8 ||
        remaining) {
        return false;
    }
    uint8_t input[192];
    uint8_t mac[8];
    uint8_t plain[144];
    if (authenticated > sizeof input - 2 * block) {
        return false;
    }
    memcpy(input, bac->ssc, block);
    memcpy(input + block, rx, authenticated);
    if (!secure_mac(bac, input, authenticated + block, mac) || !equal(mac, value, 8)) {
        return false;
    }
    if (!expected) {
        return !encrypted;
    }
    bool ok = false;
    if (encrypted && encrypted_size > expected && crypt(bac, false, encrypted, plain, encrypted_size)) {
        size_t at_padding = encrypted_size;
        while (at_padding && !plain[at_padding - 1]) {
            at_padding--;
        }
        ok = at_padding == expected + 1 && plain[expected] == 0x80;
        if (ok) {
            memcpy(out, plain, expected);
        }
    }
    mbedtls_platform_zeroize(plain, sizeof plain);
    return ok;
}

/* ISO 7816-4 secure messaging: data in DO 85/87, Le in DO 97, MAC in DO 8E.
 * `le` is the Le byte to send (0 with `le_present` meaning 256); `length`
 * is the exact plaintext length expected back. */
bool flipper_passport_secure(const flipper_type4_io_t *io, PassportSession *session, const uint8_t header[4],
    const uint8_t *data, size_t data_size, bool le_present, uint8_t le, uint8_t *out, uint8_t length)
{
    uint8_t tx[160] = {0};
    uint8_t input[176] = {0};
    uint8_t rx[258];
    size_t block = session->aes ? 16 : 8;
    size_t objects = 0;
    bool odd = header[1] & 1;
    if (data_size > FLIPPER_PASSPORT_SECURE_MAX) {
        return false;
    }
    memcpy(tx, header, 4);
    advance(session);
    if (data_size) {
        uint8_t padded[FLIPPER_PASSPORT_SECURE_MAX + 16] = {0};
        memcpy(padded, data, data_size);
        padded[data_size] = 0x80;
        size_t encrypted = (data_size + block) & ~(block - 1);
        size_t indicator = odd ? 0 : 1;
        tx[5] = odd ? 0x85 : 0x87;
        tx[6] = encrypted + indicator;
        if (indicator) {
            tx[7] = 1;
        }
        bool ok = crypt(session, true, padded, tx + 7 + indicator, encrypted);
        mbedtls_platform_zeroize(padded, sizeof padded);
        if (!ok) {
            return false;
        }
        objects = 2 + indicator + encrypted;
    }
    if (le_present) {
        tx[5 + objects++] = 0x97;
        tx[5 + objects++] = 1;
        tx[5 + objects++] = le;
    }
    memcpy(input, session->ssc, block);
    memcpy(input + block, header, 4);
    input[block + 4] = 0x80;
    memcpy(input + 2 * block, tx + 5, objects);
    tx[4] = objects + 10;
    tx[5 + objects] = 0x8e;
    tx[6 + objects] = 8;
    if (!secure_mac(session, input, 2 * block + objects, tx + 7 + objects)) {
        return false;
    }
    size_t size;
    if (!flipper_passport_apdu(io, tx, 16 + objects, rx, sizeof rx, &size)) {
        return false;
    }
    advance(session);
    return unwrap(session, odd, rx, size, out, length);
}

static bool secure_command(const flipper_type4_io_t *io, PassportSession *session, const uint8_t header[4],
    const uint8_t *data, size_t data_size, uint8_t *out, uint8_t length)
{
    return flipper_passport_secure(io, session, header, data, data_size, length != 0, length, out, length);
}

bool flipper_passport_read_binary(
    const flipper_type4_io_t *io, PassportSession *session, uint16_t offset, uint8_t *out, uint8_t length)
{
    if (!length || length > 128) {
        return false;
    }
    if (offset < 0x8000) {
        const uint8_t header[] = {0x0c, 0xb0, offset >> 8, offset};
        return secure_command(io, session, header, NULL, 0, out, length);
    }
    /* ISO 7816 READ BINARY with an offset DO and a discretionary data DO. */
    const uint8_t header[] = {0x0c, 0xb1, 0, 0};
    const uint8_t address[] = {0x54, 2, offset >> 8, offset};
    uint8_t response[126];
    bool ok = length <= 124 &&
              secure_command(io, session, header, address, sizeof address, response, length + 2) &&
              response[0] == 0x53 && response[1] == length;
    if (ok) {
        memcpy(out, response + 2, length);
    }
    mbedtls_platform_zeroize(response, sizeof response);
    return ok;
}

static bool passport_select(
    const flipper_type4_io_t *io, PassportSession *session, uint8_t p1, const uint8_t *id, size_t size)
{
    const uint8_t header[] = {0x0c, 0xa4, p1, 0x0c};
    return secure_command(io, session, header, id, size, NULL, 0);
}

static uint8_t *passport_file(const flipper_type4_io_t *io, PassportSession *session, uint8_t fid,
    uint8_t tag, size_t capacity, size_t *size)
{
    const uint8_t id[] = {1, fid};
    uint8_t prefix[4];
    *size = 0;
    if (!passport_select(io, session, 2, id, sizeof id) ||
        !flipper_passport_read_binary(io, session, 0, prefix, sizeof prefix) || prefix[0] != tag) {
        return NULL;
    }
    size_t header = 2;
    size_t body = prefix[1];
    if (body == 0x81) {
        header = 3;
        body = prefix[2];
    } else if (body == 0x82) {
        header = 4;
        body = (size_t)prefix[2] << 8 | prefix[3];
    } else if (body >= 0x80) {
        return NULL;
    }
    const size_t end = header + body;
    if (end < sizeof prefix || end > capacity || end > UINT16_MAX) {
        return NULL;
    }
    uint8_t *data = malloc(end);
    if (!data) {
        return NULL;
    }
    memcpy(data, prefix, sizeof prefix);
    for (size_t offset = sizeof prefix; offset < end;) {
        size_t take = end - offset;
        if (offset < 0x8000) {
            if (take > 128) {
                take = 128;
            }
            if (take > 0x8000 - offset) {
                take = 0x8000 - offset;
            }
        } else if (take > 124) {
            take = 124;
        }
        if (!flipper_passport_read_binary(io, session, offset, data + offset, take)) {
            mbedtls_platform_zeroize(data, offset);
            free(data);
            return NULL;
        }
        offset += take;
        if (fid == 2 && io->progress) {
            *io->progress = 20 + 70 * offset / end;
        }
    }
    *size = end;
    return data;
}

/* Whether EF.COM's tag list (5C) names the data group with `tag`. */
static bool listed(const uint8_t *directory, size_t size, uint8_t tag)
{
    const uint8_t *value;
    size_t length;
    unsigned t;
    if (!flipper_nfc_iso_tlv(&directory, &size, &t, &value, &length) || t != 0x60) {
        return false;
    }
    while (length) {
        const uint8_t *item;
        size_t n;
        if (!flipper_nfc_iso_tlv(&value, &length, &t, &item, &n)) {
            return false;
        }
        if (t == 0x5c) {
            return memchr(item, tag, n) != NULL;
        }
    }
    return false;
}

static void progress(const flipper_type4_io_t *io, unsigned percent)
{
    if (io->progress) {
        *io->progress = percent;
    }
}

static void forget(uint8_t *data, size_t size)
{
    if (data) {
        mbedtls_platform_zeroize(data, size);
        free(data);
    }
}

/* DG1, EF.SOD, DG14 and DG2 in one session; then Passive Authentication
 * and, last because it replaces the session keys, Chip Authentication. */
static void passport_holder(
    const flipper_type4_io_t *io, PassportSession *session, const uint8_t *directory, size_t directory_size)
{
    flipper_passport_capture_t *result = io->passport;
    size_t dg1_size;
    size_t sod_size = 0;
    size_t dg14_size = 0;
    size_t dg2_size = 0;
    uint8_t *dg1 = passport_file(io, session, 1, 0x61, 256, &dg1_size);
    if (!dg1 || !flipper_passport_dg1(dg1, dg1_size, &result->fields)) {
        forget(dg1, dg1 ? dg1_size : 0);
        return;
    }
    progress(io, 10);
    uint8_t *sod = passport_file(io, session, 0x1d, 0x77, 16384, &sod_size);
    progress(io, 15);
    uint8_t *dg14 = listed(directory, directory_size, 0x6e) ? passport_file(io, session, 0x0e, 0x6e, 4096, &dg14_size)
                                                            : NULL;
    progress(io, 20);
    uint8_t *dg2 = passport_file(io, session, 2, 0x75, UINT16_MAX, &dg2_size);

    flipper_passport_group_t groups[3] = {{1, dg1, dg1_size}};
    size_t count = 1;
    if (dg2) {
        groups[count++] = (flipper_passport_group_t){2, dg2, dg2_size};
    }
    if (dg14) {
        groups[count++] = (flipper_passport_group_t){14, dg14, dg14_size};
    }
    flipper_passport_verify(sod, sod_size, groups, count, flipper_csca_keys, flipper_csca_key_count, &result->fields);
    progress(io, 95);

    flipper_chip_auth_t ca;
    result->fields.chip = NFC_CHECK_NOT_DONE;
    if (dg14 && flipper_chip_auth_parse(dg14, dg14_size, &ca)) {
        result->fields.chip = flipper_chip_auth_run(io, session, &ca, dg1);
    } else if (dg14) {
        result->fields.chip = NFC_CHECK_UNSUPPORTED;
    }
    mbedtls_platform_zeroize(&ca, sizeof ca);

    const uint8_t *image;
    size_t bytes;
    if (dg2 && flipper_passport_dg2(dg2, dg2_size, &image, &bytes)) {
        memmove(dg2, image, bytes);
        mbedtls_platform_zeroize(dg2 + bytes, dg2_size - bytes);
        result->image = dg2;
        result->image_size = bytes;
        dg2 = NULL;
    }
    forget(dg1, dg1_size);
    forget(sod, sod_size);
    forget(dg14, dg14_size);
    forget(dg2, dg2_size);
}

bool flipper_passport_directory(const flipper_type4_io_t *io, uint8_t *data, size_t capacity, size_t *size)
{
    if (!io || !io->exchange || !io->request || !io->random || !data || capacity < 4 || !size) {
        return false;
    }
    *size = 0;
    PassportSession bac = {0};
    bool pace = io->request->iso_pace;
    bool ok = pace ? (flipper_pace_authenticate(io, &bac) &&
                         passport_select(io, &bac, 4, flipper_passport_aid, sizeof flipper_passport_aid))
                   : authenticate(io, &bac);
    uint8_t *directory = ok ? passport_file(io, &bac, 0x1e, 0x60, capacity, size) : NULL;
    ok = directory != NULL;
    if (ok) {
        memcpy(data, directory, *size);
        free(directory);
        if (io->passport) {
            passport_holder(io, &bac, data, *size);
        }
    }
    mbedtls_platform_zeroize(&bac, sizeof bac);
    return ok;
}
