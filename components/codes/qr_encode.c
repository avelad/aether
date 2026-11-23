/*
 * QR model 2 encoder, versions 1..20.
 *
 * The shape of the job: pick a mode for the text, pick the smallest version it
 * fits in, build a bit stream, cut it into blocks and give each one its
 * Reed-Solomon check bytes, interleave, draw the fixed patterns, snake the data
 * through what is left, then try all eight masks and keep the one the
 * specification's penalty rules like best.
 *
 * The two tables below are the only part that cannot be derived: how many check
 * bytes per block and how many blocks, for each version and correction level.
 * Everything else -- module counts, alignment positions, capacities -- follows
 * from formulas, so it is computed rather than tabulated and cannot drift out
 * of agreement with itself.
 *
 * Those tables are also the easiest thing in the file to get quietly wrong: one
 * bad number produces a symbol that looks perfect and that no scanner reads.
 * They are checked against macOS's own Vision detector in the host test, which
 * is an implementation that shares nothing with this one.
 */
#include "codes.h"

#include "gf256.h"

#include <stdlib.h>
#include <string.h>

/* [ecc][version-1] -- error-correction codewords per block. */
static const uint8_t ECC_PER_BLOCK[4][CODES_MAX_VERSION] = {
    /* L */ {7, 10, 15, 20, 26, 18, 20, 24, 30, 18, 20, 24, 26, 30, 22, 24, 28, 30, 28, 28},
    /* M */ {10, 16, 26, 18, 24, 16, 18, 22, 22, 26, 30, 22, 22, 24, 24, 28, 28, 26, 26, 26},
    /* Q */ {13, 22, 18, 26, 18, 24, 18, 22, 20, 24, 28, 26, 24, 20, 30, 24, 28, 28, 26, 30},
    /* H */ {17, 28, 22, 16, 22, 28, 26, 26, 24, 28, 24, 28, 22, 24, 24, 30, 28, 28, 26, 28},
};

/* [ecc][version-1] -- how many blocks the data is cut into. */
static const uint8_t NUM_BLOCKS[4][CODES_MAX_VERSION] = {
    /* L */ {1, 1, 1, 1, 1, 2, 2, 2, 2, 4, 4, 4, 4, 4, 6, 6, 6, 6, 7, 8},
    /* M */ {1, 1, 1, 2, 2, 4, 4, 4, 5, 5, 5, 8, 9, 9, 10, 10, 11, 13, 14, 16},
    /* Q */ {1, 1, 2, 2, 4, 4, 6, 6, 8, 8, 8, 10, 12, 16, 12, 17, 16, 18, 21, 20},
    /* H */ {1, 1, 2, 4, 4, 4, 5, 6, 8, 8, 11, 11, 16, 16, 18, 16, 19, 21, 25, 25},
};

/* Modules a version can hold, before the fixed patterns are taken out. The
 * formula is the specification's; the corrections are the alignment patterns
 * (which overlap the timing lines, hence the -55) and the version blocks that
 * appear from version 7. */
static int raw_data_modules(int ver)
{
    int r = (16 * ver + 128) * ver + 64;
    if (ver >= 2) {
        int n = ver / 7 + 2;
        r -= (25 * n - 10) * n - 55;
        if (ver >= 7) {
            r -= 36;
        }
    }
    return r;
}

static int total_codewords(int ver)
{
    return raw_data_modules(ver) / 8;
}

static int data_codewords(int ver, codes_ecc_t ecc)
{
    return total_codewords(ver) - ECC_PER_BLOCK[ecc][ver - 1] * NUM_BLOCKS[ecc][ver - 1];
}

/* Alignment centres for a version: 6, then evenly spaced back from size-7. */
static int align_positions(int ver, int *out)
{
    if (ver == 1) {
        return 0;
    }
    int n = ver / 7 + 2;
    int size = 17 + 4 * ver;
    int step = ((ver * 4 + n * 2 + 1) / (n * 2 - 2)) * 2;
    out[0] = 6;
    for (int i = 1, pos = size - 7; i < n; i++, pos -= step) {
        out[n - i] = pos;
    }
    return n;
}

/* --- modes ---------------------------------------------------------------- */

/* Not `mode_t`: that is POSIX's, and shadowing it breaks any file that
 * includes <sys/types.h> after this one. */
typedef enum {
    MODE_NUM = 1,
    MODE_ALNUM = 2,
    MODE_BYTE = 4
} qmode_t;

