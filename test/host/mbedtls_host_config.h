/* The smallest mbedTLS that can run test_mesh_pkc on a laptop.
 *
 * Without it, cipher_wrap.c compiles against the default configuration and
 * drags in ARIA, Camellia, ChaCha and everything else the library can do — none
 * of which this test or the firmware uses. This lists exactly what direct
 * message encryption needs, which doubles as the answer to "what must the
 * device's sdkconfig keep enabled".
 */
#define MBEDTLS_AES_C
#define MBEDTLS_CCM_C
#define MBEDTLS_CIPHER_C
#define MBEDTLS_SHA256_C
#define MBEDTLS_BIGNUM_C
#define MBEDTLS_ECP_C
#define MBEDTLS_ECP_DP_CURVE25519_ENABLED
