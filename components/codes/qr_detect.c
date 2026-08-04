/*
 * Finding the symbol in the picture.
 *
 * The three big squares in the corners are the whole trick. They are drawn so
 * that a straight line across any of them, at any angle, crosses dark and light
 * in the ratio 1:1:3:1:1 -- and nothing else in a printed page does that often.
 * So: scan rows for that ratio, confirm each hit by scanning down and across
 * the diagonals, cluster the hits that belong to the same square, and look for
 * three clusters arranged as a right angle with matching module sizes.
 *
 * The corner at the right angle is the top-left one. That fixes the symbol's
 * orientation, which is why a code works upside down and at any rotation.
 *
 * Then the fourth corner, which has no finder. For version 1 it is simply the
 * parallelogram's missing point. From version 2 there is an alignment pattern
 * near it, and using that instead is what lets the reader cope with a symbol
 * photographed at an angle: three points give an affine map, and affine cannot
 * express perspective.
 */
#include "qr_detect.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define MAX_CAND 256

typedef struct { float x, y, mod; } cand_t;

/* Does a run of five lengths look like 1:1:3:1:1? Generous, because a module
 * at the far end of a tilted symbol is not the same width as one at the near
 * end, and the whole point is to find it anyway. */
static bool ratio_ok(const int *r, float *module_out)
{
    int total = r[0] + r[1] + r[2] + r[3] + r[4];
    if (total < 7) return false;
    float mod = total / 7.0f;
    float tol = mod * 0.6f;
    if (fabsf(mod - r[0]) >= tol) return false;
    if (fabsf(mod - r[1]) >= tol) return false;
    if (fabsf(3 * mod - r[2]) >= 3 * tol) return false;
    if (fabsf(mod - r[3]) >= tol) return false;
    if (fabsf(mod - r[4]) >= tol) return false;
    if (module_out) *module_out = mod;
    return true;
}

/* Walk out from (x,y) along (dx,dy) and measure the same five runs, so a hit
 * found on a row can be confirmed on the column and the diagonals. Without
 * this, the edge of any dark block scores. */
static bool check_line(const bin_t *b, int x, int y, int dx, int dy, float *mod)
{
    int r[5] = {0};
    /* centre run first, growing both ways */
    int i = 0;
    while (bin_get(b, x + dx * i, y + dy * i)) i++;
    int j = 1;
    while (bin_get(b, x - dx * j, y - dy * j)) j++;
    r[2] = i + j - 1;
    if (r[2] <= 0) return false;

    int px = x + dx * i, py = y + dy * i;
    while (!bin_get(b, px, py) && r[3] < b->w) { r[3]++; px += dx; py += dy; }
    while (bin_get(b, px, py) && r[4] < b->w)  { r[4]++; px += dx; py += dy; }

    px = x - dx * j; py = y - dy * j;
    while (!bin_get(b, px, py) && r[1] < b->w) { r[1]++; px -= dx; py -= dy; }
    while (bin_get(b, px, py) && r[0] < b->w)  { r[0]++; px -= dx; py -= dy; }

    return ratio_ok(r, mod);
}

static int add_cand(cand_t *c, int n, float x, float y, float mod)
{
    /* Every row through a finder produces a hit, so merge into whatever is
     * already within a module or two and keep the running mean. */
    for (int i = 0; i < n; i++) {
        if (fabsf(c[i].x - x) < c[i].mod * 2 && fabsf(c[i].y - y) < c[i].mod * 2) {
            c[i].x = (c[i].x + x) / 2;
            c[i].y = (c[i].y + y) / 2;
            c[i].mod = (c[i].mod + mod) / 2;
            return n;
        }
    }
    if (n >= MAX_CAND) return n;
    c[n].x = x; c[n].y = y; c[n].mod = mod;
    return n + 1;
}

static int find_finders(const bin_t *b, cand_t *c)
{
    int n = 0;
    for (int y = 0; y < b->h; y++) {
        int r[5] = {0}, k = 0;
        bool dark = false;
        for (int x = 0; x <= b->w; x++) {
            bool d = (x < b->w) && bin_get(b, x, y);
            if (d == dark) { r[k]++; continue; }
            if (k < 4) { k++; r[k] = 1; dark = d; continue; }

            /* five runs in hand: test, then slide two along */
            float mod;
            if (dark && ratio_ok(r, &mod)) {
                int cx = x - r[4] - r[3] - r[2] / 2;
                /* Confirm on the column and both diagonals. The diagonals are
                 * what reject a horizontal bar of the right proportions. */
                float m2, m3, m4;
                if (check_line(b, cx, y, 0, 1, &m2) &&
                    check_line(b, cx, y, 1, 1, &m3) &&
                    check_line(b, cx, y, 1, -1, &m4)) {
                    float cy = y;
                    /* recentre vertically using the column run we just measured */
                    int up = 0, dn = 0;
                    while (bin_get(b, cx, (int)cy - up - 1)) up++;
                    while (bin_get(b, cx, (int)cy + dn + 1)) dn++;
                    cy += (dn - up) / 2.0f;
                    /* Only the row and the column estimate the module size.
                     * The diagonals confirm that this is a finder and nothing
                     * else -- they cannot measure it, because check_line counts
                     * STEPS and a diagonal step covers sqrt(2) pixels, so a
                     * diagonal reads the same finder about 30% narrower.
                     *
                     * Averaging all four dragged the estimate down by an eighth,
                     * which is invisible at version 1 and rounds the size up by
                     * exactly one version from version 2 onward. Every symbol
                     * bigger than the smallest was then sampled on a grid four
                     * modules too wide. */
                    (void)m3; (void)m4;
                    n = add_cand(c, n, (float)cx, cy, (mod + m2) / 2);
                }
            }
            r[0] = r[1]; r[1] = r[2]; r[2] = r[3]; r[3] = r[4];
            r[4] = 1;
            dark = d;
        }
    }
    return n;
}

