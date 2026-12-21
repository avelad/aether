/*
 * AES-128, CBC decryption and CMAC (wm_aes.h). Written from FIPS-197 and
 * RFC 4493; the S-box is computed from its definition (the multiplicative
 * inverse in GF(2^8) and the affine map) the first time a key is set.
 */
#include "wm_aes.h"

#include <string.h>

static uint8_t s_sbox[256];
static uint8_t s_inv[256];

static uint8_t xtime(uint8_t x)
{
    return (uint8_t)((x << 1) ^ ((x & 0x80) ? 0x1B : 0));
}

static uint8_t gmul(uint8_t a, uint8_t b)
{
    uint8_t p = 0;
    while (b) {
        if (b & 1) {
            p ^= a;
        }
        a = xtime(a);
        b >>= 1;
    }
    return p;
}

static uint8_t rotl8(uint8_t x, int s)
{
    return (uint8_t)((x << s) | (x >> (8 - s)));
}

/* FIPS-197 5.1.1: the inverse in GF(2^8), then the affine transformation. */
static void tables(void)
{
    if (s_sbox[0] == 0x63) {
        return;
    }
    for (int i = 0; i < 256; i++) {
        uint8_t inv = 0;
        for (int j = 1; j < 256 && i; j++) {
            if (gmul((uint8_t)i, (uint8_t)j) == 1) {
                inv = (uint8_t)j;
                break;
            }
        }
        const uint8_t s = (uint8_t)(inv ^ rotl8(inv, 1) ^ rotl8(inv, 2) ^ rotl8(inv, 3) ^ rotl8(inv, 4) ^ 0x63);
        s_sbox[i] = s;
        s_inv[s] = (uint8_t)i;
    }
}

void wm_aes_init(wm_aes_t *a, const uint8_t key[16])
{
    tables();
    memcpy(a->rk, key, 16);
    uint8_t rcon = 1;
    for (int i = 16; i < 176; i += 4) {
        uint8_t t[4];
        memcpy(t, a->rk + i - 4, 4);
        if (i % 16 == 0) {
            const uint8_t t0 = t[0];
            t[0] = (uint8_t)(s_sbox[t[1]] ^ rcon);
            t[1] = s_sbox[t[2]];
            t[2] = s_sbox[t[3]];
            t[3] = s_sbox[t0];
            rcon = xtime(rcon);
        }
        for (int k = 0; k < 4; k++) {
            a->rk[i + k] = (uint8_t)(a->rk[i - 16 + k] ^ t[k]);
        }
    }
}

static void add_key(uint8_t s[16], const uint8_t *rk)
{
    for (int i = 0; i < 16; i++) {
        s[i] ^= rk[i];
    }
}

/* The state is column-major, as the block's bytes: s[r + 4c]. */
static void shift_rows(uint8_t s[16], int inverse)
{
    uint8_t t[16];
    for (int c = 0; c < 4; c++) {
        for (int r = 0; r < 4; r++) {
            const int from = inverse ? (c - r + 4) % 4 : (c + r) % 4;
            t[r + 4 * c] = s[r + 4 * from];
        }
    }
    memcpy(s, t, 16);
}

static void mix_columns(uint8_t s[16], int inverse)
{
    static const uint8_t fwd[4] = {2, 3, 1, 1};
    static const uint8_t inv[4] = {14, 11, 13, 9};
    const uint8_t *m = inverse ? inv : fwd;
    for (int c = 0; c < 4; c++) {
        uint8_t col[4];
        memcpy(col, s + 4 * c, 4);
        for (int r = 0; r < 4; r++) {
            s[r + 4 * c] = (uint8_t)(gmul(col[0], m[(4 - r) % 4]) ^ gmul(col[1], m[(5 - r) % 4]) ^
                                     gmul(col[2], m[(6 - r) % 4]) ^ gmul(col[3], m[(7 - r) % 4]));
        }
    }
}

void wm_aes_encrypt(const wm_aes_t *a, const uint8_t in[16], uint8_t out[16])
{
    uint8_t s[16];
    memcpy(s, in, 16);
    add_key(s, a->rk);
    for (int round = 1; round <= 10; round++) {
        for (int i = 0; i < 16; i++) {
            s[i] = s_sbox[s[i]];
        }
        shift_rows(s, 0);
        if (round < 10) {
            mix_columns(s, 0);
        }
        add_key(s, a->rk + 16 * round);
    }
    memcpy(out, s, 16);
}

void wm_aes_decrypt(const wm_aes_t *a, const uint8_t in[16], uint8_t out[16])
{
    uint8_t s[16];
    memcpy(s, in, 16);
    add_key(s, a->rk + 160);
    for (int round = 9; round >= 0; round--) {
        shift_rows(s, 1);
        for (int i = 0; i < 16; i++) {
            s[i] = s_inv[s[i]];
        }
        add_key(s, a->rk + 16 * round);
        if (round > 0) {
            mix_columns(s, 1);
        }
    }
    memcpy(out, s, 16);
}

void wm_aes_cbc_decrypt(const wm_aes_t *a, const uint8_t iv[16], const uint8_t *in, uint8_t *out, size_t n)
{
    uint8_t prev[16];
    memcpy(prev, iv, 16);
    for (size_t at = 0; at + 16 <= n; at += 16) {
        uint8_t c[16];
        uint8_t p[16];
        memcpy(c, in + at, 16);
        wm_aes_decrypt(a, c, p);
        for (int i = 0; i < 16; i++) {
            out[at + i] = (uint8_t)(p[i] ^ prev[i]);
        }
        memcpy(prev, c, 16);
    }
}

/* RFC 4493 2.3: the subkey is the doubling of L in GF(2^128). */
static void dbl(uint8_t k[16])
{
    const uint8_t carry = (uint8_t)(k[0] >> 7);
    for (int i = 0; i < 15; i++) {
        k[i] = (uint8_t)((k[i] << 1) | (k[i + 1] >> 7));
    }
    k[15] = (uint8_t)((k[15] << 1) ^ (carry ? 0x87 : 0));
}

void wm_aes_cmac(const uint8_t key[16], const uint8_t *msg, size_t n, uint8_t mac[16])
{
    wm_aes_t a;
    wm_aes_init(&a, key);
    uint8_t k1[16] = {0};
    wm_aes_encrypt(&a, k1, k1);
    dbl(k1);
    uint8_t k2[16];
    memcpy(k2, k1, 16);
    dbl(k2);

    const size_t blocks = n ? (n + 15) / 16 : 1;
    const int complete = n && n % 16 == 0;
    uint8_t x[16] = {0};
    for (size_t b = 0; b < blocks; b++) {
        uint8_t m[16] = {0};
        const size_t at = b * 16;
        const size_t take = n - at < 16 ? n - at : 16;
        memcpy(m, msg + at, take);
        if (b == blocks - 1) {
            if (complete) {
                for (int i = 0; i < 16; i++) {
                    m[i] ^= k1[i];
                }
            } else {
                m[take] = 0x80;
                for (int i = 0; i < 16; i++) {
                    m[i] ^= k2[i];
                }
            }
        }
        for (int i = 0; i < 16; i++) {
            x[i] ^= m[i];
        }
        wm_aes_encrypt(&a, x, x);
    }
    memcpy(mac, x, 16);
}
