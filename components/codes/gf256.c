/*
 * Arithmetic in GF(256), and the Reed-Solomon check bytes built on it.
 *
 * Shared on purpose: QR, Data Matrix and Aztec all use this field, and a future
 * DECODER needs these same tables to run Berlekamp-Massey. Keeping it in its
 * own file is what makes "add a second symbology later" a small job.
 *
 * The field is the one QR specifies: bytes as polynomials modulo
 * x^8 + x^4 + x^3 + x^2 + 1 (0x11d), with 0x02 as the generator element. The
 * log and antilog tables are built at first use rather than baked in as 512
 * bytes of literals -- the loop that builds them is shorter than the table
 * would be, and it cannot disagree with it.
 */
#include "gf256.h"

#include <string.h>

#define GF_PRIM 0x11d

static uint8_t s_exp[512];   /* doubled, so a*b needs no modulo on the sum */
static uint8_t s_log[256];
static bool    s_ready;

void gf_init(void)
{
    if (s_ready) return;
    unsigned x = 1;
    for (int i = 0; i < 255; i++) {
        s_exp[i] = (uint8_t)x;
        s_log[x] = (uint8_t)i;
        x <<= 1;
        if (x & 0x100) x ^= GF_PRIM;
    }
    for (int i = 255; i < 512; i++) s_exp[i] = s_exp[i - 255];
    s_log[0] = 0;               /* never read: gf_mul short-circuits on zero */
    s_ready = true;
}

uint8_t gf_mul(uint8_t a, uint8_t b)
{
    if (a == 0 || b == 0) return 0;
    gf_init();
    return s_exp[(unsigned)s_log[a] + s_log[b]];
}

uint8_t gf_exp(unsigned e)
{
    gf_init();
    return s_exp[e % 255];
}

/* The divisor polynomial for `n` check bytes: (x - r^0)(x - r^1)...(x - r^n-1)
 * with r = 0x02, dropping the leading x^n term which is always 1.
 *
 * `out` holds n coefficients, highest degree first -- the order the remainder
 * loop below wants, which is the only reason to prefer it over the other. */
void gf_rs_divisor(int n, uint8_t *out)
{
    gf_init();
    memset(out, 0, (size_t)n);
    out[n - 1] = 1;                       /* the polynomial "1", to start */

    uint8_t root = 1;
    for (int i = 0; i < n; i++) {
        /* multiply the running product by (x - root) */
        for (int j = 0; j < n; j++) {
            out[j] = gf_mul(out[j], root);
            if (j + 1 < n) out[j] ^= out[j + 1];
        }
        root = gf_mul(root, 0x02);
    }
}

void gf_rs_encode(const uint8_t *data, int len, int n, uint8_t *out)
{
    uint8_t div[GF_RS_MAX];
    gf_rs_divisor(n, div);

    memset(out, 0, (size_t)n);
    for (int i = 0; i < len; i++) {
        uint8_t factor = data[i] ^ out[0];
        memmove(out, out + 1, (size_t)(n - 1));
        out[n - 1] = 0;
        for (int j = 0; j < n; j++) out[j] ^= gf_mul(div[j], factor);
    }
}
