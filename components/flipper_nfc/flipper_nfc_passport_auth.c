/* Passive Authentication. EF.SOD is a CMS SignedData (RFC 5652) whose
 * content is the LDS Security Object (ICAO Doc 9303 part 10 §4.6.2.2). */
#include "flipper_nfc_passport_auth.h"
#include <mbedtls/asn1.h>
#include <mbedtls/bignum.h>
#include <mbedtls/ecdsa.h>
#include <mbedtls/md.h>
#include <mbedtls/oid.h>
#include <mbedtls/pk.h>
#include <mbedtls/platform_util.h>
#include <mbedtls/rsa.h>
#include <mbedtls/x509_crt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const uint8_t *p;
    size_t n;
} der_t;

static const uint8_t oid_signed_data[] = {0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x07, 0x02};
static const uint8_t oid_message_digest[] = {0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x09, 0x04};
static const uint8_t oid_rsa[] = {0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x01};
static const uint8_t oid_pss[] = {0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x0a};
/* BSI TR-03111 ecdsa-plain-signatures: r || s instead of a DER sequence. */
static const uint8_t oid_ecdsa_plain[] = {0x04, 0x00, 0x7f, 0x00, 0x07, 0x01, 0x01, 0x04, 0x01};

/* Takes one element with `tag`, giving its value and, optionally, the whole
 * encoding. Pass tag -1 to take whatever comes next. */
static bool take(const uint8_t **at, const uint8_t *end, int tag, der_t *value, der_t *raw)
{
    unsigned char *p = (unsigned char *)*at;
    const uint8_t *start = *at;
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
    if (raw) {
        raw->p = start;
        raw->n = (size_t)(*at - start);
    }
    return true;
}

static bool same(der_t a, const uint8_t *b, size_t n)
{
    return a.n == n && !memcmp(a.p, b, n);
}

static bool hash(mbedtls_md_type_t md, const uint8_t *data, size_t size, uint8_t out[MBEDTLS_MD_MAX_SIZE])
{
    const mbedtls_md_info_t *info = mbedtls_md_info_from_type(md);
    return info && !mbedtls_md(info, data, size, out);
}

static bool md_of(der_t oid, mbedtls_md_type_t *md)
{
    mbedtls_asn1_buf buf = {.tag = MBEDTLS_ASN1_OID, .len = oid.n, .p = (unsigned char *)oid.p};
    return !mbedtls_oid_get_md_alg(&buf, md);
}

/* AlgorithmIdentifier: its OID and the parameters that follow it. */
static bool algorithm(const uint8_t **at, const uint8_t *end, der_t *oid, der_t *params)
{
    der_t seq;
    if (!take(at, end, 0x30, &seq, NULL)) {
        return false;
    }
    const uint8_t *p = seq.p;
    if (!take(&p, seq.p + seq.n, MBEDTLS_ASN1_OID, oid, NULL)) {
        return false;
    }
    params->p = p;
    params->n = (size_t)(seq.p + seq.n - p);
    return true;
}

typedef struct {
    der_t content, certificate, digest, attributes, signature_oid, signature_params, signature;
} sod_t;

