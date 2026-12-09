/* Chip Authentication (ICAO Doc 9303 part 11 §6.2, BSI TR-03110 part 3
 * §3.4.1): an ECDH agreement with the chip's static key from DG14 replaces
 * the session keys. Only the chip holding the matching private key derives
 * them, so a clone that copied the files fails the next response MAC. */
#include "flipper_nfc_chip_auth.h"
#include "flipper_nfc_passport_i.h"
#include <mbedtls/asn1.h>
#include <mbedtls/bignum.h>
#include <mbedtls/des.h>
#include <mbedtls/ecp.h>
#include <mbedtls/oid.h>
#include <mbedtls/platform_util.h>
#include <mbedtls/sha1.h>
#include <string.h>

/* id-CA-ECDH-3DES-CBC-CBC and id-CA-ECDH-AES-CBC-CMAC-128 (TR-03110 part 3 A.1.1.2). */
static const uint8_t oid_ca_ecdh[] = {0x04, 0x00, 0x7f, 0x00, 0x07, 0x02, 0x02, 0x03, 0x02};
/* id-PK-ECDH (TR-03110 part 3 A.1.1.2). */
static const uint8_t oid_pk_ecdh[] = {0x04, 0x00, 0x7f, 0x00, 0x07, 0x02, 0x02, 0x01, 0x02};

typedef struct {
    const uint8_t *p;
    size_t n;
} der_t;

static bool take(const uint8_t **at, const uint8_t *end, int tag, der_t *value)
{
    unsigned char *p = (unsigned char *)*at;
    size_t length;
    if (p >= end || (tag >= 0 && *p != tag)) {
        return false;
    }
    p++;
    if (mbedtls_asn1_get_len(&p, end, &length)) {
        return false;
    }
    if (value) {
        value->p = p;
        value->n = length;
    }
    *at = p + length;
    return true;
}

static bool small_integer(der_t value, unsigned *out)
{
    if (!value.n || value.n > 2) {
        return false;
    }
    *out = value.n == 1 ? value.p[0] : (unsigned)value.p[0] << 8 | value.p[1];
    return true;
}

/* An explicit prime-curve ECParameters (TR-03111 §4.1.1), matched to the
 * named group with the same prime, coefficient b and order. */
static mbedtls_ecp_group_id explicit_curve(der_t params)
{
    static const mbedtls_ecp_group_id candidates[] = {MBEDTLS_ECP_DP_BP256R1, MBEDTLS_ECP_DP_SECP256R1,
        MBEDTLS_ECP_DP_BP384R1, MBEDTLS_ECP_DP_SECP384R1, MBEDTLS_ECP_DP_BP512R1, MBEDTLS_ECP_DP_SECP521R1,
        MBEDTLS_ECP_DP_SECP224R1, MBEDTLS_ECP_DP_SECP192R1};
    der_t seq;
    der_t field;
    der_t curve;
    der_t prime;
    der_t b;
    der_t order;
    const uint8_t *p = params.p;
    if (!take(&p, params.p + params.n, 0x30, &seq)) {
        return MBEDTLS_ECP_DP_NONE;
    }
    p = seq.p;
    const uint8_t *end = seq.p + seq.n;
    if (!take(&p, end, MBEDTLS_ASN1_INTEGER, NULL) || !take(&p, end, 0x30, &field) ||
        !take(&p, end, 0x30, &curve) || !take(&p, end, MBEDTLS_ASN1_OCTET_STRING, NULL) ||
        !take(&p, end, MBEDTLS_ASN1_INTEGER, &order)) {
        return MBEDTLS_ECP_DP_NONE;
    }
    const uint8_t *f = field.p;
    const uint8_t *c = curve.p;
    if (!take(&f, field.p + field.n, MBEDTLS_ASN1_OID, NULL) ||
        !take(&f, field.p + field.n, MBEDTLS_ASN1_INTEGER, &prime) ||
        !take(&c, curve.p + curve.n, MBEDTLS_ASN1_OCTET_STRING, NULL) ||
        !take(&c, curve.p + curve.n, MBEDTLS_ASN1_OCTET_STRING, &b)) {
        return MBEDTLS_ECP_DP_NONE;
    }
    mbedtls_ecp_group_id found = MBEDTLS_ECP_DP_NONE;
    mbedtls_mpi value[3];
    for (unsigned i = 0; i < 3; i++) {
        mbedtls_mpi_init(&value[i]);
    }
    if (!mbedtls_mpi_read_binary(&value[0], prime.p, prime.n) && !mbedtls_mpi_read_binary(&value[1], b.p, b.n) &&
        !mbedtls_mpi_read_binary(&value[2], order.p, order.n)) {
        for (unsigned i = 0; i < sizeof candidates / sizeof *candidates && found == MBEDTLS_ECP_DP_NONE; i++) {
            mbedtls_ecp_group group;
            mbedtls_ecp_group_init(&group);
            if (!mbedtls_ecp_group_load(&group, candidates[i]) && !mbedtls_mpi_cmp_mpi(&group.P, &value[0]) &&
                !mbedtls_mpi_cmp_mpi(&group.B, &value[1]) && !mbedtls_mpi_cmp_mpi(&group.N, &value[2])) {
                found = candidates[i];
            }
            mbedtls_ecp_group_free(&group);
        }
    }
    for (unsigned i = 0; i < 3; i++) {
        mbedtls_mpi_free(&value[i]);
    }
    return found;
}

