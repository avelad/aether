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
#include "codes.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* How many of them the cubic search below is allowed to consider. */
#define DETECT_CAND 32
/* And how many triples may go on to the decoding that follows it.
 *
 * Ten, not twenty-four, and the number comes from a measurement: a scan that
 * found nothing took 15788 ms, which is 48 attempts -- twenty-four per pass,
 * twice, because a failed scan runs the detector again through a blur -- at
 * roughly 300 ms each. Ten holds the worst case near five seconds.
 *
 * It costs something, and it is worth saying what: a code that only decodes
 * from a late triple will now be missed. Candidates are sorted largest first
 * and a real symbol's three finders are the biggest things in the frame, so
 * its triple comes early -- but "early" is an argument, not a measurement, and
 * if codes start going unread this is the number that did it. */
#define DETECT_TRIES 10

/* Does a run of five lengths look like 1:1:3:1:1? Generous, because a module
 * at the far end of a tilted symbol is not the same width as one at the near
 * end, and the whole point is to find it anyway. */
static bool ratio_ok(const int *r, float *module_out)
{
    int total = r[0] + r[1] + r[2] + r[3] + r[4];
    if (total < 7) {
        return false;
    }
    float mod = total / 7.0f;
    float tol = mod * 0.6f;
    if (fabsf(mod - r[0]) >= tol) {
        return false;
    }
    if (fabsf(mod - r[1]) >= tol) {
        return false;
    }
    if (fabsf(3 * mod - r[2]) >= 3 * tol) {
        return false;
    }
    if (fabsf(mod - r[3]) >= tol) {
        return false;
    }
    if (fabsf(mod - r[4]) >= tol) {
        return false;
    }
    if (module_out) {
        *module_out = mod;
    }
    return true;
}

/* Walk out from (x,y) along (dx,dy) and measure the same five runs, so a hit
 * found on a row can be confirmed on the column and the diagonals. Without
 * this, the edge of any dark block scores. */
static bool check_line(const bin_t *b, int x, int y, int dx, int dy, float *mod, float *centre)
{
    int r[5] = {0};
    /* centre run first, growing both ways */
    int i = 0;
    while (bin_get(b, x + dx * i, y + dy * i)) {
        i++;
    }
    int j = 1;
    while (bin_get(b, x - dx * j, y - dy * j)) {
        j++;
    }
    r[2] = i + j - 1;
    if (r[2] <= 0) {
        return false;
    }

    int px = x + dx * i;
    int py = y + dy * i;
    while (!bin_get(b, px, py) && r[3] < b->w) {
        r[3]++;
        px += dx;
        py += dy;
    }
    while (bin_get(b, px, py) && r[4] < b->w) {
        r[4]++;
        px += dx;
        py += dy;
    }

    px = x - dx * j;
    py = y - dy * j;
    while (!bin_get(b, px, py) && r[1] < b->w) {
        r[1]++;
        px -= dx;
        py -= dy;
    }
    while (bin_get(b, px, py) && r[0] < b->w) {
        r[0]++;
        px -= dx;
        py -= dy;
    }

    if (!ratio_ok(r, mod)) {
        return false;
    }
    if (centre) {
        /* The midpoint of the WHOLE seven-module span, not of the three-module
         * core. Same point, but measured over more than twice the distance, so
         * a one-pixel error at each end matters less than half as much -- and
         * at three pixels a module that difference is what decides whether the
         * far corner lands on the right side of a boundary. */
        float lo = -(float)(j - 1 + r[1] + r[0]);
        float hi = (float)(i - 1 + r[3] + r[4]);
        *centre = (lo + hi) / 2.0f;
    }
    return true;
}

static int add_cand(qr_cand_t *c, int n, float x, float y, float mod)
{
    /* Every row through a finder produces a hit, so merge into whatever is
     * already within a module or two and keep the running mean. */
    for (int i = 0; i < n; i++) {
        if (fabsf(c[i].x - x) < c[i].mod * 2 && fabsf(c[i].y - y) < c[i].mod * 2) {
            /* A true mean, weighted by how many rows have voted. Blending each
             * new hit half-and-half with the running value is an exponential
             * average: it forgets the earlier rows, so the centre ends up
             * wherever the LAST row through the finder happened to say. */
            c[i].x = (c[i].x * c[i].n + x) / (c[i].n + 1);
            c[i].y = (c[i].y * c[i].n + y) / (c[i].n + 1);
            c[i].mod = (c[i].mod * c[i].n + mod) / (c[i].n + 1);
            c[i].n++;
            return n;
        }
    }
    if (n >= QR_MAX_CAND) {
        return n;
    }
    c[n].x = x;
    c[n].y = y;
    c[n].mod = mod;
    c[n].n = 1;
    return n + 1;
}