static bool parse_sod(const uint8_t *data, size_t size, sod_t *s)
{
    der_t outer;
    der_t info;
    der_t wrapped;
    der_t signed_data;
    der_t encap;
    der_t content;
    der_t oid;
    der_t certificates;
    der_t signers;
    der_t signer;
    der_t ignored;
    const uint8_t *p = data;
    if (!take(&p, data + size, 0x77, &outer, NULL)) {
        return false;
    }
    p = outer.p;
    if (!take(&p, outer.p + outer.n, 0x30, &info, NULL)) {
        return false;
    }
    p = info.p;
    const uint8_t *end = info.p + info.n;
    if (!take(&p, end, MBEDTLS_ASN1_OID, &oid, NULL) || !same(oid, oid_signed_data, sizeof oid_signed_data) ||
        !take(&p, end, 0xa0, &wrapped, NULL)) {
        return false;
    }
    p = wrapped.p;
    if (!take(&p, wrapped.p + wrapped.n, 0x30, &signed_data, NULL)) {
        return false;
    }
    p = signed_data.p;
    end = signed_data.p + signed_data.n;
    if (!take(&p, end, MBEDTLS_ASN1_INTEGER, &ignored, NULL) || !take(&p, end, 0x31, &ignored, NULL) ||
        !take(&p, end, 0x30, &encap, NULL)) {
        return false;
    }
    const uint8_t *q = encap.p;
    if (!take(&q, encap.p + encap.n, MBEDTLS_ASN1_OID, &oid, NULL) ||
        !take(&q, encap.p + encap.n, 0xa0, &content, NULL)) {
        return false;
    }
    q = content.p;
    if (!take(&q, content.p + content.n, MBEDTLS_ASN1_OCTET_STRING, &s->content, NULL)) {
        return false;
    }
    s->certificate = (der_t){0};
    if (p < end && *p == 0xa0) {
        if (!take(&p, end, 0xa0, &certificates, NULL)) {
            return false;
        }
        q = certificates.p;
        if (!take(&q, certificates.p + certificates.n, 0x30, NULL, &s->certificate)) {
            return false;
        }
    }
    if (p < end && *p == 0xa1 && !take(&p, end, 0xa1, NULL, NULL)) {
        return false;
    }
    if (!take(&p, end, 0x31, &signers, NULL)) {
        return false;
    }
    p = signers.p;
    if (!take(&p, signers.p + signers.n, 0x30, &signer, NULL)) {
        return false;
    }
    p = signer.p;
    end = signer.p + signer.n;
    der_t params;
    return take(&p, end, MBEDTLS_ASN1_INTEGER, NULL, NULL) && take(&p, end, -1, NULL, NULL) &&
           algorithm(&p, end, &s->digest, &params) && take(&p, end, 0xa0, NULL, &s->attributes) &&
           algorithm(&p, end, &s->signature_oid, &s->signature_params) &&
           take(&p, end, MBEDTLS_ASN1_OCTET_STRING, &s->signature, NULL);
}

/* The messageDigest attribute of the signed attributes. */
static bool message_digest(der_t attributes, der_t *digest)
{
    const uint8_t *p = attributes.p;
    der_t set;
    if (!take(&p, attributes.p + attributes.n, 0xa0, &set, NULL)) {
        return false;
    }
    p = set.p;
    while (p < set.p + set.n) {
        der_t attribute;
        der_t oid;
        der_t values;
        if (!take(&p, set.p + set.n, 0x30, &attribute, NULL)) {
            return false;
        }
        const uint8_t *a = attribute.p;
        const uint8_t *end = attribute.p + attribute.n;
        if (take(&a, end, MBEDTLS_ASN1_OID, &oid, NULL) &&
            same(oid, oid_message_digest, sizeof oid_message_digest) && take(&a, end, 0x31, &values, NULL)) {
            a = values.p;
            return take(&a, values.p + values.n, MBEDTLS_ASN1_OCTET_STRING, digest, NULL);
        }
    }
    return false;
}

