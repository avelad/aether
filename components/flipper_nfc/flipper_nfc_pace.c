#include "flipper_nfc_passport_i.h"
#include "flipper_nfc_file_i.h"
#include <mbedtls/ecp.h>
#include <mbedtls/platform_util.h>
#include <mbedtls/sha1.h>
#include <string.h>

/* BSI TR-03110 part 3: ECDH Generic Mapping with AES-128. */
static const uint8_t pace_oid[] = {4, 0, 0x7f, 0, 7, 2, 2, 4, 2, 2};

static unsigned pace_parameter(const uint8_t *p, size_t size)
{
    unsigned tag;
    const uint8_t *item;
    size_t length;
    if (!flipper_nfc_iso_tlv(&p, &size, &tag, &item, &length) || tag != 0x31 || size) {
        return 0;
    }
    unsigned preferred = 0;
    p = item;
    size = length;
    while (size) {
        if (!flipper_nfc_iso_tlv(&p, &size, &tag, &item, &length) || tag != 0x30) {
            return 0;
        }
        const uint8_t *value;
        size_t n;
        if (!flipper_nfc_iso_tlv(&item, &length, &tag, &value, &n) || tag != 6) {
            return 0;
        }
        if (n != sizeof pace_oid || memcmp(value, pace_oid, n) != 0) {
            continue;
        }
        if (!flipper_nfc_iso_tlv(&item, &length, &tag, &value, &n) || tag != 2 || n != 1 || *value != 2) {
            continue;
        }
        if (!flipper_nfc_iso_tlv(&item, &length, &tag, &value, &n) || tag != 2 || n != 1 || length) {
            continue;
        }
        if (*value == 13) {
            return 13;
        }
        if (*value == 12) {
            preferred = 12;
        }
    }
    return preferred;
}

static unsigned card_access(const flipper_type4_io_t *io)
{
    const uint8_t select[] = {0, 0xa4, 2, 0x0c, 2, 1, 0x1c};
    const uint8_t read[] = {0, 0xb0, 0, 0, 4};
    uint8_t data[258];
    size_t n;
    if (!flipper_passport_apdu(io, select, sizeof select, data, sizeof data, &n) ||
        !flipper_passport_apdu(io, read, sizeof read, data, sizeof data, &n) || n != 4 || data[0] != 0x31) {
        return 0;
    }
    size_t header = 2;
    size_t length = data[1];
    if (length == 0x81) {
        header = 3;
        length = data[2];
    } else if (length == 0x82) {
        header = 4;
        length = (size_t)data[2] << 8 | data[3];
    } else if (length >= 0x80) {
        return 0;
    }
    size_t end = header + length;
    if (end < 4 || end > 256) {
        return 0;
    }
    for (size_t offset = 4; offset < end;) {
        size_t take = end - offset;
        if (take > 128) {
            take = 128;
        }
        const uint8_t read_next[] = {0, 0xb0, offset >> 8, offset, take};
        if (!flipper_passport_apdu(
                io, read_next, sizeof read_next, data + offset, sizeof data - offset, &n) ||
            n != take) {
            return 0;
        }
        offset += take;
    }
    return pace_parameter(data, end);
}

static bool pace_ga(const flipper_type4_io_t *io, bool last, uint8_t tag, const uint8_t *data, size_t size,
    uint8_t expected_tag, uint8_t *out, size_t expected)
{
    uint8_t tx[75] = {last ? 0 : 0x10, 0x86, 0, 0};
    uint8_t rx[256];
    tx[4] = size ? size + 4 : 2;
    tx[5] = 0x7c;
    if (size) {
        tx[6] = size + 2;
        tx[7] = tag;
        tx[8] = size;
        memcpy(tx + 9, data, size);
    }
    size_t n;
    if (!flipper_passport_apdu(io, tx, 6 + tx[4], rx, sizeof rx, &n)) {
        return false;
    }
    const uint8_t *p = rx;
    const uint8_t *body;
    const uint8_t *value;
    size_t length;
    size_t value_size;
    unsigned actual;
    if (!flipper_nfc_iso_tlv(&p, &n, &actual, &body, &length) || actual != 0x7c || n ||
        !flipper_nfc_iso_tlv(&body, &length, &actual, &value, &value_size) || actual != expected_tag ||
        value_size != expected) {
        return false;
    }
    memcpy(out, value, expected);
    /* The chip may append current and previous certification authority references. */
    unsigned previous = 0x86;
    while (last && length) {
        if (!flipper_nfc_iso_tlv(&body, &length, &actual, &value, &value_size) || actual <= previous ||
            actual > 0x88 || !value_size || value_size > 16) {
            return false;
        }
        previous = actual;
    }
    return !length;
}