static int find_finders(qr_scan_t *w, const bin_t *b)
{
    qr_cand_t *c = w->cand;
    int n = 0;
    for (int y = 0; y < b->h; y++) {
        /* The yield between decode attempts was not enough: a frame where no
         * triple survives the shape tests never reaches one, and the watchdog
         * kept firing on scans that spent all their time right here. Every
         * thirty-two rows, which is a handful of yields per pass. */
        if ((y & 31) == 0 && qr_stopped(w)) {
            return 0;
        }
        int r[5] = {0};
        int k = 0;
        bool dark = false;
        for (int x = 0; x <= b->w; x++) {
            bool d = (x < b->w) && bin_get(b, x, y);
            if (d == dark) {
                r[k]++;
                continue;
            }
            if (k < 4) {
                k++;
                r[k] = 1;
                dark = d;
                continue;
            }

            /* five runs in hand: test, then slide two along */
            float mod;
            if (dark && ratio_ok(r, &mod)) {
                int cx = x - r[4] - r[3] - r[2] / 2;
                /* Confirm on the column and both diagonals. The diagonals are
                 * what reject a horizontal bar of the right proportions. */
                float m2;
                float m3;
                float m4;
                float voff;
                if (check_line(b, cx, y, 0, 1, &m2, &voff) && check_line(b, cx, y, 1, 1, &m3, NULL) &&
                    check_line(b, cx, y, 1, -1, &m4, NULL)) {
                    float cy = (float)y + voff;
                    /* And the row again, now that the column has moved us onto
                     * the finder's true middle row. */
                    float hoff = 0;
                    float mh;
                    float fx = (float)cx;
                    if (check_line(b, cx, (int)(cy + 0.5f), 1, 0, &mh, &hoff)) {
                        fx = (float)cx + hoff;
                    }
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
                    (void)m3;
                    (void)m4;
                    n = add_cand(c, n, fx, cy, (mod + m2) / 2);
                }
            }
            r[0] = r[1];
            r[1] = r[2];
            r[2] = r[3];
            r[3] = r[4];
            r[4] = 1;
            dark = d;
        }
    }
    return n;
}

static float dist2(const qr_cand_t *a, const qr_cand_t *b)
{
    float dx = a->x - b->x;
    float dy = a->y - b->y;
    return dx * dx + dy * dy;
}

/* Of three candidates, the one opposite the longest side sits at the right
 * angle, and that is the top-left corner of the symbol. */
static void order_corners(
    const qr_cand_t *a, const qr_cand_t *b, const qr_cand_t *c, qr_cand_t *tl, qr_cand_t *tr, qr_cand_t *bl)
{
    float ab = dist2(a, b);
    float bc = dist2(b, c);
    float ca = dist2(c, a);
    qr_cand_t corner;
    qr_cand_t p;
    qr_cand_t q;
    if (ab >= bc && ab >= ca) {
        corner = *c;
        p = *a;
        q = *b;
    } else if (bc >= ab && bc >= ca) {
        corner = *a;
        p = *b;
        q = *c;
    } else {
        corner = *b;
        p = *c;
        q = *a;
    }

    /* p and q are the other two, and which is "top right" is whichever makes
     * the turn from it to the other one go clockwise. The cross product says.
     *
     * The sign is the opposite of the textbook one because image Y grows
     * DOWNWARD: for a symbol sitting square, (tr - tl) x (bl - tl) comes out
     * positive, not negative. Getting it backwards swaps the two axes, so the
     * sampled grid is the transpose of the real one -- which reads as roughly a
     * quarter of the modules being wrong rather than as anything obviously
     * broken, and every symbol failing Reed-Solomon with no clue why. */
    float cross = (p.x - corner.x) * (q.y - corner.y) - (p.y - corner.y) * (q.x - corner.x);
    *tl = corner;
    if (cross > 0) {
        *tr = p;
        *bl = q;
    } else {
        *tr = q;
        *bl = p;
    }
}

/* Modules across, from the distance between finder centres. Centres sit 3.5
 * modules in from each edge, so the span between them is size - 7. Rounded to
 * the 4k+17 a version must be.
 *
 * The module width is the one measured at the two finders that bound THIS span,
 * not the average over all three. Under a keystone the three disagree by a
 * third, and folding in the far corner's value biases a span it is not on: the
 * count came up short by a whole version on thirteen of the eighteen tilted
 * images in the corpus, and every one of them failed to read. */
static int guess_size(const qr_cand_t *tl, const qr_cand_t *tr)
{
    float mod = (tl->mod + tr->mod) / 2;
    if (mod < 0.5f) {
        return 0;
    }
    float d = sqrtf(dist2(tl, tr));
    int n = (int)(d / mod + 0.5f) + 7;
    n = ((n - 17 + 2) / 4) * 4 + 17;        /* snap to a legal size */
    if (n < 21) {
        n = 21;
    }
    if (n > CODES_MAX_MODULES) {
        n = 0;
    }
    return n;
}