/* RFC 4055 RSASSA-PSS-params; absent fields take SHA-1, MGF1-SHA-1 and 20. */
static bool pss_params(der_t params, mbedtls_md_type_t *md, mbedtls_pk_rsassa_pss_options *options)
{
    *md = MBEDTLS_MD_SHA1;
    options->mgf1_hash_id = MBEDTLS_MD_SHA1;
    options->expected_salt_len = 20;
    der_t seq;
    const uint8_t *p = params.p;
    if (!params.n) {
        return true;
    }
    if (!take(&p, params.p + params.n, 0x30, &seq, NULL)) {
        return false;
    }
    p = seq.p;
    const uint8_t *end = seq.p + seq.n;
    der_t field;
    der_t oid;
    der_t inner;
    if (p < end && *p == 0xa0) {
        const uint8_t *f;
        if (!take(&p, end, 0xa0, &field, NULL)) {
            return false;
        }
        f = field.p;
        if (!algorithm(&f, field.p + field.n, &oid, &inner) || !md_of(oid, md)) {
            return false;
        }
    }
    if (p < end && *p == 0xa1) {
        const uint8_t *f;
        der_t mgf_params;
        der_t mgf_hash;
        if (!take(&p, end, 0xa1, &field, NULL)) {
            return false;
        }
        f = field.p;
        if (!algorithm(&f, field.p + field.n, &oid, &mgf_params)) {
            return false;
        }
        f = mgf_params.p;
        mbedtls_md_type_t mgf;
        if (!algorithm(&f, mgf_params.p + mgf_params.n, &mgf_hash, &inner) || !md_of(mgf_hash, &mgf)) {
            return false;
        }
        options->mgf1_hash_id = mgf;
    }
    if (p < end && *p == 0xa2) {
        const uint8_t *f;
        der_t salt;
        if (!take(&p, end, 0xa2, &field, NULL)) {
            return false;
        }
        f = field.p;
        if (!take(&f, field.p + field.n, MBEDTLS_ASN1_INTEGER, &salt, NULL) || !salt.n || salt.n > 2) {
            return false;
        }
        options->expected_salt_len = salt.n == 1 ? salt.p[0] : salt.p[0] << 8 | salt.p[1];
    }
    return true;
}

/* r || s from a plain ECDSA signature, checked against the key's group. */
static int verify_plain_ecdsa(
    mbedtls_pk_context *pk, const uint8_t *digest, size_t digest_size, const uint8_t *sig, size_t sig_size)
{
    if (mbedtls_pk_get_type(pk) != MBEDTLS_PK_ECKEY || sig_size % 2) {
        return -1;
    }
    const mbedtls_ecp_keypair *key = mbedtls_pk_ec(*pk);
    mbedtls_mpi r;
    mbedtls_mpi s;
    mbedtls_mpi_init(&r);
    mbedtls_mpi_init(&s);
    int rc = mbedtls_mpi_read_binary(&r, sig, sig_size / 2);
    if (!rc) {
        rc = mbedtls_mpi_read_binary(&s, sig + sig_size / 2, sig_size / 2);
    }
    if (!rc) {
        rc = mbedtls_ecdsa_verify((mbedtls_ecp_group *)&key->MBEDTLS_PRIVATE(grp), digest, digest_size,
            &key->MBEDTLS_PRIVATE(Q), &r, &s);
    }
    mbedtls_mpi_free(&r);
    mbedtls_mpi_free(&s);
    return rc;
}

/* The Document Signer's signature over the DER of the signed attributes,
 * re-tagged as the SET OF they are (RFC 5652 §5.4). */