static const char *ALNUM = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ $%*+-./:";

static int alnum_value(char c)
{
    const char *p = strchr(ALNUM, c);
    return (p && c) ? (int)(p - ALNUM) : -1;
}

static qmode_t pick_mode(const char *s)
{
    bool num = true, aln = true;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if (*p < '0' || *p > '9') {
            num = false;
        }
        if (alnum_value((char)*p) < 0) {
            aln = false;
        }
    }
    if (num) {
        return MODE_NUM;
    }
    if (aln) {
        return MODE_ALNUM;
    }
    return MODE_BYTE;
}

/* Character-count field width, which widens twice as versions grow. */
static int count_bits(qmode_t m, int ver)
{
    int i;
    if (ver <= 9) {
        i = 0;
    } else if (ver <= 26) {
        i = 1;
    } else {
        i = 2;
    }
    switch (m) {
    case MODE_NUM:
        return (int[]){10, 12, 14}[i];
    case MODE_ALNUM:
        return (int[]){9, 11, 13}[i];
    default:
        return (int[]){8, 16, 16}[i];
    }
}

static int payload_bits(qmode_t m, size_t len)
{
    switch (m) {
    case MODE_NUM:
        /* A trailing 1 or 2 digits take 4 or 7 bits. */
        return (int)(10 * (len / 3)) + (int[]){0, 4, 7}[len % 3];
    case MODE_ALNUM:
        return (int)(11 * (len / 2)) + (len % 2 ? 6 : 0);
    default:
        return (int)(8 * len);
    }
}

/* --- bit stream ----------------------------------------------------------- */

typedef struct {
    uint8_t *b;
    int n;
} bits_t;

static void put_bits(bits_t *s, unsigned v, int n)
{
    for (int i = n - 1; i >= 0; i--) {
        if ((v >> i) & 1) {
            s->b[s->n >> 3] |= (uint8_t)(0x80 >> (s->n & 7));
        }
        s->n++;
    }
}

static void encode_payload(bits_t *s, qmode_t m, const char *t, size_t len)
{
    if (m == MODE_NUM) {
        for (size_t i = 0; i < len; i += 3) {
            size_t k = len - i < 3 ? len - i : 3;
            unsigned v = 0;
            for (size_t j = 0; j < k; j++) {
                v = v * 10 + (unsigned)(t[i + j] - '0');
            }
            put_bits(s, v, (int)(k * 3 + 1));
        }
    } else if (m == MODE_ALNUM) {
        for (size_t i = 0; i < len; i += 2) {
            if (len - i >= 2) {
                put_bits(s, (unsigned)(alnum_value(t[i]) * 45 + alnum_value(t[i + 1])), 11);
            } else {
                put_bits(s, (unsigned)alnum_value(t[i]), 6);
            }
        }
    } else {
        for (size_t i = 0; i < len; i++) {
            put_bits(s, (unsigned char)t[i], 8);
        }
    }
}

/* --- the grid ------------------------------------------------------------- */

/* One byte per module while building: bit 0 is the colour, bit 1 marks a
 * function module the mask must not touch. Packed down to bits at the end. */
#define M_DARK 1u
#define M_FUNC 2u

typedef struct {
    uint8_t *m;
    int size;
} grid_t;

static void set(grid_t *g, int x, int y, unsigned v)
{
    if (x < 0 || y < 0 || x >= g->size || y >= g->size) {
        return;
    }
    g->m[y * g->size + x] = (uint8_t)v;
}
static unsigned get(const grid_t *g, int x, int y)
{
    if (x < 0 || y < 0 || x >= g->size || y >= g->size) {
        return M_FUNC;
    }
    return g->m[y * g->size + x];
}

static void draw_finder(grid_t *g, int cx, int cy)
{
    for (int dy = -4; dy <= 4; dy++) {
        for (int dx = -4; dx <= 4; dx++) {
            int d = abs(dx) > abs(dy) ? abs(dx) : abs(dy);
            int x = cx + dx;
            int y = cy + dy;
            if (x < 0 || y < 0 || x >= g->size || y >= g->size) {
                continue;
            }
            set(g, x, y, M_FUNC | ((d != 2 && d != 4) ? M_DARK : 0));
        }
    }
}