/* Solve for the 8 coefficients mapping (u,v) in module space to (x,y) in the
 * image. Four point pairs, Gaussian elimination, no library. */
static bool solve_perspective(const float *u, const float *v, const float *x, const float *y, float *c)
{
    float m[8][9];
    for (int i = 0; i < 4; i++) {
        float *r0 = m[i * 2];
        float *r1 = m[i * 2 + 1];
        r0[0] = u[i];
        r0[1] = v[i];
        r0[2] = 1;
        r0[3] = r0[4] = r0[5] = 0;
        r0[6] = -x[i] * u[i];
        r0[7] = -x[i] * v[i];
        r0[8] = x[i];
        r1[0] = r1[1] = r1[2] = 0;
        r1[3] = u[i];
        r1[4] = v[i];
        r1[5] = 1;
        r1[6] = -y[i] * u[i];
        r1[7] = -y[i] * v[i];
        r1[8] = y[i];
    }
    for (int i = 0; i < 8; i++) {
        int p = i;
        for (int r = i + 1; r < 8; r++) {
            if (fabsf(m[r][i]) > fabsf(m[p][i])) {
                p = r;
            }
        }
        if (fabsf(m[p][i]) < 1e-6f) {
            return false;
        }
        if (p != i) {
            for (int k = 0; k < 9; k++) {
                float t = m[i][k];
                m[i][k] = m[p][k];
                m[p][k] = t;
            }
        }
        for (int r = 0; r < 8; r++) {
            if (r == i) {
                continue;
            }
            float f = m[r][i] / m[i][i];
            for (int k = i; k < 9; k++) {
                m[r][k] -= f * m[i][k];
            }
        }
    }
    for (int i = 0; i < 8; i++) {
        c[i] = m[i][8] / m[i][i];
    }
    return true;
}

void qr_map(const qr_transform_t *t, float u, float v, float *x, float *y)
{
    float d = t->c[6] * u + t->c[7] * v + 1.0f;
    if (fabsf(d) < 1e-9f) {
        d = 1e-9f;
    }
    *x = (t->c[0] * u + t->c[1] * v + t->c[2]) / d;
    *y = (t->c[3] * u + t->c[4] * v + t->c[5]) / d;
}

/* Centre dark, ring light, ring of ring dark, probed at a given module size.
 *
 * Strict on purpose: a WRONG hit puts the fourth corner somewhere invented,
 * which is worse than not looking at all. Two attempts at a scale-free test
 * both made the corpus worse -- 114 down to 76, then 125 down to 67 -- by
 * matching things that are not alignment patterns.
 *
 * One scale, the one measured at the finders. Trying four spanning the range a
 * keystone produces was measured and changed nothing, so it is not kept: the
 * pattern is not being missed because the probe is the wrong size. */
static bool probe_at(const bin_t *b, int x, int y, int s)
{
    if (s < 1) {
        return false;
    }
    if (bin_get(b, x + s, y) || bin_get(b, x - s, y) || bin_get(b, x, y + s) || bin_get(b, x, y - s)) {
        return false;
    }
    return bin_get(b, x + 2 * s, y) && bin_get(b, x - 2 * s, y) && bin_get(b, x, y + 2 * s) &&
           bin_get(b, x, y - 2 * s);
}

static bool probe(const bin_t *b, int x, int y, float mod)
{
    static const float SCALE[] = {1.0f};
    for (unsigned i = 0; i < sizeof SCALE / sizeof SCALE[0]; i++) {
        if (probe_at(b, x, y, (int)(mod * SCALE[i] + 0.5f))) {
            return true;
        }
    }
    return false;
}

/* Hunt for the alignment pattern whose centre should be near (u,v) in module
 * space. It is a 5x5 bullseye: dark, light, dark. Searched in a small window
 * because the affine guess is already close. */
static bool find_align(
    const bin_t *b, const qr_transform_t *approx, float u, float v, float mod, float *ax, float *ay)
{
    float gx;
    float gy;
    qr_map(approx, u, v, &gx, &gy);

    /* How big a module is HERE, asked of the transform rather than assumed
     * from the finders. Under perspective the far corner can be a third
     * smaller, and probing it at the near corner's scale steps clean over the
     * pattern -- which is why the strict test kept failing on exactly the
     * images it exists for. The map already knows; it only had to be asked. */
    float nx;
    float ny;
    qr_map(approx, u + 1.0f, v, &nx, &ny);
    float local = sqrtf((nx - gx) * (nx - gx) + (ny - gy) * (ny - gy));
    if (local > 0.5f && local < mod * 4.0f) {
        mod = local;
    }
    /* Ten modules of slack, which sounds absurd until you measure it: under a
     * strong keystone the affine estimate of this point lands more than four
     * modules away, and a window sized for a good guess finds nothing on
     * exactly the images the pattern exists to rescue. It is one ring search
     * per symbol, and it stops as soon as it hits. */
    int win = (int)(mod * 10.0f) + 8;

    for (int r = 0; r <= win; r++) {
        for (int dy = -r; dy <= r; dy++) {
            for (int dx = -r; dx <= r; dx++) {
                if (abs(dx) != r && abs(dy) != r) {
                    continue;   /* ring only */
                }
                int x = (int)(gx + dx);
                int y = (int)(gy + dy);
                if (!bin_get(b, x, y)) {
                    continue;
                }
                if (probe(b, x, y, mod)) {
                    *ax = (float)x;
                    *ay = (float)y;
                    return true;
                }
            }
        }
    }
    return false;
}