static uint8_t signer_signature(const sod_t *s, mbedtls_md_type_t digest_md, mbedtls_pk_context *pk)
{
    mbedtls_md_type_t md = digest_md;
    mbedtls_pk_type_t type = MBEDTLS_PK_NONE;
    mbedtls_pk_rsassa_pss_options pss;
    const void *options = NULL;
    bool plain = false;
    mbedtls_asn1_buf oid = {.tag = MBEDTLS_ASN1_OID, .len = s->signature_oid.n, .p = (unsigned char *)s->signature_oid.p};
    if (same(s->signature_oid, oid_rsa, sizeof oid_rsa)) {
        type = MBEDTLS_PK_RSA;
    } else if (same(s->signature_oid, oid_pss, sizeof oid_pss)) {
        if (!pss_params(s->signature_params, &md, &pss)) {
            return NFC_CHECK_UNSUPPORTED;
        }
        type = MBEDTLS_PK_RSASSA_PSS;
        options = &pss;
    } else if (s->signature_oid.n == sizeof oid_ecdsa_plain + 1 &&
               !memcmp(s->signature_oid.p, oid_ecdsa_plain, sizeof oid_ecdsa_plain)) {
        static const mbedtls_md_type_t plain_md[] = {MBEDTLS_MD_NONE, MBEDTLS_MD_SHA1, MBEDTLS_MD_SHA224,
            MBEDTLS_MD_SHA256, MBEDTLS_MD_SHA384, MBEDTLS_MD_SHA512};
        const uint8_t index = s->signature_oid.p[sizeof oid_ecdsa_plain];
        if (!index || index >= sizeof plain_md / sizeof *plain_md) {
            return NFC_CHECK_UNSUPPORTED;
        }
        md = plain_md[index];
        plain = true;
    } else if (mbedtls_oid_get_sig_alg(&oid, &md, &type) || type == MBEDTLS_PK_RSASSA_PSS) {
        return NFC_CHECK_UNSUPPORTED;
    }

    uint8_t digest[MBEDTLS_MD_MAX_SIZE];
    uint8_t *attributes = malloc(s->attributes.n);
    if (!attributes) {
        return NFC_CHECK_NOT_DONE;
    }
    memcpy(attributes, s->attributes.p, s->attributes.n);
    attributes[0] = 0x31;
    const bool hashed = hash(md, attributes, s->attributes.n, digest);
    free(attributes);
    if (!hashed) {
        return NFC_CHECK_UNSUPPORTED;
    }
    const size_t size = mbedtls_md_get_size(mbedtls_md_info_from_type(md));
    int rc;
    if (plain) {
        rc = verify_plain_ecdsa(pk, digest, size, s->signature.p, s->signature.n);
    } else if (type == MBEDTLS_PK_ECDSA) {
        rc = mbedtls_pk_verify(pk, md, digest, size, s->signature.p, s->signature.n);
    } else {
        rc = mbedtls_pk_verify_ext(type, options, pk, md, digest, size, s->signature.p, s->signature.n);
    }
    return rc ? NFC_CHECK_FAILED : NFC_CHECK_OK;
}

/* The Document Signer certificate against the country signing CA keys. */
static uint8_t chain(const mbedtls_x509_crt *signer, const flipper_csca_key_t *keys, size_t count, char *name,
    size_t name_size)
{
    uint8_t digest[MBEDTLS_MD_MAX_SIZE];
    const mbedtls_md_type_t md = signer->MBEDTLS_PRIVATE(sig_md);
    const mbedtls_pk_type_t type = signer->MBEDTLS_PRIVATE(sig_pk);
    if ((type != MBEDTLS_PK_RSA && type != MBEDTLS_PK_RSASSA_PSS) ||
        !hash(md, signer->tbs.p, signer->tbs.len, digest)) {
        return NFC_CHECK_UNKNOWN;
    }
    const size_t size = mbedtls_md_get_size(mbedtls_md_info_from_type(md));
    uint8_t result = NFC_CHECK_UNKNOWN;
    for (size_t i = 0; i < count && result != NFC_CHECK_OK; i++) {
        const bool named = signer->issuer_raw.len == keys[i].subject_size &&
                           !memcmp(signer->issuer_raw.p, keys[i].subject, keys[i].subject_size);
        uint8_t exponent[4] = {keys[i].exponent >> 24, keys[i].exponent >> 16, keys[i].exponent >> 8,
            keys[i].exponent};
        mbedtls_pk_context pk;
        mbedtls_pk_init(&pk);
        bool verified = !mbedtls_pk_setup(&pk, mbedtls_pk_info_from_type(MBEDTLS_PK_RSA)) &&
                        !mbedtls_rsa_import_raw(mbedtls_pk_rsa(pk), keys[i].modulus, keys[i].modulus_size, NULL, 0,
                            NULL, 0, NULL, 0, exponent, sizeof exponent) &&
                        !mbedtls_rsa_complete(mbedtls_pk_rsa(pk)) &&
                        !mbedtls_pk_verify_ext(type, signer->MBEDTLS_PRIVATE(sig_opts), &pk, md, digest, size,
                            signer->MBEDTLS_PRIVATE(sig).p, signer->MBEDTLS_PRIVATE(sig).len);
        mbedtls_pk_free(&pk);
        if (verified || named) {
            snprintf(name, name_size, "%s", keys[i].name);
        }
        if (verified) {
            result = NFC_CHECK_OK;
        } else if (named) {
            result = NFC_CHECK_FAILED;
        }
    }
    return result;
}

