/*
 * From a located symbol to the text it carries.
 *
 * Sample the grid the homography maps to, read the format information to learn
 * the correction level and which of the eight masks was used, undo the mask,
 * walk the data out in the same zigzag the encoder put it in, un-interleave the
 * blocks, let Reed-Solomon repair what the lens did, and read the segments.
 *
 * Sampling is a 3x3 vote rather than a single pixel. One pixel at the centre of
 * a module is right until the homography is a fraction off or the module is
 * three pixels across, and then it is a coin toss; the vote costs eight more
 * reads and turns a marginal symbol into a readable one.
 */
#include "qr_decode.h"

#include "gf256.h"

#include <string.h>

/* Same two tables as the encoder, and for the same reason: they are the only
 * part of the format that cannot be derived. Duplicated rather than shared
 * because the encoder's are static to it and this is not worth a third header
 * for six lines. If one ever changes, both are wrong together, which the
 * round-trip test would catch immediately. */
static const uint8_t ECC_PER_BLOCK[4][CODES_MAX_VERSION] = {
    {7, 10, 15, 20, 26, 18, 20, 24, 30, 18, 20, 24, 26, 30, 22, 24, 28, 30, 28, 28},
    {10, 16, 26, 18, 24, 16, 18, 22, 22, 26, 30, 22, 22, 24, 24, 28, 28, 26, 26, 26},
    {13, 22, 18, 26, 18, 24, 18, 22, 20, 24, 28, 26, 24, 20, 30, 24, 28, 28, 26, 30},
    {17, 28, 22, 16, 22, 28, 26, 26, 24, 28, 24, 28, 22, 24, 24, 30, 28, 28, 26, 28},
};
static const uint8_t NUM_BLOCKS[4][CODES_MAX_VERSION] = {
    {1, 1, 1, 1, 1, 2, 2, 2, 2, 4, 4, 4, 4, 4, 6, 6, 6, 6, 7, 8},
    {1, 1, 1, 2, 2, 4, 4, 4, 5, 5, 5, 8, 9, 9, 10, 10, 11, 13, 14, 16},
    {1, 1, 2, 2, 4, 4, 6, 6, 8, 8, 8, 10, 12, 16, 12, 17, 16, 18, 21, 20},
    {1, 1, 2, 4, 4, 4, 5, 6, 8, 8, 11, 11, 16, 16, 18, 16, 19, 21, 25, 25},
};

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

/* --- sampling ------------------------------------------------------------- */

/* A 3x3 vote around the module's centre. The offsets are a third of a module,
 * so on a 3-pixel module they are still distinct pixels and on a 12-pixel one
 * they stay well inside it. */
static bool sample(const bin_t *b, const qr_symbol_t *s, int u, int v)
{
    int dark = 0;
    for (int dy = -1; dy <= 1; dy++) {
        for (int dx = -1; dx <= 1; dx++) {
            float x;
            float y;
            qr_map_symbol(s, u + 0.5f + dx * 0.33f, v + 0.5f + dy * 0.33f, &x, &y);
            if (bin_get(b, (int)(x + 0.5f), (int)(y + 0.5f))) {
                dark++;
            }
        }
    }
    return dark >= 5;
}

/* --- the fixed furniture -------------------------------------------------- */

static void mark(uint8_t *fn, int size, int x, int y)
{
    if (x < 0 || y < 0 || x >= size || y >= size) {
        return;
    }
    fn[y * size + x] = 1;
}