static void draw_align(grid_t *g, int cx, int cy)
{
    for (int dy = -2; dy <= 2; dy++) {
        for (int dx = -2; dx <= 2; dx++) {
            int d = abs(dx) > abs(dy) ? abs(dx) : abs(dy);
            set(g, cx + dx, cy + dy, M_FUNC | (d != 1 ? M_DARK : 0));
        }
    }
}

/* Format information: 5 bits of level+mask, a BCH(15,5) remainder, then the
 * fixed mask 0x5412 so an all-zero format is not all-zero on the grid. */
static unsigned format_bits(codes_ecc_t ecc, int mask)
{
    static const int LEVEL[4] = {1, 0, 3, 2};      /* L,M,Q,H -> 01,00,11,10 */
    unsigned d = (unsigned)((LEVEL[ecc] << 3) | mask);
    unsigned r = d;
    for (int i = 0; i < 10; i++) {
        r = (r << 1) ^ (((r >> 9) & 1) * 0x537);
    }
    return ((d << 10) | r) ^ 0x5412;
}

static void draw_format(grid_t *g, codes_ecc_t ecc, int mask)
{
    unsigned f = format_bits(ecc, mask);
    int n = g->size;
    for (int i = 0; i <= 5; i++) {
        set(g, 8, i, M_FUNC | (((f >> i) & 1) ? M_DARK : 0));
    }
    set(g, 8, 7, M_FUNC | (((f >> 6) & 1) ? M_DARK : 0));
    set(g, 8, 8, M_FUNC | (((f >> 7) & 1) ? M_DARK : 0));
    set(g, 7, 8, M_FUNC | (((f >> 8) & 1) ? M_DARK : 0));
    for (int i = 9; i < 15; i++) {
        set(g, 14 - i, 8, M_FUNC | (((f >> i) & 1) ? M_DARK : 0));
    }

    for (int i = 0; i < 8; i++) {
        set(g, n - 1 - i, 8, M_FUNC | (((f >> i) & 1) ? M_DARK : 0));
    }
    for (int i = 8; i < 15; i++) {
        set(g, 8, n - 15 + i, M_FUNC | (((f >> i) & 1) ? M_DARK : 0));
    }
    set(g, 8, n - 8, M_FUNC | M_DARK);            /* the always-dark module */
}

static void draw_version(grid_t *g, int ver)
{
    if (ver < 7) {
        return;
    }
    unsigned r = (unsigned)ver;
    for (int i = 0; i < 12; i++) {
        r = (r << 1) ^ (((r >> 11) & 1) * 0x1f25);
    }
    unsigned v = ((unsigned)ver << 12) | r;
    for (int i = 0; i < 18; i++) {
        unsigned bit = ((v >> i) & 1) ? M_DARK : 0;
        int a = g->size - 11 + i % 3;
        int b = i / 3;
        set(g, a, b, M_FUNC | bit);
        set(g, b, a, M_FUNC | bit);
    }
}

static void draw_function(grid_t *g, int ver, codes_ecc_t ecc)
{
    int n = g->size;
    draw_finder(g, 3, 3);
    draw_finder(g, n - 4, 3);
    draw_finder(g, 3, n - 4);

    for (int i = 8; i < n - 8; i++) {
        unsigned bit = (i % 2 == 0) ? M_DARK : 0;
        set(g, i, 6, M_FUNC | bit);
        set(g, 6, i, M_FUNC | bit);
    }

    int pos[8];
    int np = align_positions(ver, pos);
    for (int a = 0; a < np; a++) {
        for (int b = 0; b < np; b++) {
            /* the three corners are already finders */
            if ((a == 0 && b == 0) || (a == 0 && b == np - 1) || (a == np - 1 && b == 0)) {
                continue;
            }
            draw_align(g, pos[a], pos[b]);
        }
    }

    draw_version(g, ver);
    draw_format(g, ecc, 0);        /* rewritten once the mask is chosen */
}

/* Data snakes upward and downward in two-module columns, right to left,
 * skipping the vertical timing line. */
static void draw_data(grid_t *g, const uint8_t *cw, int len)
{
    int n = g->size;
    int bit = 0;
    for (int right = n - 1; right >= 1; right -= 2) {
        if (right == 6) {
            right = 5;
        }
        for (int v = 0; v < n; v++) {
            for (int j = 0; j < 2; j++) {
                int x = right - j;
                bool upward = ((right + 1) & 2) == 0;
                int y = upward ? n - 1 - v : v;
                if (get(g, x, y) & M_FUNC) {
                    continue;
                }
                unsigned dark = 0;
                if (bit < len * 8) {
                    dark = (cw[bit >> 3] >> (7 - (bit & 7))) & 1 ? M_DARK : 0;
                }
                set(g, x, y, dark);
                bit++;
            }
        }
    }
}

