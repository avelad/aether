/*
 * The Cell Scanner's 2G side: the codes against libosmocore's published
 * vectors, the frequency lists against an encoder written from TS 44.018
 * annex J, and the receiver on invented beacons (sim/gsm_air.c), which the
 * vectors check first. Network 001-01 does not exist.
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

#include "gsm_air.h"

/* The reader and the session, with their insides. */
#include "cl_gsm.c"
#include "cl_g_air.c"

static uint32_t s_seed = 7;
static int any(int n)
{
    s_seed = s_seed * 1664525u + 1013904223u;
    return (int)((uint64_t)s_seed * (uint32_t)n >> 32);
}

/* ---- libosmocore tests/coding/coding_test.ok ---- */

static void test_vectors(void)
{
    static const uint8_t MSG[3][23] = {
        {0x03, 0x03, 0x01},
        {0xa3, 0xaf, 0x5f, 0xc6, 0x36, 0x43, 0x44, 0xab, 0xd9, 0x6d, 0x7d, 0x62, 0x24, 0xc9, 0xd2, 0x92, 0xfa,
            0x27, 0x5d, 0x71, 0x7a, 0x59, 0xa8},
        {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23}};
    static const char *const BITS[3][4] = {
        {"10000001000010000000010000000000000000000010100001000000101000010000001000000100000010100001010"
            "0000000000001000000",
            "00000001001000000001000000001000000100001010000100000000000000010000001000010100000000000000000"
            "0001000000000001000",
            "00000000001000000001000010000000000000101000010100001010000100000010100000000100101000000000000"
            "0100000010100001000",
            "01010000001000000000000010000001000000000000000000001000000001001000000001000000100000000100000"
            "0000001000000000000"},
        {"10010111100101001100100000111011110010011001100001000101000101000000111100011011000101001101001"
            "1101101010100000000",
            "10101001010110101100010000100101110110111010000110001010100000000110101111100001100001011001111"
            "0101111111101010010",
            "00100111010001100111111110001101011110101011010010000001011011100010001000010100001100110010100"
            "1000000011111111000",
            "10010011011011100100100110100001111000111100010111110101100010111101010100101100010001000001100"
            "0011010010100001011"},
        {"11101110000111100001001011100100010100111100000101001110111011111001010010111010010011000101011"
            "0111110101111000100",
            "00111011101100010001001111000001101011100110111110010100101100010100010001000110111110100101010"
            "0111011101100010110",
            "00000000111111011001110000111111101011011101110010010110101010101001011101110111000001010100001"
            "1111101110010011100",
            "11010010010100000000010111011000011100101111101010110111011011001011111010101001111101101001011"
            "0000100000011111101"},
    };
    for (int v = 0; v < 3; v++) {
        uint8_t e[4][114];
        float soft[4][114];
        uint8_t back[23];
        gsm_air_block_bits(MSG[v], e);
        for (int b = 0; b < 4; b++) {
            for (int i = 0; i < 114; i++) {
                assert(e[b][i] == BITS[v][b][i] - '0');
                soft[b][i] = BITS[v][b][i] == '1' ? -1 : 1;
            }
        }
        assert(block_bits(soft, back) && !memcmp(back, MSG[v], 23));
        for (int k = 0; k < 23; k++) { /* one bit in twenty wrong */
            soft[k % 4][(k * 11 + 5) % 114] *= -1;
        }
        assert(block_bits(soft, back) && !memcmp(back, MSG[v], 23));
        for (int i = 0; i < 114; i++) { /* a whole burst of nonsense: no message, not a wrong one */
            soft[0][i] = soft[1][i] = any(2) ? 1 : -1;
        }
        assert(!block_bits(soft, back));
    }
    /* The synchronisation channel: octets as the vectors give them. */
    static const uint8_t SB[3][4] = {{3, 3, 1, 0}, {0xa3, 0xaf, 0x5f, 0}, {1, 2, 3, 0}};
    static const char *const SCH[3] = {
        "111001110011000011100111001100001101001111000000000011010000011010110111111100",
        "111001110000011101010110011101000101011010011101111111111010011001001110001111",
        "110100111100000000110100111100001110011100110000000011101010001101011100110000",
    };
    int read = 0;
    for (int v = 0; v < 3; v++) {
        const int t1 = (SB[v][0] & 3) << 9 | SB[v][1] << 1 | SB[v][2] >> 7;
        const int t2 = SB[v][2] >> 2 & 31;
        const int t3 = 10 * ((SB[v][2] & 3) << 1 | (SB[v][3] & 1)) + 1;
        float soft[78];
        cl_sch_t s = {0};
        for (int i = 0; i < 78; i++) {
            soft[i] = SCH[v][i] == '1' ? -1 : 1;
        }
        const bool real = t2 < 26 && t3 < 42;
        assert(sch_bits(soft, &s) == real);
        if (real) {
            read++;
            assert(s.bsic == SB[v][0] >> 2 && s.fn / 1326 == t1 && s.fn % 26 == t2 && s.fn % 51 == t3);
            uint8_t e[78];
            gsm_air_sch_bits(s.bsic, s.fn, e);
            for (int i = 0; i < 78; i++) {
                assert(e[i] == SCH[v][i] - '0');
            }
        }
    }
    assert(read);
}