/* Partial selection sort: only the first DETECT_CAND need be in place. */
static void largest_first(qr_cand_t *c, int n)
{
    for (int i = 0; i < DETECT_CAND; i++) {
        int best = i;
        for (int j = i + 1; j < n; j++) {
            if (c[j].mod > c[best].mod) {
                best = j;
            }
        }
        if (best != i) {
            qr_cand_t t = c[i];
            c[i] = c[best];
            c[best] = t;
        }
    }
}

/* Cheapest test first: whether three candidates can be the finders of one symbol; returns its size, 0 when not. */
static int triple_shape(
    const qr_cand_t *ci, const qr_cand_t *cj, const qr_cand_t *ck, qr_cand_t *tl, qr_cand_t *tr, qr_cand_t *bl, float *module)
{
    float m = (ci->mod + cj->mod + ck->mod) / 3;
    /* module sizes must agree: three unrelated blobs will not */
    if (fabsf(ci->mod - m) > m * 0.5f || fabsf(cj->mod - m) > m * 0.5f || fabsf(ck->mod - m) > m * 0.5f) {
        return 0;
    }

    order_corners(ci, cj, ck, tl, tr, bl);

    float d1 = dist2(tl, tr);
    float d2 = dist2(tl, bl);
    if (d1 < 1 || d2 < 1) {
        return 0;
    }
    float ratio = d1 > d2 ? d1 / d2 : d2 / d1;
    if (ratio > 1.8f) {
        return 0; /* not square enough */
    }

    float hyp = dist2(tr, bl);
    /* Pythagoras, loosely: the right angle has to be a right angle */
    if (fabsf(hyp - (d1 + d2)) > (d1 + d2) * 0.5f) {
        return 0;
    }

    int size = guess_size(tl, tr);
    if (size < 21) {
        return 0;
    }
    *module = m;
    return size;
}

/* Maps a finder triple to candidate symbols; returns how many are found so far. */
static int emit_symbol(const bin_t *b, qr_symbol_t *out, int found, int max, const qr_cand_t *tl,
    const qr_cand_t *tr, const qr_cand_t *bl, int size, float m)
{
    float u[4];
    float v[4];
    float px[4];
    float py[4];
    float e = size - 3.5f;
    u[0] = 3.5f;
    v[0] = 3.5f;
    px[0] = tl->x;
    py[0] = tl->y;
    u[1] = e;
    v[1] = 3.5f;
    px[1] = tr->x;
    py[1] = tr->y;
    u[2] = 3.5f;
    v[2] = e;
    px[2] = bl->x;
    py[2] = bl->y;
    /* the parallelogram's fourth point, as a first guess */
    u[3] = e;
    v[3] = e;
    px[3] = tr->x + bl->x - tl->x;
    py[3] = tr->y + bl->y - tl->y;

    qr_transform_t t;
    if (!solve_perspective(u, v, px, py, t.c)) {
        return found;
    }

    /* Emit the parallelogram version, and -- when an alignment
     * pattern turns up near the far corner -- the version that uses
     * it as well.
     *
     * Not one or the other, BOTH. Three finders give an affine map
     * and the far corner is exactly where affine stops being true,
     * so the alignment pattern is what a tilted symbol needs; but
     * an alignment hit that is really something else puts that
     * corner somewhere invented, which is worse than not looking.
     * Deciding between them by inspection means being right about
     * which is which. Handing both to the decoder means being right
     * about neither: Reed-Solomon adjudicates, it has refused every
     * bad grid it has been given so far, and the loser costs one
     * decode attempt. */
    float axc = px[3];
    float ayc = py[3];
    int ver = (size - 17) / 4;
    bool have_align = false;
    qr_transform_t t2;
    if (ver >= 2) {
        float ax;
        float ay;
        if (find_align(b, &t, size - 6.5f, size - 6.5f, m, &ax, &ay)) {
            float u2[4] = {u[0], u[1], u[2], size - 6.5f};
            float v2[4] = {v[0], v[1], v[2], size - 6.5f};
            float x2[4] = {px[0], px[1], px[2], ax};
            float y2[4] = {py[0], py[1], py[2], ay};
            if (solve_perspective(u2, v2, x2, y2, t2.c)) {
                have_align = true;
                axc = ax;
                ayc = ay;
            }
        }
    }

    for (int pass = 0; pass < (have_align ? 2 : 1) && found < max; pass++) {
        out[found].t = pass == 0 && have_align ? t2 : t;
        out[found].grid = NULL;
        out[found].size = size;
        out[found].module = m;
        out[found].cx[0] = tl->x;
        out[found].cy[0] = tl->y;
        out[found].cx[1] = tr->x;
        out[found].cy[1] = tr->y;
        out[found].cx[2] = axc;
        out[found].cy[2] = ayc;
        out[found].cx[3] = bl->x;
        out[found].cy[3] = bl->y;
        found++;
    }
    return found;
}