/* Each group's hash against the LDS Security Object. A group the object
 * does not list is a mismatch: the issuer signed no hash for it. */
static uint8_t group_hashes(der_t content, const flipper_passport_group_t *groups, size_t count)
{
    der_t object;
    der_t oid;
    der_t params;
    der_t list;
    const uint8_t *p = content.p;
    mbedtls_md_type_t md;
    if (!take(&p, content.p + content.n, 0x30, &object, NULL)) {
        return NFC_CHECK_UNSUPPORTED;
    }
    p = object.p;
    const uint8_t *end = object.p + object.n;
    if (!take(&p, end, MBEDTLS_ASN1_INTEGER, NULL, NULL) || !algorithm(&p, end, &oid, &params) ||
        !md_of(oid, &md) || !take(&p, end, 0x30, &list, NULL)) {
        return NFC_CHECK_UNSUPPORTED;
    }
    if (!count) {
        return NFC_CHECK_NOT_DONE;
    }
    const size_t size = mbedtls_md_get_size(mbedtls_md_info_from_type(md));
    for (size_t i = 0; i < count; i++) {
        uint8_t digest[MBEDTLS_MD_MAX_SIZE];
        bool matched = false;
        if (!hash(md, groups[i].data, groups[i].size, digest)) {
            return NFC_CHECK_UNSUPPORTED;
        }
        for (const uint8_t *q = list.p; q < list.p + list.n;) {
            der_t entry;
            der_t number;
            der_t value;
            if (!take(&q, list.p + list.n, 0x30, &entry, NULL)) {
                return NFC_CHECK_UNSUPPORTED;
            }
            const uint8_t *e = entry.p;
            if (take(&e, entry.p + entry.n, MBEDTLS_ASN1_INTEGER, &number, NULL) && number.n == 1 &&
                number.p[0] == groups[i].number &&
                take(&e, entry.p + entry.n, MBEDTLS_ASN1_OCTET_STRING, &value, NULL)) {
                matched = value.n == size && !memcmp(value.p, digest, size);
                break;
            }
        }
        if (!matched) {
            return NFC_CHECK_FAILED;
        }
    }
    return NFC_CHECK_OK;
}

void flipper_passport_verify(const uint8_t *sod, size_t sod_size, const flipper_passport_group_t *groups,
    size_t count, const flipper_csca_key_t *keys, size_t key_count, nfc_passport_t *out)
{
    out->hashes = out->signature = out->csca = NFC_CHECK_NOT_DONE;
    out->csca_name[0] = 0;
    sod_t s;
    if (!sod || !parse_sod(sod, sod_size, &s)) {
        out->hashes = sod ? NFC_CHECK_UNSUPPORTED : NFC_CHECK_NOT_DONE;
        return;
    }
    out->hashes = group_hashes(s.content, groups, count);

    mbedtls_md_type_t md;
    der_t claimed;
    uint8_t digest[MBEDTLS_MD_MAX_SIZE];
    if (!md_of(s.digest, &md) || !message_digest(s.attributes, &claimed) || !s.certificate.n ||
        !hash(md, s.content.p, s.content.n, digest)) {
        out->signature = NFC_CHECK_UNSUPPORTED;
        return;
    }
    if (claimed.n != mbedtls_md_get_size(mbedtls_md_info_from_type(md)) || memcmp(claimed.p, digest, claimed.n) != 0) {
        out->signature = NFC_CHECK_FAILED;
        return;
    }
    mbedtls_x509_crt signer;
    mbedtls_x509_crt_init(&signer);
    if (mbedtls_x509_crt_parse_der(&signer, s.certificate.p, s.certificate.n)) {
        out->signature = NFC_CHECK_UNSUPPORTED;
    } else {
        out->signature = signer_signature(&s, md, &signer.pk);
        out->csca = chain(&signer, keys, key_count, out->csca_name, sizeof out->csca_name);
    }
    mbedtls_x509_crt_free(&signer);
}