/* ---- frequency lists ---- */

static int up(const void *a, const void *b)
{
    return *(const int *)a - *(const int *)b;
}
/* How many of nodes 1..n are under `node`. */
static int under(int node, int n)
{
    int size = 1;
    while (2 * size <= node) {
        size *= 2;
    }
    return node > n ? 0 : 1 + under(node + size, n) + under(node + 2 * size, n);
}
/* Annex J: a member is the root when the half range below it holds as many as
 * the tree has on that side. */
static void encode(const int *f, int count, int width, int node, int n, int *w)
{
    const int range = (1 << width) - 1;
    const int half = 1 << (width - 1);
    int size = 1;
    if (!count) {
        return;
    }
    while (2 * size <= node) {
        size *= 2;
    }
    const int want = under(node + size, n);
    for (int r = 0; r < count; r++) {
        int left[128];
        int right[128];
        int nl = 0;
        int nr = 0;
        for (int i = 0; i < count; i++) {
            const int d = (f[i] - f[r] + range) % range;
            if (i != r && d < half) {
                right[nr++] = d;
            } else if (i != r) {
                left[nl++] = d - range + half;
            }
        }
        if (nl == want) {
            w[node] = f[r];
            encode(left, nl, width - 1, node + size, n, w);
            encode(right, nr, width - 1, node + 2 * size, n, w);
            return;
        }
    }
    assert(!"no root");
}
static void put(uint8_t *b, int *at, int v, int n)
{
    while (n--) {
        assert(*at < 128);
        b[*at / 8] |= (uint8_t)((v >> n & 1) << (7 - *at % 8));
        ++*at;
    }
}
static void same(const uint8_t *list, const int *want, int n)
{
    uint16_t got[128];
    assert(cl_gsm_channels(list, got, 128) == n);
    for (int i = 0; i < n; i++) {
        assert(got[i] == want[i]);
    }
}
static void test_lists(void)
{
    static const int MOST[4] = {16, 17, 21, 28}; /* 1024: without 0 */
    for (int round = 0; round < 4000; round++) {
        const int kind = round % 4;
        const int width = 10 - kind;
        const int n = 1 + any(MOST[kind]);
        const int origin = kind ? any(1024) : 0;
        const bool zero = !kind && any(2);
        int f[64];
        int w[64] = {0};
        int out[64];
        int count = 0;
        while (count < n) {
            const int v = 1 + any((1 << width) - 1);
            bool twice = false;
            for (int i = 0; i < count; i++) {
                twice |= f[i] == v;
            }
            if (!twice) {
                f[count++] = v;
            }
        }
        encode(f, n, width, 1, n, w);
        uint8_t b[16] = {0};
        int at = 0;
        if (!kind) {
            put(b, &at, 0x20 | zero, 6);
        } else {
            put(b, &at, 0x44 + kind - 1, 7);
            put(b, &at, origin, 10);
        }
        for (int i = 1, bits = width, end = 2; i <= n; i++) {
            if (i == end) {
                bits--;
                end *= 2;
            }
            put(b, &at, w[i], bits);
        }
        for (int i = 0; i < n; i++) {
            out[i] = (origin + f[i]) & 1023;
        }
        int total = n;
        if (kind || zero) {
            out[total++] = origin;
        }
        qsort(out, (size_t)total, sizeof *out, up);
        same(b, out, total);
        b[0] |= 0x30; /* the bits other messages use there say nothing here */
        same(b, out, total);
    }
    uint8_t b[16];
    const int few[] = {1, 8, 9, 62, 124};
    gsm_air_bitmap(b, few, 5);
    same(b, few, 5);
    const int over[] = {1000, 1023, 0, 87};
    const int sorted[] = {0, 87, 1000, 1023};
    gsm_air_variable(b, over, 4);
    same(b, sorted, 4);
    memset(b, 0, sizeof b);
    same(b, few, 0);
    for (int i = 0; i < 20000; i++) { /* whatever comes */
        uint16_t got[128];
        for (int k = 0; k < 16; k++) {
            b[k] = (uint8_t)any(256);
        }
        const int k = cl_gsm_channels(b, got, 40);
        assert(k >= 0 && k <= 40);
        for (int j = 0; j < k; j++) {
            assert(got[j] < 1024 && (!j || got[j] > got[j - 1]));
        }
    }
}

