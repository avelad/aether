#pragma once
#include <stddef.h>
/* os_fetch_file()'s hash; only os_fetch_text() is under test here. */
typedef struct {
    int unused;
} mbedtls_sha256_context;
#define mbedtls_sha256_init(c)         ((void)(c))
#define mbedtls_sha256_starts(c, is224) ((void)(c))
#define mbedtls_sha256_update(c, p, n) ((void)(c))
#define mbedtls_sha256_finish(c, out)  ((void)(c), (void)(out))
#define mbedtls_sha256_free(c)         ((void)(c))