static void mark_function(uint8_t *fn, int size, int ver)
{
    for (int i = 0; i < 8; i++) {
        for (int j = 0; j < 8; j++) {
            mark(fn, size, i, j);
            mark(fn, size, size - 1 - i, j);
            mark(fn, size, i, size - 1 - j);
        }
    }
    for (int i = 0; i < size; i++) {
        mark(fn, size, i, 6);
        mark(fn, size, 6, i);
    }

    int pos[8];
    int np = align_positions(ver, pos);
    for (int a = 0; a < np; a++) {
        for (int c = 0; c < np; c++) {
            if ((a == 0 && c == 0) || (a == 0 && c == np - 1) || (a == np - 1 && c == 0)) {
                continue;
            }
            for (int dy = -2; dy <= 2; dy++) {
                for (int dx = -2; dx <= 2; dx++) {
                    mark(fn, size, pos[a] + dx, pos[c] + dy);
                }
            }
        }
    }

    if (ver >= 7) {
        for (int i = 0; i < 18; i++) {
            int a = size - 11 + i % 3;
            int b = i / 3;
            mark(fn, size, a, b);
            mark(fn, size, b, a);
        }
    }

    /* The format information, and the reason nothing decoded for a whole
     * session. It lives in row 8 and column 8, which run just OUTSIDE the 8x8
     * corners marked above -- so every one of its thirty modules was being
     * counted as data. The zigzag then reads thirty bits that are not data,
     * every codeword after the first shifts, and Reed-Solomon rejects the lot.
     * Which looks exactly like a sampling problem, and is not one. */
    for (int i = 0; i <= 8; i++) {
        mark(fn, size, 8, i);
        mark(fn, size, i, 8);
    }
    for (int i = 0; i < 8; i++) {
        mark(fn, size, size - 1 - i, 8);
        mark(fn, size, 8, size - 1 - i);
    }
}

/* --- format information --------------------------------------------------- */

/* 15 bits, BCH(15,5), stored twice. Try every legal value and take the nearest:
 * with 5 data bits there are only 32, so exhaustive is both simplest and
 * strictly the best a decoder can do. */