static void test_channels(void)
{
    /* TS 45.005 2: 900 MHz's ends, 1800's and 850's. */
    assert(cl_arfcn_khz(0) == 935000 && cl_arfcn_khz(124) == 959800);
    assert(cl_arfcn_khz(975) == 925200 && cl_arfcn_khz(1023) == 934800);
    assert(cl_arfcn_khz(512) == 1805200 && cl_arfcn_khz(885) == 1879800);
    assert(cl_arfcn_khz(128) == 869200 && cl_arfcn_khz(251) == 893800);
    assert(!cl_arfcn_khz(125) && !cl_arfcn_khz(974) && !cl_arfcn_khz(-1) && !cl_arfcn_khz(1024));
    for (uint32_t khz = 925200; khz <= 959800; khz += 200) {
        assert(cl_arfcn_khz(cl_arfcn_900(khz)) == khz);
    }
    assert(cl_arfcn_900(925000) < 0 && cl_arfcn_900(960000) < 0 && cl_arfcn_900(935100) < 0);
}

/* ---- the receiver, on a fake radio ---- */

static gsm_air_cell_t s_cell[4];
static int s_cells;
static float s_noise = 6;
static int64_t s_us;       /* the P4's clock */
static int64_t s_done;     /* the stream's samples handed over or lost */
static int64_t s_origin;   /* when the stream started, samples */
static uint32_t s_freq, s_tick0;
static bool s_open, s_told;
static int s_deaf, s_restart_in = -1;
struct os_rf_session {
    int unused;
};
static struct os_rf_session s_fake;

