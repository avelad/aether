/* gsm_air.h. */
#include "gsm_air.h"

#include <math.h>
#include <string.h>

#define PI2    (2 * 3.14159265358979323846)
#define SYMBOL (6.0 / 1625000) /* 3.69 us */
#define FRAME  1250            /* symbols: eight slots of 156.25 */

/* ---- messages ---- */

static void head(uint8_t *m, uint8_t type)
{
    memset(m, 0x2b, 23); /* the padding */
    m[0] = 0x55;         /* the length, which nobody here reads */
    m[1] = 0x06;
    m[2] = type;
}
static void area(uint8_t *b, int mcc, int mnc, int lac)
{
    b[0] = (uint8_t)(mcc / 10 % 10 << 4 | mcc / 100);
    b[1] = (uint8_t)(0xf0 | mcc % 10);
    b[2] = (uint8_t)(mnc % 10 << 4 | mnc / 10);
    b[3] = (uint8_t)(lac >> 8);
    b[4] = (uint8_t)lac;
}
void gsm_air_si1(uint8_t *m, const uint8_t *own)
{
    head(m, 0x19);
    memcpy(m + 3, own, 16);
    memset(m + 19, 0, 3);
}
void gsm_air_si2(uint8_t *m, const uint8_t *near)
{
    head(m, 0x1a);
    memcpy(m + 3, near, 16);
    m[19] = 0xff;
    memset(m + 20, 0, 3);
}
void gsm_air_si2ter(uint8_t *m, const uint8_t *near)
{
    head(m, 0x03);
    memcpy(m + 3, near, 16);
}
void gsm_air_si3(uint8_t *m, int mcc, int mnc, int lac, int ci, bool barred)
{
    head(m, 0x1b);
    m[3] = (uint8_t)(ci >> 8);
    m[4] = (uint8_t)ci;
    area(m + 5, mcc, mnc, lac);
    memset(m + 10, 0, 9);
    m[16] = barred ? 2 : 0;
}
void gsm_air_si4(uint8_t *m, int mcc, int mnc, int lac)
{
    head(m, 0x1c);
    area(m + 3, mcc, mnc, lac);
    memset(m + 8, 0, 5);
}
void gsm_air_bitmap(uint8_t *list, const int *n, int count)
{
    memset(list, 0, 16);
    for (int i = 0; i < count; i++) {
        /* 124 is the third octet's... the table runs down to 1, the last bit. */
        const int bit = 128 - n[i];
        list[bit / 8] |= (uint8_t)(0x80 >> bit % 8);
    }
}
void gsm_air_variable(uint8_t *list, const int *n, int count)
{
    memset(list, 0, 16);
    list[0] = (uint8_t)(0x8e | n[0] >> 9);
    list[1] = (uint8_t)(n[0] >> 1);
    list[2] = (uint8_t)(n[0] << 7);
    for (int i = 1; i < count; i++) {
        const int bit = 16 + ((n[i] - n[0]) & 1023);
        list[bit / 8] |= (uint8_t)(0x80 >> bit % 8);
    }
}

/* ---- codes ---- */

/* n bits and their check bits, by long division over a register of w. */
static void check(uint8_t *b, int n, const uint8_t *taps, int ntaps, int w)
{
    uint8_t reg[40] = {0}; /* reg[i]: the power i */
    for (int i = 0; i < n; i++) {
        const int feed = reg[w - 1] ^ b[i];
        for (int k = w - 1; k; k--) {
            reg[k] = reg[k - 1];
        }
        reg[0] = 0;
        for (int k = 0; feed && k < ntaps; k++) {
            reg[taps[k]] ^= 1;
        }
    }
    for (int k = 0; k < w; k++) {
        b[n + k] = !reg[w - 1 - k];
    }
}
static void convolve(const uint8_t *u, int n, uint8_t *c)
{
#define U(k) ((k) < 0 ? 0 : u[k])
    for (int k = 0; k < n; k++) {
        c[2 * k] = U(k) ^ U(k - 3) ^ U(k - 4);
        c[2 * k + 1] = U(k) ^ U(k - 1) ^ U(k - 3) ^ U(k - 4);
    }
#undef U
}