static bool mask_bit(int mask, int x, int y)
{
    switch (mask) {
    case 0:
        return (x + y) % 2 == 0;
    case 1:
        return y % 2 == 0;
    case 2:
        return x % 3 == 0;
    case 3:
        return (x + y) % 3 == 0;
    case 4:
        return (y / 2 + x / 3) % 2 == 0;
    case 5:
        return x * y % 2 + x * y % 3 == 0;
    case 6:
        return (x * y % 2 + x * y % 3) % 2 == 0;
    default:
        return ((x + y) % 2 + x * y % 3) % 2 == 0;
    }
}

static void apply_mask(grid_t *g, int mask)
{
    for (int y = 0; y < g->size; y++) {
        for (int x = 0; x < g->size; x++) {
            if (get(g, x, y) & M_FUNC) {
                continue;
            }
            if (mask_bit(mask, x, y)) {
                g->m[y * g->size + x] ^= M_DARK;
            }
        }
    }
}

/* Rule 1: five or more same-coloured modules in a row or column. */
static int penalty_runs(const grid_t *g)
{
    int n = g->size;
    int p = 0;
    for (int pass = 0; pass < 2; pass++) {
        for (int a = 0; a < n; a++) {
            int run = 1;
            unsigned prev = 2;
            for (int b = 0; b < n; b++) {
                unsigned c = (pass ? get(g, a, b) : get(g, b, a)) & M_DARK;
                if (c == prev) {
                    run++;
                    if (run == 5) {
                        p += 3;
                    } else if (run > 5) {
                        p += 1;
                    }
                } else {
                    run = 1;
                    prev = c;
                }
            }
        }
    }
    return p;
}

/* Rule 2: every 2x2 block of one colour. */
static int penalty_blocks(const grid_t *g)
{
    int n = g->size;
    int p = 0;
    for (int y = 0; y < n - 1; y++) {
        for (int x = 0; x < n - 1; x++) {
            unsigned c = get(g, x, y) & M_DARK;
            if (c == (get(g, x + 1, y) & M_DARK) && c == (get(g, x, y + 1) & M_DARK) &&
                c == (get(g, x + 1, y + 1) & M_DARK)) {
                p += 3;
            }
        }
    }
    return p;
}

/* Rule 3: 1:1:3:1:1 with four light modules on one side, in both directions. */
/* Module `b` along line `a`: rows on pass 0, columns on pass 1. */
static bool line_dark(const grid_t *g, int pass, int a, int b)
{
    return (pass ? get(g, a, b) : get(g, b, a)) & M_DARK;
}
/* A 1:1:3:1:1 finder-like run at `b`, with four light modules on one side. */
static bool finder_like(const grid_t *g, int pass, int a, int b)
{
    static const int PAT[7] = {1, 0, 1, 1, 1, 0, 1};
    const int n = g->size;
    for (int k = 0; k < 7; k++) {
        if (line_dark(g, pass, a, b + k) != (PAT[k] != 0)) {
            return false;
        }
    }
    bool before = true;
    bool after = true;
    for (int k = 1; k <= 4; k++) {
        before = before && !(b - k >= 0 && line_dark(g, pass, a, b - k));
        after = after && !(b + 6 + k < n && line_dark(g, pass, a, b + 6 + k));
    }
    return before || after;
}
static int penalty_finders(const grid_t *g)
{
    int n = g->size;
    int p = 0;
    for (int pass = 0; pass < 2; pass++) {
        for (int a = 0; a < n; a++) {
            for (int b = 0; b + 6 < n; b++) {
                p += finder_like(g, pass, a, b) ? 40 : 0;
            }
        }
    }
    return p;
}

/* Rule 4: how far the dark share is from half. */
static int penalty_balance(const grid_t *g)
{
    int n = g->size;
    int dark = 0;
    for (int i = 0; i < n * n; i++) {
        if (g->m[i] & M_DARK) {
            dark++;
        }
    }
    int pct = dark * 100 / (n * n);
    int dev = abs(pct - 50) / 5;
    return dev * 10;
}

/* The specification's four penalties: runs of five or more, 2x2 blocks,
 * finder-like patterns, and an unbalanced light/dark ratio. */