int64_t esp_timer_get_time(void)
{
    return s_us;
}
int os_rf_count(void)
{
    return 1;
}
bool os_rf_info(int i, os_rf_info_t *f)
{
    f->chip = OS_RF_CHIP_LR2021;
    f->modes = OS_RF_IQ;
    f->iq_rate_count = 1;
    f->iq_rate_hz[0] = GSM_AIR_RATE;
    f->iq_samples_max = 65536;
    return i == 0;
}
static void start(void)
{
    s_origin = s_us / 4;
    s_done = 0;
    s_told = false;
    s_tick0 = (uint32_t)any(1 << 30) * 4;
}
os_rf_err_t os_rf_open(int i, const os_rf_cfg_t *c, os_rf_session_t **out)
{
    assert(i == 0 && !s_open && c->iq_samples == BURST && c->iq_period_ticks == 4 * BURST);
    s_open = true;
    s_freq = c->freq_hz;
    start();
    *out = &s_fake;
    return OS_RF_OK;
}
void os_rf_close(os_rf_session_t *s)
{
    assert(!s || s_open);
    s_open = s ? false : s_open;
}
os_rf_err_t os_rf_tune(os_rf_session_t *s, uint32_t hz)
{
    assert(s && s_open);
    s_freq = hz;
    start();
    return OS_RF_OK;
}
bool os_rf_read(os_rf_session_t *s, os_rf_rec_t *r, void *buf, size_t size, uint32_t ms)
{
    assert(s == &s_fake && s_open && size >= 4 * BURST);
    r->freq_hz = s_freq;
    r->rssi_x2 = INT16_MIN;
    if (s_deaf) {
        s_deaf--;
        r->type = OS_RF_REC_STOPPED;
        return true;
    }
    if (!s_told) {
        s_told = true;
        r->type = OS_RF_REC_STARTED;
        return true;
    }
    if (s_restart_in == 0) {
        s_restart_in = -1;
        start();
        return os_rf_read(s, r, buf, size, ms);
    }
    /* What nobody read in time is gone. */
    while ((s_origin + s_done + (int64_t)(HOLD + 1) * BURST) * 4 < s_us) {
        s_done += BURST;
    }
    const int64_t ready = (s_origin + s_done + BURST) * 4;
    if (ready > s_us + ms * 1000LL) {
        s_us += ms * 1000LL;
        return false;
    }
    s_us = ready > s_us ? ready : s_us;
    s_restart_in -= s_restart_in > 0;
    static int8_t iq[2 * BURST];
    gsm_air_read(s_cell, s_cells, s_freq / 1000, s_origin + s_done, s_noise, &s_seed, iq, BURST);
    for (int i = 0; i < 2 * BURST; i++) {
        ((int16_t *)buf)[i] = (int16_t)(4 * iq[i] + 12); /* a DC, as the chip's */
    }
    r->type = OS_RF_REC_IQ;
    r->bytes = 4 * BURST;
    r->iq_t = s_tick0 + (uint32_t)(4 * s_done);
    r->rssi_x2 = (int16_t)(2 * gsm_air_dbm(s_cell, s_cells, s_freq / 1000, -108));
    s_done += BURST;
    return true;
}
static bool never(void)
{
    return false;
}

static gsm_air_cell_t cell(uint32_t khz, int bsic, float amplitude)
{
    gsm_air_cell_t c = {.khz = khz, .bsic = bsic, .amplitude = amplitude, .dbm = -70, .fn = any(CL_G_HYPER)};
    static const int OWN[] = {7, 40, 107};
    static const int NEAR[] = {2, 45, 48, 100, 124};
    static const int TER[] = {984, 1001, 3};
    uint8_t list[16];
    c.ahead = any(4615) * 1e-6;
    gsm_air_bitmap(list, OWN, 3);
    gsm_air_si1(c.si[0], list);
    gsm_air_bitmap(list, NEAR, 5);
    gsm_air_si2(c.si[1], list);
    gsm_air_si3(c.si[2], 1, 1, 0x1234, 1000 + bsic, bsic == 9);
    gsm_air_si4(c.si[3], 1, 1, 0x1234);
    gsm_air_variable(list, TER, 3);
    gsm_air_si2ter(c.si[4], list);
    memcpy(c.si[5], c.si[4], 23);
    memcpy(c.si[6], c.si[2], 23);
    memcpy(c.si[7], c.si[3], 23);
    return c;
}
static int s_messages;
static void message(void)
{
    s_messages++;
}
static void said(const cl_gsm_info_t *o, int bsic)
{
    static const uint16_t OWN[] = {7, 40, 107};
    static const uint16_t NEAR[] = {2, 3, 45, 48, 100, 124, 984, 1001};
    assert(o->mcc == 1 && o->mnc == 1 && o->mnc_digits == 2 && o->lac == 0x1234 && o->ci == 1000 + bsic);
    assert(o->barred == (bsic == 9));
    assert(o->own_count == 3 && !memcmp(o->own, OWN, sizeof OWN));
    assert(o->near_count == 8 && !memcmp(o->near, NEAR, sizeof NEAR));
}

