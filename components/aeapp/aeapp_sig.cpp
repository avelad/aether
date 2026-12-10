/* The .aeapp signature check (aeapp.h), on the Ed25519 and SHA-512 carried
 * verbatim in libraries/meshtastic-crypto -- the same code Meshtastic signs
 * and verifies with. */
#include "aeapp.h"

#include <cstdlib>
#include <cstring>

#include "Ed25519.h"
#include "SHA512.h"

static const char DOMAIN[12] = {'A', 'E', 'A', 'P', 'P', '-', 'S', 'I', 'G', '-', 'v', '1'};

extern "C" bool aeapp_ed25519_verify(const uint8_t sig[AEAPP_SIG], const uint8_t key[AEAPP_KEY], const void *msg,
    size_t len)
{
    return Ed25519::verify(sig, key, msg, len);
}

extern "C" aeapp_err_t aeapp_verify(const aeapp_t *pkg, const uint8_t (*trusted)[AEAPP_KEY], size_t count)
{
    bool known = false;
    for (size_t i = 0; i < count && !known; i++) {
        known = memcmp(trusted[i], pkg->key, AEAPP_KEY) == 0;
    }
    if (!known) {
        return AEAPP_E_UNTRUSTED;
    }
    if (fseek(pkg->f, 0, SEEK_SET) != 0) {
        return AEAPP_E_IO;
    }
    const size_t chunk = 4096;
    uint8_t *buf = static_cast<uint8_t *>(malloc(chunk));
    if (!buf) {
        return AEAPP_E_IO;
    }
    SHA512 sha;
    uint32_t left = pkg->content_end;
    while (left > 0) {
        const size_t n = left < chunk ? left : chunk;
        if (fread(buf, 1, n, pkg->f) != n) {
            free(buf);
            return AEAPP_E_IO;
        }
        sha.update(buf, n);
        left -= (uint32_t)n;
    }
    free(buf);
    uint8_t msg[sizeof DOMAIN + SHA512::HASH_SIZE];
    memcpy(msg, DOMAIN, sizeof DOMAIN);
    sha.finalize(msg + sizeof DOMAIN, SHA512::HASH_SIZE);
    return Ed25519::verify(pkg->sig, pkg->key, msg, sizeof msg) ? AEAPP_OK : AEAPP_E_SIGNATURE;
}