/* SubjectPublicKeyInfo of an EC key: its group and uncompressed point. */
static bool public_key(der_t info, flipper_chip_auth_t *out)
{
    der_t algorithm;
    der_t oid;
    der_t bits;
    const uint8_t *p = info.p;
    const uint8_t *end = info.p + info.n;
    if (!take(&p, end, 0x30, &algorithm) || !take(&p, end, MBEDTLS_ASN1_BIT_STRING, &bits) || bits.n < 2 ||
        bits.p[0] != 0 || bits.n - 1 > sizeof out->point) {
        return false;
    }
    const uint8_t *a = algorithm.p;
    if (!take(&a, algorithm.p + algorithm.n, MBEDTLS_ASN1_OID, &oid)) {
        return false;
    }
    der_t params = {a, (size_t)(algorithm.p + algorithm.n - a)};
    if (params.n && *params.p == MBEDTLS_ASN1_OID) {
        der_t named;
        const uint8_t *q = params.p;
        mbedtls_asn1_buf buf;
        if (!take(&q, params.p + params.n, MBEDTLS_ASN1_OID, &named)) {
            return false;
        }
        buf = (mbedtls_asn1_buf){.tag = MBEDTLS_ASN1_OID, .len = named.n, .p = (unsigned char *)named.p};
        if (mbedtls_oid_get_ec_grp(&buf, &out->curve)) {
            return false;
        }
    } else {
        out->curve = explicit_curve(params);
    }
    memcpy(out->point, bits.p + 1, bits.n - 1);
    out->point_size = bits.n - 1;
    return out->curve != MBEDTLS_ECP_DP_NONE;
}

bool flipper_chip_auth_parse(const uint8_t *dg14, size_t size, flipper_chip_auth_t *out)
{
    der_t file;
    der_t set;
    const uint8_t *p = dg14;
    memset(out, 0, sizeof *out);
    if (!take(&p, dg14 + size, 0x6e, &file)) {
        return false;
    }
    p = file.p;
    if (!take(&p, file.p + file.n, 0x31, &set)) {
        return false;
    }
    bool have_key = false;
    unsigned key_id = 0;
    bool key_has_id = false;
    for (p = set.p; p < set.p + set.n;) {
        der_t info;
        der_t oid;
        der_t value;
        if (!take(&p, set.p + set.n, 0x30, &info)) {
            return false;
        }
        const uint8_t *q = info.p;
        const uint8_t *end = info.p + info.n;
        if (!take(&q, end, MBEDTLS_ASN1_OID, &oid)) {
            continue;
        }
        if (oid.n == sizeof oid_ca_ecdh + 1 && !memcmp(oid.p, oid_ca_ecdh, sizeof oid_ca_ecdh) &&
            (oid.p[sizeof oid_ca_ecdh] == 1 || oid.p[sizeof oid_ca_ecdh] == 2) && !out->protocol_size) {
            /* ChipAuthenticationInfo: protocol, version, keyId OPTIONAL. */
            memcpy(out->protocol, oid.p, oid.n);
            out->protocol_size = oid.n;
            out->aes = oid.p[sizeof oid_ca_ecdh] == 2;
            if (take(&q, end, MBEDTLS_ASN1_INTEGER, NULL) && take(&q, end, MBEDTLS_ASN1_INTEGER, &value) &&
                small_integer(value, &out->key_id)) {
                out->has_key_id = true;
            }
        } else if (oid.n == sizeof oid_pk_ecdh && !memcmp(oid.p, oid_pk_ecdh, sizeof oid_pk_ecdh) && !have_key) {
            /* ChipAuthenticationPublicKeyInfo: protocol, key, keyId OPTIONAL. */
            der_t spki = {q, 0};
            if (!take(&q, end, 0x30, NULL)) {
                continue;
            }
            spki.n = (size_t)(q - spki.p);
            der_t spki_body;
            const uint8_t *s = spki.p;
            if (!take(&s, spki.p + spki.n, 0x30, &spki_body) || !public_key(spki_body, out)) {
                continue;
            }
            have_key = true;
            if (take(&q, end, MBEDTLS_ASN1_INTEGER, &value) && small_integer(value, &key_id)) {
                key_has_id = true;
            }
        }
    }
    if (out->has_key_id && key_has_id && out->key_id != key_id) {
        return false;
    }
    if (!out->has_key_id && key_has_id) {
        out->key_id = key_id;
        out->has_key_id = true;
    }
    return have_key && out->protocol_size;
}

