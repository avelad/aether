/* Passive Authentication against an OpenSSL-made CSCA -> DS -> EF.SOD chain
 * (generate_nfc_sod_vectors.py): RSA PKCS#1 v1.5 and RSASSA-PSS signers, a
 * PSS-signed Document Signer certificate, and each way the chain can fail. */
#include "flipper_nfc_passport_auth.h"
#include "fixtures/nfc-sod-vectors.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const flipper_csca_key_t keys[] = {
    {"CSCA OTHER", other_subject, sizeof other_subject, other_modulus, sizeof other_modulus, 65537},
    {"CSCA TEST", csca_subject, sizeof csca_subject, csca_modulus, sizeof csca_modulus, 65537},
};
/* Right subject, wrong key: what a forged country certificate looks like. */
static const flipper_csca_key_t impostor[] = {
    {"CSCA TEST", csca_subject, sizeof csca_subject, other_modulus, sizeof other_modulus, 65537},
};

static nfc_passport_t check(const uint8_t *sod, size_t size, const uint8_t *dg2, const flipper_csca_key_t *k,
    size_t n)
{
    const flipper_passport_group_t groups[] = {{1, sod_dg1, sizeof sod_dg1}, {2, dg2, sizeof sod_dg2}};
    nfc_passport_t out = {0};
    flipper_passport_verify(sod, size, groups, 2, k, n, &out);
    return out;
}

int main(void)
{
    nfc_passport_t r = check(sod_pkcs1, sizeof sod_pkcs1, sod_dg2, keys, 2);
    assert(r.hashes == NFC_CHECK_OK && r.signature == NFC_CHECK_OK && r.csca == NFC_CHECK_OK);
    assert(!strcmp(r.csca_name, "CSCA TEST"));
    r = check(sod_pss, sizeof sod_pss, sod_dg2, keys, 2);
    assert(r.hashes == NFC_CHECK_OK && r.signature == NFC_CHECK_OK && r.csca == NFC_CHECK_OK);

    /* A changed data group no longer matches its signed hash. */
    uint8_t dg2[sizeof sod_dg2];
    memcpy(dg2, sod_dg2, sizeof dg2);
    dg2[sizeof dg2 - 1] ^= 1;
    r = check(sod_pkcs1, sizeof sod_pkcs1, dg2, keys, 2);
    assert(r.hashes == NFC_CHECK_FAILED && r.signature == NFC_CHECK_OK);

    /* A group the security object does not list is not signed. */
    const flipper_passport_group_t extra[] = {{14, sod_dg1, sizeof sod_dg1}};
    nfc_passport_t e = {0};
    flipper_passport_verify(sod_pkcs1, sizeof sod_pkcs1, extra, 1, keys, 2, &e);
    assert(e.hashes == NFC_CHECK_FAILED);

    /* Flipping a bit of the signature breaks it; the chain is unaffected. */
    uint8_t *sod = malloc(sizeof sod_pkcs1);
    memcpy(sod, sod_pkcs1, sizeof sod_pkcs1);
    sod[sizeof sod_pkcs1 - 1] ^= 1;
    r = check(sod, sizeof sod_pkcs1, sod_dg2, keys, 2);
    assert(r.hashes == NFC_CHECK_OK && r.signature == NFC_CHECK_FAILED && r.csca == NFC_CHECK_OK);
    free(sod);

    /* Unknown issuer, and a key that claims the issuer's name but did not sign. */
    r = check(sod_pkcs1, sizeof sod_pkcs1, sod_dg2, keys, 1);
    assert(r.signature == NFC_CHECK_OK && r.csca == NFC_CHECK_UNKNOWN && !r.csca_name[0]);
    r = check(sod_pkcs1, sizeof sod_pkcs1, sod_dg2, impostor, 1);
    assert(r.csca == NFC_CHECK_FAILED);

    /* No SOD, or a truncated one. */
    r = check(NULL, 0, sod_dg2, keys, 2);
    assert(r.hashes == NFC_CHECK_NOT_DONE && r.signature == NFC_CHECK_NOT_DONE);
    r = check(sod_pkcs1, 100, sod_dg2, keys, 2);
    assert(r.hashes == NFC_CHECK_UNSUPPORTED && r.signature == NFC_CHECK_NOT_DONE);

    /* The built-in Spanish keys load as RSA-4096 with the standard exponent. */
    assert(flipper_csca_key_count == 3 && flipper_csca_keys[0].modulus_size == 512);
    puts("Passive Authentication: PKCS#1 and PSS signers, PSS chain, tampered group, signature, unknown and "
         "impostor CSCA vectors passed");
}
