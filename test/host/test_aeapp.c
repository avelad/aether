/* components/aeapp against RFC 8032's Ed25519 vectors and against packages
 * test/host/test_aeapp.py writes with tools/apps/aeapp.py (whose signer is
 * itself checked against the same vectors and OpenSSL).
 *
 * usage: test_aeapp <dir> <trusted key hex>   (dir holds the packages) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "aeapp.h"

static int s_fail;

static void check(const char *what, int ok)
{
    printf("  %s %s\n", ok ? "ok  " : "FAIL", what);
    s_fail += !ok;
}

static void hex(const char *s, uint8_t *out, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        unsigned b = 0;
        sscanf(s + 2 * i, "%2x", &b);
        out[i] = (uint8_t)b;
    }
}

/* RFC 8032 section 7.1, TEST 1-3: public key, message, signature. */
static const char *const RFC[3][3] = {
    {"d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a", "",
        "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e065224901555fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe"
        "24655141438e7a100b"},
    {"3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c", "72",
        "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302a"
        "eeb00d291612bb0c00"},
    {"fc51cd8e6218a1a38da47ed00230f0580816ed13ba3303ac5deb911548908025", "af82",
        "6291d657deec24024827e69c3abe01a30ce548a284743a445e3680d7db5ac3ac18ff9b538d16f290ae67f760984dc6594a7c15e9716ed2"
        "8dc027beceea1ec40a"},
};

static aeapp_err_t open_verify(const char *dir, const char *name, const uint8_t key[32], aeapp_t *pkg, FILE **f)
{
    char path[512];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    *f = fopen(path, "rb");
    if (!*f) {
        return AEAPP_E_IO;
    }
    const aeapp_err_t e = aeapp_open(pkg, *f);
    return e != AEAPP_OK ? e : aeapp_verify(pkg, (const uint8_t (*)[32])key, 1);
}

int main(int argc, char **argv)
{
    if (argc != 3) {
        return 2;
    }
    for (int i = 0; i < 3; i++) {
        uint8_t key[32], sig[64], msg[2];
        const size_t n = strlen(RFC[i][1]) / 2;
        hex(RFC[i][0], key, 32);
        hex(RFC[i][1], msg, n);
        hex(RFC[i][2], sig, 64);
        char what[48];
        snprintf(what, sizeof what, "RFC 8032 TEST %d verifies", i + 1);
        check(what, aeapp_ed25519_verify(sig, key, msg, n));
        sig[10] ^= 1;
        snprintf(what, sizeof what, "RFC 8032 TEST %d, one bit off, does not", i + 1);
        check(what, !aeapp_ed25519_verify(sig, key, msg, n));
    }

    uint8_t key[32];
    hex(argv[2], key, 32);
    aeapp_t pkg;
    FILE *f;
    check("good package verifies", open_verify(argv[1], "good.aeapp", key, &pkg, &f) == AEAPP_OK);
    aeapp_entry_t e;
    check("manifest.json found", aeapp_find(&pkg, "manifest.json", &e));
    char *m = aeapp_read(&pkg, &e, 8192);
    check("manifest.json reads back", m && strstr(m, "\"id\": \"good\"") != NULL);
    free(m);
    check("app.elf is 1000 bytes", aeapp_find(&pkg, "app.elf", &e) && e.size == 1000);
    check("no icon.png in it", !aeapp_find(&pkg, "icon.png", &e));
    check("a 1000-byte entry is too big for 999", aeapp_find(&pkg, "app.elf", &e) && !aeapp_read(&pkg, &e, 999));
    fclose(f);

    uint8_t other[32];
    memcpy(other, key, 32);
    other[0] ^= 1;
    check("an untrusted key is refused", open_verify(argv[1], "good.aeapp", other, &pkg, &f) == AEAPP_E_UNTRUSTED);
    fclose(f);
    check("one byte of code changed: bad signature",
        open_verify(argv[1], "tampered.aeapp", key, &pkg, &f) == AEAPP_E_SIGNATURE);
    fclose(f);
    check("signed by another key: untrusted", open_verify(argv[1], "foreign.aeapp", key, &pkg, &f) == AEAPP_E_UNTRUSTED);
    fclose(f);
    const char *const malformed[] = {"truncated.aeapp", "duplicate.aeapp", "badname.aeapp", "newer.aeapp",
        "short.aeapp", "overrun.aeapp"};
    for (size_t i = 0; i < sizeof malformed / sizeof malformed[0]; i++) {
        char what[64];
        snprintf(what, sizeof what, "%s is malformed", malformed[i]);
        check(what, open_verify(argv[1], malformed[i], key, &pkg, &f) == AEAPP_E_FORMAT);
        if (f) {
            fclose(f);
        }
    }
    printf(s_fail ? "aeapp: %d FAILED\n" : "aeapp: all passed\n", s_fail);
    return s_fail != 0;
}