static int penalty(const grid_t *g)
{
    return penalty_runs(g) + penalty_blocks(g) + penalty_finders(g) + penalty_balance(g);
}

/* --- putting it together -------------------------------------------------- */

size_t codes_qr_capacity(codes_ecc_t ecc)
{
    /* Byte mode at the largest version, minus the mode and count fields. */
    return (size_t)data_codewords(CODES_MAX_VERSION, ecc) - 3;
}

bool codes_qr_encode(const char *text, codes_ecc_t ecc, codes_qr_t *out)
{
    if (!text || !out || ecc < 0 || ecc > 3) {
        return false;
    }
    memset(out, 0, sizeof *out);

    size_t len = strlen(text);
    qmode_t mode = pick_mode(text);

    int ver = 0;
    for (int v = 1; v <= CODES_MAX_VERSION; v++) {
        int need = 4 + count_bits(mode, v) + payload_bits(mode, len);
        if (need <= data_codewords(v, ecc) * 8) {
            ver = v;
            break;
        }
    }
    if (ver == 0) {
        return false;          /* the caller says so; we do not shrink ecc */
    }

    int ndata = data_codewords(ver, ecc);
    int total = total_codewords(ver);

    uint8_t *buf = calloc(1, (size_t)total * 2 + 64);
    if (!buf) {
        return false;
    }
    uint8_t *dat = buf;                  /* data codewords, then interleaved out */
    uint8_t *fin = buf + total + 32;

    bits_t s = {dat, 0};
    put_bits(&s, (unsigned)mode, 4);
    put_bits(&s, (unsigned)len, count_bits(mode, ver));
    encode_payload(&s, mode, text, len);

    int cap = ndata * 8;
    for (int i = 0; i < 4 && s.n < cap; i++) {
        put_bits(&s, 0, 1);   /* terminator */
    }
    while (s.n % 8) {
        put_bits(&s, 0, 1);
    }
    for (unsigned pad = 0xEC; s.n < cap; pad ^= 0xEC ^ 0x11) {
        put_bits(&s, pad, 8);
    }

    /* Blocks: the first `nblk - rem` are one codeword shorter than the rest. */
    int nblk = NUM_BLOCKS[ecc][ver - 1];
    int necc = ECC_PER_BLOCK[ecc][ver - 1];
    int shortlen = ndata / nblk;
    int nlong = ndata % nblk;

    uint8_t ecc_buf[64][GF_RS_MAX];
    const uint8_t *dptr[64];
    int dlen[64];
    if (nblk > 64) {
        free(buf);
        return false;
    }

    int off = 0;
    for (int b = 0; b < nblk; b++) {
        dlen[b] = shortlen + (b >= nblk - nlong ? 1 : 0);
        dptr[b] = dat + off;
        gf_rs_encode(dptr[b], dlen[b], necc, ecc_buf[b]);
        off += dlen[b];
    }

    int o = 0;
    for (int i = 0; i <= shortlen; i++) {
        for (int b = 0; b < nblk; b++) {
            if (i < dlen[b]) {
                fin[o++] = dptr[b][i];
            }
        }
    }
    for (int i = 0; i < necc; i++) {
        for (int b = 0; b < nblk; b++) {
            fin[o++] = ecc_buf[b][i];
        }
    }

    int size = 17 + 4 * ver;
    uint8_t *cells = calloc(1, (size_t)size * size);
    if (!cells) {
        free(buf);
        return false;
    }
    grid_t g = {cells, size};

    draw_function(&g, ver, ecc);
    draw_data(&g, fin, o);

    int best = -1;
    int best_score = 0;
    for (int m = 0; m < 8; m++) {
        apply_mask(&g, m);
        draw_format(&g, ecc, m);
        int sc = penalty(&g);
        if (best < 0 || sc < best_score) {
            best = m;
            best_score = sc;
        }
        apply_mask(&g, m);               /* xor again to undo */
    }
    apply_mask(&g, best);
    draw_format(&g, ecc, best);

    out->size = (uint16_t)size;
    out->version = (uint8_t)ver;
    for (int y = 0; y < size; y++) {
        for (int x = 0; x < size; x++) {
            if (cells[y * size + x] & M_DARK) {
                uint32_t i = (uint32_t)y * size + (uint32_t)x;
                out->bits[i >> 3] |= (uint8_t)(0x80 >> (i & 7));
            }
        }
    }

    free(cells);
    free(buf);
    return true;
}