static bool kdf(const uint8_t *secret, size_t size, unsigned counter, uint8_t out[16])
{
    uint8_t input[36] = {0};
    uint8_t digest[20];
    memcpy(input, secret, size);
    input[size + 3] = counter;
    bool ok = mbedtls_sha1(input, size + 4, digest) == 0;
    if (ok) {
        memcpy(out, digest, 16);
    }
    mbedtls_platform_zeroize(input, sizeof input);
    mbedtls_platform_zeroize(digest, sizeof digest);
    return ok;
}

static int random_bytes(void *context, unsigned char *out, size_t size)
{
    const flipper_type4_io_t *io = context;
    if (io->stop && *io->stop) {
        return -1;
    }
    io->random(io->random_context, out, size);
    return 0;
}

static bool write_point(mbedtls_ecp_group *group, const mbedtls_ecp_point *point, uint8_t out[65])
{
    size_t size = 0;
    return !mbedtls_ecp_point_write_binary(group, point, MBEDTLS_ECP_PF_UNCOMPRESSED, &size, out, 65) &&
           size == 65;
}

static bool read_point(mbedtls_ecp_group *group, mbedtls_ecp_point *point, const uint8_t data[65])
{
    return data[0] == 4 && !mbedtls_ecp_point_read_binary(group, point, data, 65) &&
           !mbedtls_ecp_check_pubkey(group, point);
}

static bool token(const uint8_t mac_key[16], const uint8_t public_key[65], uint8_t out[8])
{
    uint8_t encoded[82] = {0x7f, 0x49, 79, 6, sizeof pace_oid};
    memcpy(encoded + 5, pace_oid, sizeof pace_oid);
    encoded[15] = 0x86;
    encoded[16] = 65;
    memcpy(encoded + 17, public_key, 65);
    return flipper_passport_cmac(mac_key, encoded, sizeof encoded, out);
}