int qr_detect(qr_scan_t *w, const bin_t *b, qr_symbol_t *out, int max)
{
    qr_cand_t *c = w->cand;
    int n = find_finders(w, b);
    if (n < 3) {
        return 0;
    }

    /* THE BIGGEST FEW, BECAUSE THE LOOP BELOW IS CUBIC.
     *
     * "n is small in practice" was the assumption, and it is false for the one
     * thing a camera is most often pointed at: a screenful of text produces
     * hundreds of small dark blobs, every one finder-like enough to survive
     * find_finders(). At the 256 this array holds, the triple loop is 2.8
     * million iterations of floating-point work -- and codes_scan_gray() runs
     * the whole detector twice when nothing is found, once more through a
     * blur. That is where the seconds went: the task watchdog fired with
     * "CPU 1: cam_scan" holding the core, and a scan never returned at all.
     *
     * A real code's three finders are among the largest candidates in the
     * frame -- they are a seventh of the symbol each, and the symbol is the
     * subject. Keeping the largest 32 bounds the loop at 4,960 triples,
     * roughly five hundred times less, and leaves a code that is actually
     * being photographed comfortably inside the set. */
    if (n > DETECT_CAND) {
        /* Partial selection sort: only the first DETECT_CAND need be in place. */
        largest_first(c, n);
        n = DETECT_CAND;
    }

    int found = 0;
    /* A BUDGET, BECAUSE GEOMETRY IS NOT THE EXPENSIVE PART.
     *
     * Capping the candidates bounded this loop, and the scan still never
     * returned: what costs is what happens AFTER a triple passes the shape
     * tests -- solving a perspective, hunting the alignment pattern, sampling
     * a grid and running Reed-Solomon over it. A cluttered frame yields many
     * plausible-looking squares and every one of them is paid for in full, and
     * then paid for again, because codes_scan_gray() runs the whole detector a
     * second time through a blur when the first pass finds nothing.
     *
     * Twenty-four attempts is far more than a frame with a code in it needs;
     * the real symbol's finders are the largest candidates and its triple is
     * reached early. It is a bound on the worst case, not on the good one. */
    int attempts = 0;
    /* Every triple, cheapest test first. */
    for (int i = 0; i < n && found < max; i++) {
        for (int j = i + 1; j < n && found < max; j++) {
            for (int k = j + 1; k < n && found < max; k++) {
                qr_cand_t tl;
                qr_cand_t tr;
                qr_cand_t bl;
                float m;
                int size = triple_shape(&c[i], &c[j], &c[k], &tl, &tr, &bl, &m);
                if (!size) {
                    continue;
                }

                if (++attempts > DETECT_TRIES) {
                    return found;
                }
                /* What follows -- perspective, alignment hunt, grid sampling,
                 * Reed-Solomon -- is hundreds of milliseconds on a cluttered
                 * frame. Measured: 264 ms for a whole scan with few
                 * candidates, 20276 ms for one that had to work for it. Give
                 * the core back before each. */
                if (qr_stopped(w)) {
                    return found;
                }

                /* Three points give an affine map. Good enough to go looking
                 * for the alignment pattern, not good enough to sample with. */
                found = emit_symbol(b, out, found, max, &tl, &tr, &bl, size, m);
            }
        }
    }
    return found;
}

/* --- putting the fourth corner right, when nothing decoded ----------------- */

/* How crisp the grid is: for every module, how far its 3x3 vote is from
 * unanimous. A grid that sits right reads nine-for-nine almost everywhere; a
 * grid that is off samples across module boundaries and the votes split.
 *
 * The point of this measure is that it needs NO known modules. Eight earlier
 * attempts all tried to LOCATE the alignment pattern in the picture and put the
 * corner there, and all eight failed on the images that need it most -- because
 * under a strong keystone the pattern is exactly where the guess is worst, so
 * the search is looking in the wrong place with the wrong probe size. This asks
 * a different question. Not "where is the pattern", but "which grid explains
 * the pixels", and it can be asked about the data area too, which is most of
 * the symbol and is never where the search was looking.
 *
 * `best` is the score to beat, negative for none. The sum only grows, so a grid
 * that has reached it has lost and the rest of its rows are not read: the
 * winner is the same, and on the corpus's tilted symbols it takes half the
 * samples or fewer. */