static bool read_format(unsigned raw, int *ecc, int *mask)
{
    int best = -1;
    int best_d = 99;
    for (unsigned d = 0; d < 32; d++) {
        unsigned r = d;
        for (int i = 0; i < 10; i++) {
            r = (r << 1) ^ (((r >> 9) & 1) * 0x537);
        }
        unsigned cand = ((d << 10) | r) ^ 0x5412;
        int dist = 0;
        for (unsigned x = cand ^ raw; x; x &= x - 1) {
            dist++;
        }
        if (dist < best_d) {
            best_d = dist;
            best = (int)d;
        }
    }
    if (best < 0 || best_d > 3) {
        return false;
    }
    static const int LEVEL[4] = {1, 0, 3, 2};        /* the wire order */
    int lv = (best >> 3) & 3;
    for (int i = 0; i < 4; i++) {
        if (LEVEL[i] == lv) {
            *ecc = i;
        }
    }
    *mask = best & 7;
    return true;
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

/* --- segments ------------------------------------------------------------- */

typedef struct {
    const uint8_t *b;
    int n, pos;
} rd_t;

static unsigned take(rd_t *r, int n)
{
    unsigned v = 0;
    for (int i = 0; i < n; i++) {
        if (r->pos >= r->n * 8) {
            return v << (n - i);
        }
        v = (v << 1) | ((r->b[r->pos >> 3] >> (7 - (r->pos & 7))) & 1);
        r->pos++;
    }
    return v;
}

static int count_bits(int mode, int ver)
{
    int i;
    if (ver <= 9) {
        i = 0;
    } else if (ver <= 26) {
        i = 1;
    } else {
        i = 2;
    }
    switch (mode) {
    case 1:
        return (int[]){10, 12, 14}[i];
    case 2:
        return (int[]){9, 11, 13}[i];
    default:
        return (int[]){8, 16, 16}[i];
    }
}

static const char ALNUM[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ $%*+-./:";

/* Numeric mode: three digits in ten bits. Returns the text length after it. */
static int numeric_segment(rd_t *r, int cnt, char *text, int len)
{
    for (int i = 0; i < cnt;) {
        int k = cnt - i >= 3 ? 3 : cnt - i;
        unsigned v = take(r, k * 3 + 1);
        char tmp[3];
        for (int j = k - 1; j >= 0; j--) {
            tmp[j] = (char)('0' + v % 10);
            v /= 10;
        }
        for (int j = 0; j < k && len < CODES_MAX_TEXT - 1; j++) {
            text[len++] = tmp[j];
        }
        i += k;
    }
    return len;
}

/* Alphanumeric mode: two characters in eleven bits; -1 for a value out of range. */
static int alnum_segment(rd_t *r, int cnt, char *text, int len)
{
    for (int i = 0; i < cnt;) {
        if (cnt - i >= 2) {
            unsigned v = take(r, 11);
            if (v >= 45u * 45u) {
                return -1;
            }
            if (len < CODES_MAX_TEXT - 2) {
                text[len++] = ALNUM[v / 45];
                text[len++] = ALNUM[v % 45];
            }
            i += 2;
        } else {
            unsigned v = take(r, 6);
            if (v >= 45) {
                return -1;
            }
            if (len < CODES_MAX_TEXT - 1) {
                text[len++] = ALNUM[v];
            }
            i += 1;
        }
    }
    return len;
}

static int byte_segment(rd_t *r, int cnt, char *text, int len)
{
    for (int i = 0; i < cnt; i++) {
        unsigned v = take(r, 8);
        if (len < CODES_MAX_TEXT - 1) {
            text[len++] = (char)v;
        }
    }
    return len;
}

static bool read_segments(const uint8_t *data, int n, int ver, codes_result_t *out)
{
    rd_t r = {data, n, 0};
    int len = 0;

    for (;;) {
        if (r.pos + 4 > r.n * 8) {
            break;
        }
        int mode = (int)take(&r, 4);
        if (mode == 0) {
            break;                       /* terminator */
        }

        if (mode == 7) {                            /* ECI: read and ignore */
            unsigned b0 = take(&r, 8);
            if (b0 & 0x80) {
                take(&r, (b0 & 0x40) ? 16 : 8);
            }
            continue;
        }
        if (mode != 1 && mode != 2 && mode != 4) {
            return false;
        }

        int cnt = (int)take(&r, count_bits(mode, ver));
        if (cnt < 0) {
            return false;
        }

        if (mode == 1) {
            len = numeric_segment(&r, cnt, out->text, len);
        } else if (mode == 2) {
            len = alnum_segment(&r, cnt, out->text, len);
            if (len < 0) {
                return false;
            }
        } else {
            len = byte_segment(&r, cnt, out->text, len);
        }
    }

    out->text[len] = '\0';
    out->len = (uint16_t)len;
    return len > 0;
}

/* --- the whole job -------------------------------------------------------- */

/* Format, from the copy beside the top-left finder, or else the copy split across the other two corners. */
static bool format_read(const uint8_t *grid, int size, int *ecc, int *mask)
{
    unsigned raw = 0;
    for (int i = 0; i <= 5; i++) {
        raw |= (unsigned)grid[i * size + 8] << i;
    }
    raw |= (unsigned)grid[7 * size + 8] << 6;
    raw |= (unsigned)grid[8 * size + 8] << 7;
    raw |= (unsigned)grid[8 * size + 7] << 8;
    for (int i = 9; i < 15; i++) {
        raw |= (unsigned)grid[8 * size + (14 - i)] << i;
    }

    *ecc = 0;
    *mask = 0;
    if (!read_format(raw, ecc, mask)) {
        /* The second copy, split across the other two corners. */
        raw = 0;
        for (int i = 0; i < 8; i++) {
            raw |= (unsigned)grid[8 * size + (size - 1 - i)] << i;
        }
        for (int i = 8; i < 15; i++) {
            raw |= (unsigned)grid[(size - 15 + i) * size + 8] << i;
        }
        if (!read_format(raw, ecc, mask)) {
            return false;
        }
    }
    return true;
}

/* Out in the same zigzag it went in. */
static void codewords_read(const uint8_t *grid, const uint8_t *fn, int size, int total, uint8_t *cw)
{
    int bit = 0;
    memset(cw, 0, (size_t)total);
    for (int right = size - 1; right >= 1; right -= 2) {
        if (right == 6) {
            right = 5;
        }
        for (int v = 0; v < size; v++) {
            for (int j = 0; j < 2; j++) {
                int x = right - j;
                bool upward = ((right + 1) & 2) == 0;
                int y = upward ? size - 1 - v : v;
                if (fn[y * size + x]) {
                    continue;
                }
                if (bit < total * 8 && grid[y * size + x]) {
                    cw[bit >> 3] |= (uint8_t)(0x80 >> (bit & 7));
                }
                bit++;
            }
        }
    }
}

/* Un-interleaves the blocks and repairs each; returns the data length, -1 when a block is beyond repair. */
static int blocks_repair(const uint8_t *cw, int nblk, int necc, int shortlen, int nlong, uint8_t *data)
{
    /* 16 KB, AND IT WAS ON THE STACK. This decoder runs on the camera's
     * `cam_scan` task, whose stack is 4 KB, and on the LVGL task from Gallery,
     * whose stack is 16 KB — so the first QR code either of them resolved would
     * have taken the device down. `cw`, `grid`, `fn` and `data` above were
     * already static, so this function was never reentrant; these two were
     * simply left behind. Only one scanner is ever open at a time. */
    static uint8_t blk[64][256];
    static int dlen[64];
    for (int i = 0; i < nblk; i++) {
        dlen[i] = shortlen + (i >= nblk - nlong ? 1 : 0);
    }

    int o = 0;
    for (int i = 0; i <= shortlen; i++) {
        for (int k = 0; k < nblk; k++) {
            if (i < dlen[k]) {
                blk[k][i] = cw[o++];
            }
        }
    }
    for (int i = 0; i < necc; i++) {
        for (int k = 0; k < nblk; k++) {
            blk[k][dlen[k] + i] = cw[o++];
        }
    }

    int dn = 0;
    for (int k = 0; k < nblk; k++) {
        if (!gf_rs_decode(blk[k], dlen[k] + necc, necc)) {
            return -1;
        }
        for (int i = 0; i < dlen[k]; i++) {
            data[dn++] = blk[k][i];
        }
    }
    return dn;
}

bool qr_decode(const bin_t *b, const qr_symbol_t *sym, codes_result_t *out)
{
    int size = sym->size;
    int ver = (size - 17) / 4;
    if (ver < 1 || ver > CODES_MAX_VERSION) {
        return false;
    }

    static uint8_t grid[CODES_MAX_MODULES * CODES_MAX_MODULES];
    static uint8_t fn[CODES_MAX_MODULES * CODES_MAX_MODULES];
    memset(fn, 0, (size_t)size * size);
    for (int y = 0; y < size; y++) {
        for (int x = 0; x < size; x++) {
            grid[y * size + x] = sample(b, sym, x, y) ? 1 : 0;
        }
    }
    mark_function(fn, size, ver);

    /* Format, from the copy beside the top-left finder. */
    int ecc = 0;
    int mask = 0;
    if (!format_read(grid, size, &ecc, &mask)) {
        return false;
    }

    for (int y = 0; y < size; y++) {
        for (int x = 0; x < size; x++) {
            if (!fn[y * size + x] && mask_bit(mask, x, y)) {
                grid[y * size + x] ^= 1;
            }
        }
    }

    /* Out in the same zigzag it went in. */
    int total = total_codewords(ver);
    static uint8_t cw[4096];
    codewords_read(grid, fn, size, total, cw);

    /* Un-interleave, repair each block, and put the data back in order. */
    int nblk = NUM_BLOCKS[ecc][ver - 1];
    int necc = ECC_PER_BLOCK[ecc][ver - 1];
    int ndata = total - necc * nblk;
    int shortlen = ndata / nblk;
    int nlong = ndata % nblk;
    if (nblk > 64) {
        return false;
    }

    static uint8_t data[4096];
    int dn = blocks_repair(cw, nblk, necc, shortlen, nlong, data);
    if (dn < 0) {
        return false;
    }

    memset(out, 0, sizeof *out);
    out->version = (uint8_t)ver;
    out->ecc = (uint8_t)ecc;
    for (int i = 0; i < 4; i++) {
        out->cx[i] = (int16_t)sym->cx[i];
        out->cy[i] = (int16_t)sym->cy[i];
    }
    return read_segments(data, dn, ver, out);
}