static float dist2(const cand_t *a, const cand_t *b)
{
    float dx = a->x - b->x, dy = a->y - b->y;
    return dx * dx + dy * dy;
}

/* Of three candidates, the one opposite the longest side sits at the right
 * angle, and that is the top-left corner of the symbol. */
static void order_corners(cand_t *a, cand_t *b, cand_t *c,
                          cand_t *tl, cand_t *tr, cand_t *bl)
{
    float ab = dist2(a, b), bc = dist2(b, c), ca = dist2(c, a);
    cand_t corner, p, q;
    if (ab >= bc && ab >= ca)      { corner = *c; p = *a; q = *b; }
    else if (bc >= ab && bc >= ca) { corner = *a; p = *b; q = *c; }
    else                           { corner = *b; p = *c; q = *a; }

    /* p and q are the other two, and which is "top right" is whichever makes
     * the turn from it to the other one go clockwise. The cross product says.
     *
     * The sign is the opposite of the textbook one because image Y grows
     * DOWNWARD: for a symbol sitting square, (tr - tl) x (bl - tl) comes out
     * positive, not negative. Getting it backwards swaps the two axes, so the
     * sampled grid is the transpose of the real one -- which reads as roughly a
     * quarter of the modules being wrong rather than as anything obviously
     * broken, and every symbol failing Reed-Solomon with no clue why. */
    float cross = (p.x - corner.x) * (q.y - corner.y) -
                  (p.y - corner.y) * (q.x - corner.x);
    *tl = corner;
    if (cross > 0) { *tr = p; *bl = q; }
    else           { *tr = q; *bl = p; }
}

/* Modules across, from the distance between finder centres. Centres sit 3.5
 * modules in from each edge, so the span between them is size - 7. Rounded to
 * the 4k+17 a version must be. */
static int guess_size(const cand_t *tl, const cand_t *tr, float mod)
{
    float d = sqrtf(dist2(tl, tr));
    int n = (int)(d / mod + 0.5f) + 7;
    n = ((n - 17 + 2) / 4) * 4 + 17;        /* snap to a legal size */
    if (n < 21) n = 21;
    if (n > CODES_MAX_MODULES) n = 0;
    return n;
}

/* Solve for the 8 coefficients mapping (u,v) in module space to (x,y) in the
 * image. Four point pairs, Gaussian elimination, no library. */
static bool solve_perspective(const float *u, const float *v,
                              const float *x, const float *y, float *c)
{
    float m[8][9];
    for (int i = 0; i < 4; i++) {
        float *r0 = m[i * 2], *r1 = m[i * 2 + 1];
        r0[0] = u[i]; r0[1] = v[i]; r0[2] = 1; r0[3] = r0[4] = r0[5] = 0;
        r0[6] = -x[i] * u[i]; r0[7] = -x[i] * v[i]; r0[8] = x[i];
        r1[0] = r1[1] = r1[2] = 0; r1[3] = u[i]; r1[4] = v[i]; r1[5] = 1;
        r1[6] = -y[i] * u[i]; r1[7] = -y[i] * v[i]; r1[8] = y[i];
    }
    for (int i = 0; i < 8; i++) {
        int p = i;
        for (int r = i + 1; r < 8; r++)
            if (fabsf(m[r][i]) > fabsf(m[p][i])) p = r;
        if (fabsf(m[p][i]) < 1e-6f) return false;
        if (p != i) for (int k = 0; k < 9; k++) { float t = m[i][k]; m[i][k] = m[p][k]; m[p][k] = t; }
        for (int r = 0; r < 8; r++) {
            if (r == i) continue;
            float f = m[r][i] / m[i][i];
            for (int k = i; k < 9; k++) m[r][k] -= f * m[i][k];
        }
    }
    for (int i = 0; i < 8; i++) c[i] = m[i][8] / m[i][i];
    return true;
}

void qr_map(const qr_transform_t *t, float u, float v, float *x, float *y)
{
    float d = t->c[6] * u + t->c[7] * v + 1.0f;
    if (fabsf(d) < 1e-9f) d = 1e-9f;
    *x = (t->c[0] * u + t->c[1] * v + t->c[2]) / d;
    *y = (t->c[3] * u + t->c[4] * v + t->c[5]) / d;
}