static int rng(void *context, unsigned char *out, size_t size)
{
    const flipper_type4_io_t *io = context;
    io->random(io->random_context, out, size);
    return 0;
}

/* TR-03110 part 3 A.2.3: SHA-1 of the secret and a 32-bit counter. */
static bool kdf(const uint8_t *secret, size_t size, unsigned counter, uint8_t out[16], bool des)
{
    uint8_t input[72];
    uint8_t hash[20];
    if (size > sizeof input - 4) {
        return false;
    }
    memcpy(input, secret, size);
    input[size] = 0;
    input[size + 1] = 0;
    input[size + 2] = 0;
    input[size + 3] = counter;
    bool ok = !mbedtls_sha1(input, size + 4, hash);
    memcpy(out, hash, 16);
    if (des) {
        mbedtls_des_key_set_parity(out);
        mbedtls_des_key_set_parity(out + 8);
    }
    mbedtls_platform_zeroize(input, sizeof input);
    mbedtls_platform_zeroize(hash, sizeof hash);
    return ok;
}

/* An ephemeral key pair on the chip's curve; the shared secret is the x
 * coordinate of the agreement with the chip's static key. */
static bool agree(const flipper_type4_io_t *io, const flipper_chip_auth_t *ca, uint8_t *ephemeral,
    size_t *ephemeral_size, uint8_t *secret, size_t *secret_size)
{
    mbedtls_ecp_group group;
    mbedtls_ecp_point chip;
    mbedtls_ecp_point local;
    mbedtls_ecp_point shared;
    mbedtls_mpi scalar;
    mbedtls_ecp_group_init(&group);
    mbedtls_ecp_point_init(&chip);
    mbedtls_ecp_point_init(&local);
    mbedtls_ecp_point_init(&shared);
    mbedtls_mpi_init(&scalar);
    size_t written = 0;
    bool ok = !mbedtls_ecp_group_load(&group, ca->curve) &&
              !mbedtls_ecp_point_read_binary(&group, &chip, ca->point, ca->point_size) &&
              !mbedtls_ecp_check_pubkey(&group, &chip) &&
              !mbedtls_ecp_gen_privkey(&group, &scalar, rng, (void *)io) &&
              !mbedtls_ecp_mul(&group, &local, &scalar, &group.G, rng, (void *)io) &&
              !mbedtls_ecp_point_write_binary(
                  &group, &local, MBEDTLS_ECP_PF_UNCOMPRESSED, &written, ephemeral, FLIPPER_CHIP_AUTH_POINT_MAX) &&
              !mbedtls_ecp_mul(&group, &shared, &scalar, &chip, rng, (void *)io);
    if (ok) {
        *ephemeral_size = written;
        *secret_size = mbedtls_mpi_size(&group.P);
        ok = !mbedtls_mpi_write_binary(&shared.MBEDTLS_PRIVATE(X), secret, *secret_size);
    }
    mbedtls_mpi_free(&scalar);
    mbedtls_ecp_point_free(&shared);
    mbedtls_ecp_point_free(&local);
    mbedtls_ecp_point_free(&chip);
    mbedtls_ecp_group_free(&group);
    return ok;
}