void gsm_air_sch_bits(int bsic, int fn, uint8_t *out78)
{
    const int t1 = fn / (26 * 51);
    const int t2 = fn % 26;
    const int t3 = (fn % 51 - 1) / 10;
    /* Four octets of 44.018 9.1.30a, bit 1 of each sent first. */
    const int o[4] = {(bsic & 63) << 2 | t1 >> 9, t1 >> 1 & 255, (t1 & 1) << 7 | t2 << 2 | t3 >> 1, t3 & 1};
    uint8_t u[39] = {0};
    for (int i = 0; i < 25; i++) {
        u[i] = o[i / 8] >> (i % 8) & 1;
    }
    static const uint8_t TAPS[] = {0, 2, 4, 5, 6, 8};
    check(u, 25, TAPS, sizeof TAPS, 10);
    convolve(u, 39, out78);
}
void gsm_air_block_bits(const uint8_t *msg, uint8_t (*out)[114])
{
    uint8_t u[228] = {0};
    uint8_t c[456];
    for (int i = 0; i < 184; i++) {
        u[i] = msg[i / 8] >> (i % 8) & 1;
    }
    /* (D23 + 1)(D17 + D3 + 1) */
    static const uint8_t TAPS[] = {0, 3, 17, 23, 26};
    check(u, 184, TAPS, sizeof TAPS, 40);
    convolve(u, 228, c);
    for (int k = 0; k < 456; k++) {
        out[k % 4][2 * (49 * k % 57) + k % 8 / 4] = c[k];
    }
}

/* ---- the carrier ---- */

static const char *const TRAIN[8] = {"00100101110000100010010111", "00101101110111100010110111",
    "01000011101110100100001110", "01000111101101000100011110", "00011010111001000001101011",
    "01001110101100000100111010", "10100111110110001010011111", "11101111000100101110111100"};
static const char SYNC[] = "1011100101100010000001000000111100101101010001010111011000011011";

/* The first slot's burst of a frame: 148 bits. */
static void slot0(const gsm_air_cell_t *c, int fn, uint8_t *b)
{
    const int t3 = fn % 51;
    memset(b, 0, 148);
    if (t3 % 10 == 0 && t3 < 50) {
        return; /* all zeros: a tone */
    }
    if (t3 % 10 == 1) {
        uint8_t e[78];
        gsm_air_sch_bits(c->bsic, fn, e);
        memcpy(b + 3, e, 39);
        for (int i = 0; i < 64; i++) {
            b[42 + i] = SYNC[i] == '1';
        }
        memcpy(b + 106, e + 39, 39);
        return;
    }
    for (int i = 0; i < 26; i++) {
        b[61 + i] = TRAIN[c->bsic & 7][i] == '1';
    }
    if (t3 >= 2 && t3 <= 5) {
        uint8_t e[4][114];
        gsm_air_block_bits(c->si[fn / 51 % 8], e);
        memcpy(b + 3, e[t3 - 2], 57);
        b[60] = b[87] = 1;
        memcpy(b + 88, e[t3 - 2] + 57, 57);
        return;
    }
    uint32_t x = (uint32_t)fn * 2654435761u + 1; /* somebody's: random */
    for (int i = 3; i < 145; i++) {
        x = x * 1664525u + 1013904223u;
        if (i < 61 || i > 86) {
            b[i] = x >> 31;
        }
    }
}

/* The bit in symbol n, counted from the cell's time zero. */
typedef struct {
    int64_t frame;
    uint8_t b[148];
    bool set;
} memo_t;
static int bit_at(const gsm_air_cell_t *c, memo_t *memo, int64_t n)
{
    int64_t f = n / FRAME;
    int at = (int)(n % FRAME);
    if (at < 0) {
        at += FRAME;
        f--;
    }
    if (at < 148) {
        if (!memo->set || memo->frame != f) {
            memo->frame = f;
            memo->set = true;
            slot0(c, (int)(((c->fn + f) % 2715648 + 2715648) % 2715648), memo->b);
        }
        return memo->b[at];
    }
    uint32_t x = (uint32_t)n * 2654435761u ^ (uint32_t)(n >> 32) ^ (uint32_t)c->bsic << 9;
    x ^= x >> 15;
    x *= 2246822519u;
    return x >> 31;
}

/* The phase a symbol has turned, t symbols after its start, of a quarter turn:
 * the integral of a rectangle through a Gaussian filter of BT 0.3. */
