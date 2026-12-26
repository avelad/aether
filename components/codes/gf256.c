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
static bool s_ready;

void gf_init(void)
{
    /* Two tasks may get here together, on different cores. Both then write the
     * same values, so all that matters is that nobody sees the flag before the
     * tables it vouches for. */
    if (__atomic_load_n(&s_ready, __ATOMIC_ACQUIRE)) {
        return;
    }
    unsigned x = 1;
    for (int i = 0; i < 255; i++) {
        s_exp[i] = (uint8_t)x;
        s_log[x] = (uint8_t)i;
        x <<= 1;
        if (x & 0x100) {
            x ^= GF_PRIM;
        }
    }
    for (int i = 255; i < 512; i++) {
        s_exp[i] = s_exp[i - 255];
    }
    s_log[0] = 0;               /* never read: gf_mul short-circuits on zero */
    __atomic_store_n(&s_ready, true, __ATOMIC_RELEASE);
}

uint8_t gf_mul(uint8_t a, uint8_t b)
{
    if (a == 0 || b == 0) {
        return 0;
    }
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
            if (j + 1 < n) {
                out[j] ^= out[j + 1];
            }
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
        for (int j = 0; j < n; j++) {
            out[j] ^= gf_mul(div[j], factor);
        }
    }
}

/* --- the other direction -------------------------------------------------- */

/* Everything below works LOWEST degree first -- p[i] is the coefficient of x^i.
 * The encoder above works the other way round because that is what its
 * remainder loop wants; mixing the two conventions in one file is how Forney
 * goes quietly wrong, so the boundary is here and it is stated. */

static uint8_t gf_inv(uint8_t a)
{
    gf_init();
    return gf_exp(255 - s_log[a]);
}

static uint8_t poly_eval_lo(const uint8_t *p, int n, uint8_t x)
{
    uint8_t y = 0;
    uint8_t xp = 1;
    for (int i = 0; i < n; i++) {
        y ^= gf_mul(p[i], xp);
        xp = gf_mul(xp, x);
    }
    return y;
}

/* The received word evaluated at each check root; true when all are zero. */
static bool syndromes(const uint8_t *data, int total, int n, uint8_t *synd)
{
    bool clean = true;
    for (int i = 0; i < n; i++) {
        uint8_t acc = 0;
        for (int j = 0; j < total; j++) {
            acc ^= gf_mul(data[j], gf_exp((unsigned)(i * (total - 1 - j)) % 255));
        }
        synd[i] = acc;
        if (acc) {
            clean = false;
        }
    }
    return clean;
}

/* Berlekamp-Massey: fills the error locator, returns its degree, or -1 when it outgrows the code. */
static int berlekamp(const uint8_t *synd, int n, uint8_t *lam, int *lam_n)
{
    uint8_t prev[GF_RS_MAX + 1] = {1};
    uint8_t tmp[GF_RS_MAX + 1];
    *lam_n = 1;
    int prev_n = 1;
    int l = 0;
    int m = 1;
    uint8_t b = 1;

    for (int r = 0; r < n; r++) {
        uint8_t d = synd[r];
        for (int i = 1; i < *lam_n && i <= r; i++) {
            d ^= gf_mul(lam[i], synd[r - i]);
        }
        if (d == 0) {
            m++;
            continue;
        }

        uint8_t scale = gf_mul(d, gf_inv(b));
        int tn = *lam_n > prev_n + m ? *lam_n : prev_n + m;
        if (tn > GF_RS_MAX) {
            return -1;
        }
        memset(tmp, 0, sizeof tmp);
        memcpy(tmp, lam, (size_t)*lam_n);
        for (int i = 0; i < prev_n; i++) {
            tmp[i + m] ^= gf_mul(prev[i], scale);
        }

        if (2 * l <= r) {
            memcpy(prev, lam, (size_t)*lam_n);
            prev_n = *lam_n;
            l = r + 1 - l;
            b = d;
            m = 1;
        } else {
            m++;
        }
        memcpy(lam, tmp, (size_t)tn);
        *lam_n = tn;
    }
    return l;
}

/* Forney: the magnitude of each located error, corrected in place. */
static bool forney(uint8_t *data, int total, int n, const uint8_t *synd, const uint8_t *lam, int lam_n,
    const int *pos, int np)
{
    /* omega = S * lam, truncated to n terms. */
    uint8_t om[GF_RS_MAX] = {0};
    for (int i = 0; i < n; i++) {
        for (int j = 0; j < lam_n && i + j < n; j++) {
            om[i + j] ^= gf_mul(synd[i], lam[j]);
        }
    }

    for (int k = 0; k < np; k++) {
        uint8_t xinv = gf_exp((unsigned)((255 - pos[k]) % 255));
        uint8_t num = poly_eval_lo(om, n, xinv);
        /* The formal derivative in characteristic 2 keeps only odd terms. */
        uint8_t den = 0;
        uint8_t xp = 1;
        for (int i = 1; i < lam_n; i += 2) {
            den ^= gf_mul(lam[i], xp);
            xp = gf_mul(xp, gf_mul(xinv, xinv));
        }
        if (den == 0) {
            return false;
        }
        uint8_t mag = gf_mul(num, gf_inv(den));
        /* One more factor of x because the syndromes start at a^0. */
        mag = gf_mul(mag, gf_exp((unsigned)pos[k] % 255));
        data[total - 1 - pos[k]] ^= mag;
    }
    return true;
}

bool gf_rs_decode(uint8_t *data, int total, int n)
{
    gf_init();
    if (n <= 0 || n > GF_RS_MAX || total <= n || total > 255) {
        return false;
    }

    /* Syndromes: the received word evaluated at each of the check roots.
     * data[0] is the highest-degree term, so position i from the end has
     * weight a^i. All zero means it is already a codeword, which is the common
     * case and costs one pass to establish. */
    uint8_t synd[GF_RS_MAX] = {0};
    bool clean = syndromes(data, total, n, synd);
    if (clean) {
        return true;
    }

    /* Berlekamp-Massey. lam is the error locator: its roots are the inverses
     * of the positions that are wrong. */
    uint8_t lam[GF_RS_MAX + 1] = {1};
    int lam_n = 1;
    int l = berlekamp(synd, n, lam, &lam_n);
    if (l <= 0 || l > n / 2) {
        return false;
    }

    /* Chien search: position p (counted from the end) is wrong when
     * lam(a^-p) == 0. */
    int pos[GF_RS_MAX];
    int np = 0;
    for (int p = 0; p < total; p++) {
        if (poly_eval_lo(lam, lam_n, gf_exp((unsigned)((255 - p) % 255))) == 0) {
            if (np >= GF_RS_MAX) {
                return false;
            }
            pos[np++] = p;
        }
    }
    /* Fewer roots than the locator's degree means the errors are not where it
     * says, which means there are more of them than it can see. Refusing here
     * is what keeps a misread from being handed upward as text. */
    if (np != l) {
        return false;
    }

    if (!forney(data, total, n, synd, lam, lam_n, pos, np)) {
        return false;
    }

    /* Re-check. A correction that does not produce a codeword is a wrong
     * correction, and that is the failure that would matter. */
    return syndromes(data, total, n, synd);
}