uint8_t flipper_chip_auth_run(const flipper_type4_io_t *io, PassportSession *session,
    const flipper_chip_auth_t *ca, const uint8_t check[4])
{
    uint8_t ephemeral[FLIPPER_CHIP_AUTH_POINT_MAX];
    uint8_t secret[66];
    size_t ephemeral_size;
    size_t secret_size;
    if (!agree(io, ca, ephemeral, &ephemeral_size, secret, &secret_size) ||
        ephemeral_size + 2 > FLIPPER_PASSPORT_SECURE_MAX) {
        mbedtls_platform_zeroize(secret, sizeof secret);
        return NFC_CHECK_UNSUPPORTED;
    }
    uint8_t data[FLIPPER_PASSPORT_SECURE_MAX];
    size_t n = 0;
    bool sent;
    if (ca->aes) {
        /* MSE:Set AT for Chip Authentication, then GENERAL AUTHENTICATE
         * with the ephemeral key; the chip answers an empty 7C. */
        const uint8_t set_at[] = {0x0c, 0x22, 0x41, 0xa4};
        const uint8_t authenticate[] = {0x0c, 0x86, 0x00, 0x00};
        data[n++] = 0x80;
        data[n++] = ca->protocol_size;
        memcpy(data + n, ca->protocol, ca->protocol_size);
        n += ca->protocol_size;
        if (ca->has_key_id) {
            data[n++] = 0x84;
            data[n++] = 1;
            data[n++] = ca->key_id;
        }
        uint8_t reply[2];
        sent = flipper_passport_secure(io, session, set_at, data, n, false, 0, NULL, 0);
        n = 0;
        data[n++] = 0x7c;
        data[n++] = ephemeral_size + 2;
        data[n++] = 0x80;
        data[n++] = ephemeral_size;
        memcpy(data + n, ephemeral, ephemeral_size);
        n += ephemeral_size;
        sent = sent && n <= FLIPPER_PASSPORT_SECURE_MAX &&
               flipper_passport_secure(io, session, authenticate, data, n, true, 0, reply, sizeof reply) &&
               reply[0] == 0x7c && reply[1] == 0;
    } else {
        /* MSE:Set KAT carries the ephemeral key for the 3DES variant. */
        const uint8_t set_kat[] = {0x0c, 0x22, 0x41, 0xa6};
        data[n++] = 0x91;
        data[n++] = ephemeral_size;
        memcpy(data + n, ephemeral, ephemeral_size);
        n += ephemeral_size;
        if (ca->has_key_id) {
            data[n++] = 0x84;
            data[n++] = 1;
            data[n++] = ca->key_id;
        }
        sent = n <= FLIPPER_PASSPORT_SECURE_MAX && flipper_passport_secure(io, session, set_kat, data, n, false, 0, NULL, 0);
    }
    if (!sent) {
        mbedtls_platform_zeroize(secret, sizeof secret);
        return NFC_CHECK_NOT_DONE;
    }
    /* Both sides now restart secure messaging with the derived keys. */
    PassportSession next = {.aes = ca->aes};
    bool derived = kdf(secret, secret_size, 1, next.enc, !ca->aes) && kdf(secret, secret_size, 2, next.mac, !ca->aes);
    mbedtls_platform_zeroize(secret, sizeof secret);
    mbedtls_platform_zeroize(session, sizeof *session);
    if (!derived) {
        return NFC_CHECK_NOT_DONE;
    }
    *session = next;
    mbedtls_platform_zeroize(&next, sizeof next);
    const uint8_t select[] = {0x0c, 0xa4, 0x02, 0x0c};
    const uint8_t dg1[] = {0x01, 0x01};
    uint8_t head[4];
    bool proved = flipper_passport_secure(io, session, select, dg1, sizeof dg1, false, 0, NULL, 0) &&
                  flipper_passport_read_binary(io, session, 0, head, sizeof head) && !memcmp(head, check, 4);
    return proved ? NFC_CHECK_OK : NFC_CHECK_FAILED;
}