static void one(gsm_air_cell_t c, float noise, bool must)
{
    cl_beacon_t b[CL_G_BEACONS];
    float dbm;
    cl_gsm_info_t o = {0};
    s_cell[0] = c;
    s_cells = 1;
    s_noise = noise;
    assert(cl_g_tune(c.khz) == CL_G_OK);
    const int n = cl_g_look(b, &dbm);
    printf("  noise %2.0f echo %.1f %+.0f ppm: %d found", noise, c.echo, c.ppm, n);
    if (!n && !must) {
        printf("\n");
        return;
    }
    assert(n == 1 && b[0].bsic == c.bsic && fabsf(dbm + 70) < 1);
    assert(fabs(b[0].off - c.ppm * 1e-6 * c.khz * 1e3) < 400);
    /* The frame said is the one sent then. */
    const double t = ((double)s_origin + (double)b[0].at / FINE) / CL_G_RATE * (1 + c.ppm * 1e-6) + c.ahead;
    const double frame = t / (0.12 / 26);
    assert(fabs(frame - floor(frame + 0.5)) < 0.004);
    assert(b[0].fn == (c.fn + (int64_t)floor(frame + 0.5)) % CL_G_HYPER);
    const bool all = cl_g_read(&b[0], true, &o, &(unsigned){0}, message);
    printf(", read %d (seen %02x)\n", all, o.seen);
    if (must) {
        assert(all);
        said(&o, c.bsic);
        int held = 0;
        for (int i = 0; i < 40; i++) {
            s_us += 1000000;
            held += cl_g_follow(&b[0], &dbm);
        }
        assert(held >= 38);
    }
}
static void test_air(void)
{
    cl_g_init(never);
    gsm_air_cell_t c = cell(956400, 0x2b, 60);
    one(c, 6, true);
    c = cell(935000, 9, 60);
    c.ppm = 2;
    c.echo = 0.7f;
    one(c, 10, true);
    c = cell(925200, 0, 60);
    c.ppm = -3;
    one(c, 20, true);
    c.echo = 0.5f;
    one(c, 45, false);
    c.fn = CL_G_HYPER - 60; /* the numbers start over while it is read */
    c.ppm = 8;
    one(c, 6, true);
}
/* Two on one channel, a radio that does not start at first, one that starts
 * over halfway, and nobody. */
static void test_trouble(void)
{
    cl_beacon_t b[CL_G_BEACONS];
    cl_gsm_info_t o = {0};
    float dbm;
    cl_g_close();
    s_deaf = 2;
    s_noise = 3;
    s_cells = 2;
    s_cell[0] = cell(949400, 24, 60);
    s_cell[1] = cell(949400, 45, 52);
    s_cell[1].ahead = s_cell[0].ahead + 0.0021;
    assert(cl_g_tune(949400) == CL_G_OK);
    int n = cl_g_look(b, &dbm);
    printf("  two on a channel: %d found\n", n);
    /* As strong as each other, one or both come through; each only once. */
    assert(n >= 1 && n <= 2 && (n == 1 || b[0].bsic != b[1].bsic));
    for (int i = 0; i < n; i++) {
        assert(b[i].bsic == 24 || b[i].bsic == 45);
    }
    s_restart_in = 20;
    assert(!cl_g_read(&b[0], true, &o, &(unsigned){0}, message));
    assert(cl_g_look(b, &dbm) >= 1);

    s_cells = 0;
    assert(cl_g_tune(936000) == CL_G_OK && cl_g_look(b, &dbm) == 0 && dbm < -100);
    s_deaf = 99;
    cl_g_close();
    assert(cl_g_tune(936200) == CL_G_FAILED);
    s_deaf = 0;
    assert(!s_open);
}

int main(void)
{
    test_vectors();
    test_lists();
    test_channels();
    test_air();
    test_trouble();
    cl_g_close();
    puts("cells 2g: ok");
    return 0;
}