static bool agree(
    const flipper_type4_io_t *io, unsigned parameter, uint8_t nonce[16], PassportSession *session)
{
    mbedtls_ecp_group group;
    mbedtls_ecp_point mapped;
    mbedtls_ecp_point local;
    mbedtls_ecp_point peer;
    mbedtls_ecp_point shared;
    mbedtls_ecp_point nonce_g;
    mbedtls_mpi scalar;
    mbedtls_mpi s;
    mbedtls_mpi one;
    mbedtls_ecp_group_init(&group);
    mbedtls_ecp_point_init(&mapped);
    mbedtls_ecp_point_init(&local);
    mbedtls_ecp_point_init(&peer);
    mbedtls_ecp_point_init(&shared);
    mbedtls_ecp_point_init(&nonce_g);
    mbedtls_mpi_init(&scalar);
    mbedtls_mpi_init(&s);
    mbedtls_mpi_init(&one);
    uint8_t sent[65];
    uint8_t reply[65];
    uint8_t secret[32];
    uint8_t ours[8];
    uint8_t theirs[8];
    mbedtls_ecp_group_id id = parameter == 13 ? MBEDTLS_ECP_DP_BP256R1 : MBEDTLS_ECP_DP_SECP256R1;
    bool ok = !mbedtls_ecp_group_load(&group, id) &&
              !mbedtls_ecp_gen_privkey(&group, &scalar, random_bytes, (void *)io) &&
              !mbedtls_ecp_mul(&group, &local, &scalar, &group.G, random_bytes, (void *)io) &&
              write_point(&group, &local, sent) &&
              pace_ga(io, false, 0x81, sent, sizeof sent, 0x82, reply, sizeof reply) &&
              memcmp(sent, reply, sizeof sent) != 0 && read_point(&group, &peer, reply) &&
              !mbedtls_ecp_mul(&group, &shared, &scalar, &peer, random_bytes, (void *)io) &&
              !mbedtls_mpi_read_binary(&s, nonce, 16) &&
              !mbedtls_ecp_mul(&group, &nonce_g, &s, &group.G, random_bytes, (void *)io) &&
              !mbedtls_mpi_lset(&one, 1) &&
              !mbedtls_ecp_muladd(&group, &mapped, &one, &nonce_g, &one, &shared) &&
              !mbedtls_ecp_check_pubkey(&group, &mapped) &&
              !mbedtls_ecp_gen_privkey(&group, &scalar, random_bytes, (void *)io) &&
              !mbedtls_ecp_mul(&group, &local, &scalar, &mapped, random_bytes, (void *)io) &&
              write_point(&group, &local, sent) &&
              pace_ga(io, false, 0x83, sent, sizeof sent, 0x84, reply, sizeof reply) &&
              memcmp(sent, reply, sizeof sent) != 0 && read_point(&group, &peer, reply) &&
              !mbedtls_ecp_mul(&group, &shared, &scalar, &peer, random_bytes, (void *)io) &&
              !mbedtls_mpi_write_binary(&shared.MBEDTLS_PRIVATE(X), secret, sizeof secret) &&
              kdf(secret, sizeof secret, 1, session->enc) && kdf(secret, sizeof secret, 2, session->mac) &&
              token(session->mac, reply, ours) && token(session->mac, sent, theirs) &&
              pace_ga(io, true, 0x85, ours, sizeof ours, 0x86, reply, sizeof theirs);
    uint8_t diff = 0;
    if (ok) {
        for (unsigned i = 0; i < sizeof theirs; i++) {
            diff |= theirs[i] ^ reply[i];
        }
    }
    mbedtls_platform_zeroize(secret, sizeof secret);
    mbedtls_platform_zeroize(ours, sizeof ours);
    mbedtls_platform_zeroize(theirs, sizeof theirs);
    mbedtls_mpi_free(&one);
    mbedtls_mpi_free(&s);
    mbedtls_mpi_free(&scalar);
    mbedtls_ecp_point_free(&nonce_g);
    mbedtls_ecp_point_free(&shared);
    mbedtls_ecp_point_free(&peer);
    mbedtls_ecp_point_free(&local);
    mbedtls_ecp_point_free(&mapped);
    mbedtls_ecp_group_free(&group);
    return ok && !diff;
}

bool flipper_pace_authenticate(const flipper_type4_io_t *io, PassportSession *session)
{
    unsigned parameter = card_access(io);
    if (!parameter) {
        return false;
    }
    bool can = io->request->iso_pace_can[0] != 0;
    uint8_t mse[] = {0, 0x22, 0xc1, 0xa4, 18, 0x80, sizeof pace_oid, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x83, 1,
        can ? 2 : 1, 0x84, 1, parameter};
    memcpy(mse + 7, pace_oid, sizeof pace_oid);
    uint8_t response[32];
    uint8_t encrypted[16];
    uint8_t nonce[16];
    uint8_t key[16];
    uint8_t hash[20];
    uint8_t zero[16] = {0};
    size_t n;
    bool ok = flipper_passport_apdu(io, mse, sizeof mse, response, sizeof response, &n) &&
              pace_ga(io, false, 0, NULL, 0, 0x80, encrypted, sizeof encrypted) &&
              (can ? kdf(io->request->iso_pace_can, 6, 3, key)
                   : !mbedtls_sha1(io->request->iso_bac_mrz, NFC_ISO_BAC_MRZ_SIZE, hash) &&
                          kdf(hash, 20, 3, key)) &&
              flipper_passport_aes(key, false, zero, encrypted, nonce, 16) &&
              agree(io, parameter, nonce, session);
    if (ok) {
        session->aes = true;
        memset(session->ssc, 0, sizeof session->ssc);
    }
    mbedtls_platform_zeroize(key, sizeof key);
    mbedtls_platform_zeroize(hash, sizeof hash);
    mbedtls_platform_zeroize(nonce, sizeof nonce);
    return ok;
}