static long grid_sharpness(const bin_t *b, const qr_transform_t *t, int size, long best)
{
    const float *c = t->c;
    long s = 0;
    for (int v = 0; v < size && (best < 0 || s < best); v++) {
        uint8_t dark[CODES_MAX_MODULES] = {0};
        for (int dy = -1; dy <= 1; dy++) {
            /* qr_map() with the row's share worked out once, and one division a
             * sample instead of two: this loop is nearly all of what a hard
             * scan costs. */
            const float fv = v + 0.5f + dy * 0.33f;
            const float kx = c[1] * fv + c[2];
            const float ky = c[4] * fv + c[5];
            const float kd = c[7] * fv + 1.0f;
            for (int u = 0; u < size; u++) {
                for (int dx = -1; dx <= 1; dx++) {
                    const float fu = u + 0.5f + dx * 0.33f;
                    float d = c[6] * fu + kd;
                    if (fabsf(d) < 1e-9f) {
                        d = 1e-9f;
                    }
                    d = 1.0f / d;
                    const int x = (int)((c[0] * fu + kx) * d + 0.5f);
                    const int y = (int)((c[3] * fu + ky) * d + 0.5f);
                    dark[u] += bin_get(b, x, y);
                }
            }
        }
        for (int u = 0; u < size; u++) {
            s += dark[u] < 5 ? dark[u] : 9 - dark[u];
        }
    }
    return s;
}

/* Rebuild the transform with the fourth corner moved by (dx,dy). The other
 * three are the finder centres and stay put: they are measured, not guessed. */
static bool with_corner(const qr_symbol_t *s, float dx, float dy, qr_transform_t *out)
{
    float e = s->size - 3.5f;
    float u[4] = {3.5f, e, 3.5f, e};
    float v[4] = {3.5f, 3.5f, e, e};
    float x[4] = {s->cx[0], s->cx[1], s->cx[3], s->cx[1] + s->cx[3] - s->cx[0] + dx};
    float y[4] = {s->cy[0], s->cy[1], s->cy[3], s->cy[1] + s->cy[3] - s->cy[0] + dy};
    return solve_perspective(u, v, x, y, out->c);
}

bool qr_refine(qr_scan_t *w, const bin_t *b, qr_symbol_t *s)
{
    if (s->size < 21 || s->module < 1.0f) {
        return false;
    }

    /* Coarse first, a step of one module, out to eight modules each way. Eight
     * because that is what the corpus needs: the parallelogram guess for the
     * far corner of a strongly tilted symbol lands five or six modules out, and
     * a window sized for a good guess never contains the answer. */
    float best_dx = 0;
    float best_dy = 0;
    long best = -1;
    for (int iy = -8; iy <= 8; iy++) {
        for (int ix = -8; ix <= 8; ix++) {
            qr_transform_t t;
            float dx = ix * s->module;
            float dy = iy * s->module;
            if (!with_corner(s, dx, dy, &t)) {
                continue;
            }
            /* Up to 389 grids of up to 97x97 modules, nine samples each: the
             * longest stretch of arithmetic in a scan, and a single grid can
             * take tens of milliseconds. Asking once per grid is what makes a
             * scan nobody wants stop promptly. */
            if (qr_stopped(w)) {
                return false;
            }
            long q = grid_sharpness(b, &t, s->size, best);
            if (best < 0 || q < best) {
                best = q;
                best_dx = dx;
                best_dy = dy;
            }
        }
    }
    if (best < 0) {
        return false;
    }

    /* Then walk in on the winner, halving the step. Refining the runners-up as
     * well was measured and never once beat the winner, so it is not done. */
    float step = s->module / 2;
    for (int pass = 0; pass < 4; pass++) {
        float cx = best_dx;
        float cy = best_dy;
        for (int iy = -2; iy <= 2; iy++) {
            for (int ix = -2; ix <= 2; ix++) {
                qr_transform_t t;
                float dx = cx + ix * step;
                float dy = cy + iy * step;
                if (!with_corner(s, dx, dy, &t)) {
                    continue;
                }
                if (qr_stopped(w)) {
                    return false;
                }
                long q = grid_sharpness(b, &t, s->size, best);
                if (q < best) {
                    best = q;
                    best_dx = dx;
                    best_dy = dy;
                }
            }
        }
        step /= 2;
    }

    qr_transform_t t;
    if (!with_corner(s, best_dx, best_dy, &t)) {
        return false;
    }
    s->t = t;
    s->grid = NULL;
    qr_map(&t, s->size - 3.5f, s->size - 3.5f, &s->cx[2], &s->cy[2]);
    return true;
}

/* --- a piecewise grid, for big symbols under a keystone -------------------- */