/* Hunt for the alignment pattern whose centre should be near (u,v) in module
 * space. It is a 5x5 bullseye: dark, light, dark. Searched in a small window
 * because the affine guess is already close. */
static bool find_align(const bin_t *b, const qr_transform_t *approx,
                       float u, float v, float mod, float *ax, float *ay)
{
    float gx, gy;
    qr_map(approx, u, v, &gx, &gy);
    int win = (int)(mod * 2.5f) + 3;

    for (int r = 0; r <= win; r++) {
        for (int dy = -r; dy <= r; dy++) {
            for (int dx = -r; dx <= r; dx++) {
                if (abs(dx) != r && abs(dy) != r) continue;   /* ring only */
                int x = (int)(gx + dx), y = (int)(gy + dy);
                if (!bin_get(b, x, y)) continue;
                /* centre dark, ring light, ring-of-ring dark */
                int s = (int)(mod + 0.5f);
                if (s < 1) s = 1;
                if (bin_get(b, x + s, y) || bin_get(b, x - s, y) ||
                    bin_get(b, x, y + s) || bin_get(b, x, y - s)) continue;
                if (!bin_get(b, x + 2 * s, y) || !bin_get(b, x - 2 * s, y) ||
                    !bin_get(b, x, y + 2 * s) || !bin_get(b, x, y - 2 * s)) continue;
                *ax = (float)x; *ay = (float)y;
                return true;
            }
        }
    }
    return false;
}

int qr_detect(const bin_t *b, qr_symbol_t *out, int max)
{
    cand_t c[MAX_CAND];
    int n = find_finders(b, c);
    if (n < 3) return 0;

    int found = 0;
    /* Every triple, cheapest test first. n is small in practice: a picture with
     * more than a handful of finder-like things in it is not a picture of a
     * code. */
    for (int i = 0; i < n && found < max; i++)
        for (int j = i + 1; j < n && found < max; j++)
            for (int k = j + 1; k < n && found < max; k++) {
                float m = (c[i].mod + c[j].mod + c[k].mod) / 3;
                /* module sizes must agree: three unrelated blobs will not */
                if (fabsf(c[i].mod - m) > m * 0.5f ||
                    fabsf(c[j].mod - m) > m * 0.5f ||
                    fabsf(c[k].mod - m) > m * 0.5f) continue;

                cand_t tl, tr, bl;
                order_corners(&c[i], &c[j], &c[k], &tl, &tr, &bl);

                float d1 = dist2(&tl, &tr), d2 = dist2(&tl, &bl);
                if (d1 < 1 || d2 < 1) continue;
                float ratio = d1 > d2 ? d1 / d2 : d2 / d1;
                if (ratio > 1.8f) continue;              /* not square enough */

                float hyp = dist2(&tr, &bl);
                /* Pythagoras, loosely: the right angle has to be a right angle */
                if (fabsf(hyp - (d1 + d2)) > (d1 + d2) * 0.5f) continue;

                int size = guess_size(&tl, &tr, m);
                if (size < 21) continue;

                /* Three points give an affine map. Good enough to go looking
                 * for the alignment pattern, not good enough to sample with. */
                float u[4], v[4], px[4], py[4];
                float e = size - 3.5f;
                u[0] = 3.5f; v[0] = 3.5f; px[0] = tl.x; py[0] = tl.y;
                u[1] = e;    v[1] = 3.5f; px[1] = tr.x; py[1] = tr.y;
                u[2] = 3.5f; v[2] = e;    px[2] = bl.x; py[2] = bl.y;
                /* the parallelogram's fourth point, as a first guess */
                u[3] = e;    v[3] = e;
                px[3] = tr.x + bl.x - tl.x;
                py[3] = tr.y + bl.y - tl.y;

                qr_transform_t t;
                if (!solve_perspective(u, v, px, py, t.c)) continue;

                int ver = (size - 17) / 4;
                if (ver >= 2) {
                    /* The alignment pattern nearest the far corner sits at
                     * size-7 in both directions. Using it instead of the
                     * guessed corner is what turns an affine map into a real
                     * perspective one. */
                    float ax, ay;
                    if (find_align(b, &t, size - 6.5f, size - 6.5f, m, &ax, &ay)) {
                        u[3] = size - 6.5f; v[3] = size - 6.5f;
                        px[3] = ax; py[3] = ay;
                        if (!solve_perspective(u, v, px, py, t.c)) continue;
                    }
                }

                out[found].t = t;
                out[found].size = size;
                out[found].module = m;
                out[found].cx[0] = tl.x; out[found].cy[0] = tl.y;
                out[found].cx[1] = tr.x; out[found].cy[1] = tr.y;
                out[found].cx[2] = px[3]; out[found].cy[2] = py[3];
                out[found].cx[3] = bl.x; out[found].cy[3] = bl.y;
                found++;
            }
    return found;
}