#define SPAN  4 /* symbols it takes */
#define STEPS 32
static float s_q[SPAN * STEPS + 1];
static void pulse_make(void)
{
    const double d = sqrt(log(2)) / (PI2 * 0.3) * 1.0;
    double sum = 0;
    double g[SPAN * STEPS + 1];
    for (int i = 0; i <= SPAN * STEPS; i++) {
        const double t = (double)i / STEPS - SPAN / 2.0;
        g[i] = 0.5 * (erf((t + 0.5) / (d * sqrt(2))) - erf((t - 0.5) / (d * sqrt(2))));
        sum += g[i];
    }
    double q = 0;
    for (int i = 0; i <= SPAN * STEPS; i++) {
        q += g[i] / sum;
        s_q[i] = (float)q;
    }
}
static double turned(double t)
{
    if (t <= 0) {
        return 0;
    }
    if (t >= SPAN) {
        return 1;
    }
    const double x = t * STEPS;
    const int i = (int)x;
    return s_q[i] + (s_q[i + 1] - s_q[i]) * (x - i);
}

static float noise(uint32_t *seed)
{
    float sum = 0;
    for (int i = 0; i < 4; i++) {
        *seed = *seed * 1664525u + 1013904223u;
        sum += (float)(*seed >> 16) / 65536.0f - 0.5f;
    }
    return sum * 1.7320508f; /* variance one */
}

/* Whole turns up to symbol n. They are counted from the guard time before the
 * frame's first slot, so that one call's samples join the last one's; the jump
 * there is where nobody listens. */
#define GUARD 6
static double count_turn(const gsm_air_cell_t *c, memo_t *memo, int64_t n, double turns)
{
    if (((n + GUARD) % FRAME + FRAME) % FRAME == 0) {
        turns = 0;
    }
    return turns + (bit_at(c, memo, n) ^ bit_at(c, memo, n - 1) ? -0.25 : 0.25);
}

/* One cell's, added to x. */
static void add(const gsm_air_cell_t *c, int64_t at, double late, float share, float *x, size_t pairs)
{
    memo_t memo = {0};
    const double rate = 1 + c->ppm * 1e-6;
    const double t0 = ((double)at / GSM_AIR_RATE * rate + c->ahead) / SYMBOL - late;
    int64_t next = (int64_t)floor(t0) - 4 * SPAN; /* the first symbol not in `turns` whole */
    double turns = 0;
    const double hz = (double)c->khz * 1e3 * c->ppm * 1e-6;
    for (int64_t n = next - ((next + GUARD) % FRAME + FRAME) % FRAME; n < next; n++) {
        turns = count_turn(c, &memo, n, turns);
    }
    double carrier = hz * (double)at / GSM_AIR_RATE;
    carrier -= floor(carrier);
    for (size_t i = 0; i < pairs; i++) {
        const double t = t0 + (double)i * rate / GSM_AIR_RATE / SYMBOL;
        while ((double)next + SPAN <= t) {
            turns = count_turn(c, &memo, next++, turns);
        }
        double p = turns;
        for (int64_t n = next; (double)n < t; n++) {
            const double a = bit_at(c, &memo, n) ^ bit_at(c, &memo, n - 1) ? -0.25 : 0.25;
            p += a * turned(t - (double)n);
        }
        p += carrier + hz * (double)i / GSM_AIR_RATE;
        x[2 * i] += share * c->amplitude * (float)cos(PI2 * p);
        x[2 * i + 1] += share * c->amplitude * (float)sin(PI2 * p);
    }
}

void gsm_air_read(const gsm_air_cell_t *cells, int n, uint32_t khz, int64_t at, float level, uint32_t *seed,
    int8_t *iq, size_t pairs)
{
    enum {
        PART = 1024
    };
    float x[2 * PART];
    if (s_q[SPAN * STEPS] == 0) {
        pulse_make();
    }
    while (pairs) {
        const size_t k = pairs < PART ? pairs : PART;
        for (size_t i = 0; i < 2 * k; i++) {
            x[i] = level * noise(seed);
        }
        for (int c = 0; c < n; c++) {
            if (cells[c].khz == khz) {
                add(&cells[c], at, 0, 1, x, k);
                if (cells[c].echo > 0) {
                    add(&cells[c], at, 1.5, cells[c].echo, x, k);
                }
            }
        }
        for (size_t i = 0; i < 2 * k; i++) {
            iq[i] = (int8_t)lrintf(fmaxf(-127, fminf(127, x[i])));
        }
        iq += 2 * k;
        at += (int64_t)k;
        pairs -= k;
    }
}
float gsm_air_dbm(const gsm_air_cell_t *cells, int n, uint32_t khz, float floor_dbm)
{
    for (int c = 0; c < n; c++) {
        if (cells[c].khz == khz && cells[c].dbm > floor_dbm) {
            floor_dbm = cells[c].dbm;
        }
    }
    return floor_dbm;
}