/* The alignment pattern centres, in modules: the specification's table, as the
 * encoder and decoder compute it. */
static int align_lines(int ver, int *out)
{
    if (ver < 2) {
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

void qr_map_symbol(const qr_symbol_t *s, float u, float v, float *x, float *y)
{
    const qr_grid_t *g = s->grid;
    if (!g || g->n < 2) {
        qr_map(&s->t, u, v, x, y);
        return;
    }
    /* The cell whose lattice lines bracket (u,v); past the outer lines, the
     * outermost cell carries on -- the finders and the edge modules sit
     * there, at most seven modules out. */
    int i = 0;
    int j = 0;
    while (i < g->n - 2 && u >= g->pos[i + 1]) {
        i++;
    }
    while (j < g->n - 2 && v >= g->pos[j + 1]) {
        j++;
    }
    qr_map(&g->cell[j][i], u, v, x, y);
}

/* How much (cx,cy) looks like an alignment pattern -- the 5x5 bullseye of dark
 * ring, light ring, dark centre -- with modules ex and ey wide: one point per
 * module of the twenty-five that agrees. */
static int align_score(const bin_t *b, float cx, float cy, float exx, float exy, float eyx, float eyy)
{
    int score = 0;
    for (int dy = -2; dy <= 2; dy++) {
        for (int dx = -2; dx <= 2; dx++) {
            const int ring = abs(dx) > abs(dy) ? abs(dx) : abs(dy);
            const bool want = ring != 1;
            const float x = cx + dx * exx + dy * eyx;
            const float y = cy + dx * exy + dy * eyy;
            if (bin_get(b, (int)(x + 0.5f), (int)(y + 0.5f)) == want) {
                score++;
            }
        }
    }
    return score;
}

/* Where the pattern centred at module (u,v) really is, searched within three
 * modules of where `t` puts it, on a quarter-module lattice in the symbol's own
 * axes. Among positions that tie on the best score, their mean: a pattern a
 * module and a half across matches over a little square of offsets, and its
 * middle is the centre to better than the step. */
static bool locate_align(const bin_t *b, const qr_transform_t *t, float u, float v, float *ox, float *oy)
{
    float px;
    float py;
    float ax;
    float ay;
    float bx;
    float by;
    qr_map(t, u, v, &px, &py);
    qr_map(t, u + 1.0f, v, &ax, &ay);
    qr_map(t, u, v + 1.0f, &bx, &by);
    const float exx = ax - px;
    const float exy = ay - py;
    const float eyx = bx - px;
    const float eyy = by - py;
    if (exx * exx + exy * exy < 1.0f || eyx * eyx + eyy * eyy < 1.0f) {
        return false;
    }

    int best = -1;
    int ties = 0;
    float sx = 0;
    float sy = 0;
    for (int jb = -12; jb <= 12; jb++) {
        for (int ia = -12; ia <= 12; ia++) {
            const float a = ia * 0.25f;
            const float c = jb * 0.25f;
            const float x = px + a * exx + c * eyx;
            const float y = py + a * exy + c * eyy;
            const int sc = align_score(b, x, y, exx, exy, eyx, eyy);
            if (sc > best) {
                best = sc;
                ties = 0;
                sx = sy = 0;
            }
            if (sc == best) {
                sx += x;
                sy += y;
                ties++;
            }
        }
    }
    /* Twenty-three of twenty-five: a module or two lost to blur or noise, not
     * a patch of data that happens to have a dark middle. */
    if (best < 23 || ties == 0) {
        return false;
    }
    *ox = sx / ties;
    *oy = sy / ties;
    return true;
}

/* The homography that best fits n >= 4 correspondences, by least squares
 * over the same two linear equations per point that solve_perspective()
 * takes exactly from four. */
static bool fit_perspective(int n, const float *u, const float *v, const float *x, const float *y, float *c)
{
    double a[8][9] = {{0}};
    for (int k = 0; k < n; k++) {
        const double r0[9] = {u[k], v[k], 1, 0, 0, 0, -x[k] * u[k], -x[k] * v[k], x[k]};
        const double r1[9] = {0, 0, 0, u[k], v[k], 1, -y[k] * u[k], -y[k] * v[k], y[k]};
        for (int i = 0; i < 8; i++) {
            for (int j = 0; j < 9; j++) {
                a[i][j] += r0[i] * r0[j] + r1[i] * r1[j];
            }
        }
    }
    for (int i = 0; i < 8; i++) {
        int p = i;
        for (int r = i + 1; r < 8; r++) {
            if (fabs(a[r][i]) > fabs(a[p][i])) {
                p = r;
            }
        }
        if (fabs(a[p][i]) < 1e-12) {
            return false;
        }
        if (p != i) {
            for (int k = 0; k < 9; k++) {
                double t = a[i][k];
                a[i][k] = a[p][k];
                a[p][k] = t;
            }
        }
        for (int r = 0; r < 8; r++) {
            if (r == i) {
                continue;
            }
            const double f = a[r][i] / a[i][i];
            for (int k = i; k < 9; k++) {
                a[r][k] -= f * a[i][k];
            }
        }
    }
    for (int i = 0; i < 8; i++) {
        c[i] = (float)(a[i][8] / a[i][i]);
    }
    return true;
}

static void nodes_fill(
    const qr_transform_t *cur, const int *line, int n, bool found[4][4], float nx[4][4], float ny[4][4])
{
    for (int j = 0; j < n; j++) {
        for (int i = 0; i < n; i++) {
            if (!found[j][i]) {
                qr_map(cur, line[i] + 0.5f, line[j] + 0.5f, &nx[j][i], &ny[j][i]);
            }
        }
    }
}

/* One perspective per cell between adjacent alignment nodes. */
static bool cells_solve(qr_grid_t *g, const int *line, int n, float nx[4][4], float ny[4][4])
{
    g->n = n;
    for (int i = 0; i < n; i++) {
        g->pos[i] = line[i] + 0.5f;
    }
    for (int j = 0; j + 1 < n; j++) {
        for (int i = 0; i + 1 < n; i++) {
            const float u[4] = {g->pos[i], g->pos[i + 1], g->pos[i], g->pos[i + 1]};
            const float v[4] = {g->pos[j], g->pos[j], g->pos[j + 1], g->pos[j + 1]};
            const float x[4] = {nx[j][i], nx[j][i + 1], nx[j + 1][i], nx[j + 1][i + 1]};
            const float y[4] = {ny[j][i], ny[j][i + 1], ny[j + 1][i], ny[j + 1][i + 1]};
            if (!solve_perspective(u, v, x, y, g->cell[j][i].c)) {
                return false;
            }
        }
    }
    return true;
}

bool qr_piecewise(qr_scan_t *w, const bin_t *b, qr_symbol_t *s)
{
    const int ver = (s->size - 17) / 4;
    int line[8];
    const int n = align_lines(ver, line);
    if (n < 2 || n > 4) {
        return false;
    }

    /* What is known for certain: the three finder centres. */
    float pu[3 + 16];
    float pv[3 + 16];
    float px[3 + 16];
    float py[3 + 16];
    int np = 3;
    const float e = s->size - 3.5f;
    pu[0] = 3.5f;
    pv[0] = 3.5f;
    px[0] = s->cx[0];
    py[0] = s->cy[0];
    pu[1] = e;
    pv[1] = 3.5f;
    px[1] = s->cx[1];
    py[1] = s->cy[1];
    pu[2] = 3.5f;
    pv[2] = e;
    px[2] = s->cx[3];
    py[2] = s->cy[3];

    /* NEAR TO FAR, REFITTING AS IT GOES. Measured on the corpus's version-12
     * keystone: the map built from the finders and one guessed corner puts the
     * three patterns nearest the top-left within a module, and the three far
     * ones three to five modules out -- outside any window that is safe to
     * search. Every pattern found joins the finder centres in a least-squares
     * fit, and the next search is predicted from that, so the guess walks out
     * across the symbol on measured points instead of extrapolating from one
     * corner. Twice round, for any pattern the first pass predicted too far. */
    qr_transform_t cur = s->t;
    bool found[4][4] = {{false}};
    float nx[4][4];
    float ny[4][4];
    int measured = 0;
    for (int round = 0; round < 2; round++) {
        for (int d = 0; d <= 2 * (n - 1); d++) {
            for (int j = 0; j < n; j++) {
                const int i = d - j;
                if (i < 0 || i >= n || found[j][i]) {
                    continue;
                }
                const bool finder = (i == 0 && j == 0) || (i == n - 1 && j == 0) || (i == 0 && j == n - 1);
                if (finder) {
                    continue;
                }
                const float u = line[i] + 0.5f;
                const float v = line[j] + 0.5f;
                if (qr_stopped(w)) {
                    return false;
                }
                if (!locate_align(b, &cur, u, v, &nx[j][i], &ny[j][i])) {
                    continue;
                }
                found[j][i] = true;
                measured++;
                pu[np] = u;
                pv[np] = v;
                px[np] = nx[j][i];
                py[np] = ny[j][i];
                np++;
                qr_transform_t fit;
                if (fit_perspective(np, pu, pv, px, py, fit.c)) {
                    cur = fit;
                }
            }
        }
    }
    if (measured == 0) {
        return false;
    }

    /* The nodes nothing was measured at -- the three under the finders, and
     * any pattern not found -- come from the fit over everything that was. */
    nodes_fill(&cur, line, n, found, nx, ny);

    if (!cells_solve(&w->grid, line, n, nx, ny)) {
        return false;
    }
    s->grid = &w->grid;
    return true;
}
