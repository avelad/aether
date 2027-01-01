/*
 * The walkie talkie's DCS codes, sent and received.
 *
 * The words come from sdrtrunk's table (DCSCode.java, the N codes), their
 * order from the code list of 121-code PMR446 radios (Wikipedia, PMR446), and
 * the polarity, a 1 is the upper deviation, from SDRangel's NFM demodulator.
 * Every signal here is made from that table, never from walkie_dcs_word().
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sx1262_fm_dsp.h"
#include "walkie_engine.h"

static int fails;
#define CHECK(c, ...)                                   \
    do {                                                \
        if (!(c)) {                                     \
            printf("FAIL %s:%d: ", __FILE__, __LINE__); \
            printf(__VA_ARGS__);                        \
            printf("\n");                               \
            fails++;                                    \
        }                                               \
    } while (0)

static const struct {
    int octal;
    uint32_t word;
} REF[83] = {
    {0023, 0x640E37}, {0025, 0x540F6B}, {0026, 0x340DD3}, {0031, 0x4C0FC5}, {0032, 0x2C0D7D},
    {0043, 0x620B6D}, {0047, 0x720DF8}, {0051, 0x4A0A9F}, {0054, 0x1A097B}, {0065, 0x560C5D},
    {0071, 0x4E0CF3}, {0072, 0x2E0E4B}, {0073, 0x6E0B3A}, {0074, 0x1E0F17}, {0114, 0x190BD6},
    {0115, 0x590EA7}, {0116, 0x390C1F}, {0125, 0x550EF0}, {0131, 0x4D0E5E}, {0132, 0x2D0CE6},
    {0134, 0x1D0DBA}, {0143, 0x630AF6}, {0152, 0x2B09BC}, {0155, 0x5B0D91}, {0156, 0x3B0F29},
    {0162, 0x2709EB}, {0165, 0x570DC6}, {0172, 0x2F0FD0}, {0174, 0x1F0E8C}, {0205, 0x508CBB},
    {0223, 0x648B8B}, {0226, 0x34886F}, {0243, 0x628ED1}, {0244, 0x128AFC}, {0245, 0x528F8D},
    {0251, 0x4A8F23}, {0261, 0x468F74}, {0263, 0x6688BD}, {0265, 0x5689E1}, {0271, 0x4E894F},
    {0306, 0x318F98}, {0311, 0x498D8E}, {0315, 0x598B1B}, {0331, 0x4D8BE2}, {0343, 0x638F4A},
    {0346, 0x338CAE}, {0351, 0x4B8EB8}, {0364, 0x178D0B}, {0365, 0x57887A}, {0371, 0x4F88D4},
    {0411, 0x484B77}, {0412, 0x2849CF}, {0413, 0x684CBE}, {0423, 0x644CE9}, {0431, 0x4C4D1B},
    {0432, 0x2C4FA3}, {0445, 0x5248EF}, {0464, 0x164BF2}, {0465, 0x564E83}, {0466, 0x364C3B},
    {0503, 0x614B1E}, {0506, 0x3148FA}, {0516, 0x394EC1}, {0532, 0x2D4E38}, {0546, 0x334BCC},
    {0565, 0x574F18}, {0606, 0x30CCDD}, {0612, 0x28CC73}, {0624, 0x14CD78}, {0627, 0x74CFC0},
    {0631, 0x4CC8A7}, {0632, 0x2CCA1F}, {0654, 0x1ACE19}, {0662, 0x26CF12}, {0664, 0x16CE4E},
    {0703, 0x61CEA2}, {0712, 0x29CDE8}, {0723, 0x65C8CE}, {0731, 0x4DC93C}, {0732, 0x2DCB84},
    {0734, 0x1DCAD8}, {0743, 0x63CD94}, {0754, 0x1BCF82},
};

static double gauss(void)
{
    double s = 0;
    for (int i = 0; i < 12; i++) {
        s += rand() / (RAND_MAX + 1.0);
    }
    return s - 6;
}

typedef struct {
    bool sx1262;        /* through the SX1262's slope detector */
    double dev, voice, noise, baud, tone, tone_dev;
    bool inverted;
} air_t;

/* Hears REF[code] (-1: none) for `secs`. Returns the code at the end; `lock`
 * is when the right one was first reported, `other` how many readings gave
 * any other; with no code sent, any DCS one. */
static int hear(const air_t *a, int code, double secs, double *lock, int *other)
{
    walkie_rx_t *rx = malloc(sizeof *rx);
    walkie_rx_init(rx);
    sx_fm_rx_t sx;
    sx_fm_rx_init(&sx);
    const double fs = a->sx1262 ? SX_FM_RX_RATE : 15625;
    const double lp = 1 - exp(-2 * M_PI * 300 / fs);
    const double t0 = rand() / (RAND_MAX + 1.0);
    double l1 = 0, l2 = 0;
    size_t in = 0;
    *lock = -1;
    *other = 0;
    for (long i = 0; i < (long)(secs * fs); i++) {
        const double t = t0 + (double)i / fs;
        double x = 0;
        if (code >= 0) {
            const int bit = 22 - (int)fmod(t * a->baud, 23);
            x = (REF[code].word >> bit & 1) != a->inverted ? a->dev : -a->dev;
        }
        l1 += lp * (x - l1);
        l2 += lp * (l1 - l2);
        /* A 120 Hz voice from 360 Hz up, three syllables a second. */
        double v = 0;
        for (int h = 3; h < 16; h++) {
            v += sin(2 * M_PI * 120 * h * t + h * h);
        }
        v *= a->voice / 4 * (0.5 + 0.5 * sin(2 * M_PI * 3 * t));
        /* The carrier 400 Hz off. */
        const double hz = 400 + l2 + v + a->noise * gauss() + a->tone_dev * sin(2 * M_PI * a->tone * t);
        int16_t d[2], out[8];
        size_t n = 1;
        if (a->sx1262) {
            n = sx_fm_rx(&sx, (float)(round((-80 + hz / 137.0) * 2) / 2), d);
        } else {
            d[0] = (int16_t)lrint(hz * 65536 / 31250);
        }
        walkie_rx_process_fm(rx, d, n, out, 8);
        in += n;
        const int heard = walkie_rx_code_heard(rx);
        if (code >= 0 ? heard && heard != 39 + code : heard > 38) {
            ++*other;
        } else if (heard && *lock < 0) {
            *lock = (double)in / 15625;
        }
    }
    const int heard = walkie_rx_code_heard(rx);
    free(rx);
    return heard;
}

static void test_words(void)
{
    for (int i = 0; i < 83; i++) {
        CHECK(walkie_dcs_octal(i) == REF[i].octal, "code %d is %03o", 39 + i, walkie_dcs_octal(i));
        CHECK(walkie_code_dcs(39 + i) == REF[i].octal, "number %d", 39 + i);
        CHECK(walkie_dcs_word(REF[i].octal) == REF[i].word, "%03o is %06x", REF[i].octal,
            walkie_dcs_word(REF[i].octal));
    }
    CHECK(!walkie_code_dcs(0) && !walkie_code_dcs(38) && !walkie_code_dcs(122), "DCS range");
    CHECK(WALKIE_CODES == 121, "121 codes");
}

static void every_code(const char *name, const air_t *a)
{
    int found = 0, wrong = 0;
    double sum = 0, worst = 0;
    for (int c = 0; c < 83; c++) {
        double lock;
        int other;
        found += hear(a, c, 1.5, &lock, &other) == 39 + c;
        wrong += other;
        sum += lock;
        worst = fmax(worst, lock);
    }
    printf("%-24s %d of 83, heard in %.2f s, %.2f at worst, %d other readings\n", name, found, sum / 83, worst,
        wrong);
    CHECK(found == 83, "%s: %d codes", name, found);
    CHECK(wrong == 0, "%s: another code was reported", name);
    CHECK(worst < 0.8, "%s: %.2f s to lock", name, worst);
}

static void test_receive(void)
{
    every_code("LR2021", &(air_t){.dev = 400, .voice = 1000, .noise = 300, .baud = 134.4});
    every_code("LR2021, noisy", &(air_t){.dev = 300, .voice = 1000, .noise = 1000, .baud = 134.4});
    every_code("LR2021, 0.5 % slow", &(air_t){.dev = 400, .voice = 1000, .noise = 300, .baud = 133.7});
    every_code("SX1262", &(air_t){.sx1262 = true, .dev = 400, .voice = 1000, .noise = 600, .baud = 134.4});
    every_code("SX1262, noisy", &(air_t){.sx1262 = true, .dev = 300, .voice = 1000, .noise = 1200, .baud = 134.4});
}

static void test_nothing(void)
{
    double lock;
    int other;
    for (int sx = 0; sx < 2; sx++) {
        const air_t a = {.sx1262 = sx, .voice = 1000, .noise = 1200, .baud = 134.4};
        hear(&a, -1, 120, &lock, &other);
        CHECK(other == 0, "voice alone read as a DCS code (%d)", other);
        /* A tone is that tone, never a DCS code. */
        for (int n = 1; n <= 38; n++) {
            const air_t t = {.sx1262 = sx, .voice = 1000, .noise = 300, .tone = walkie_ctcss_dhz(n) / 10.0,
                .tone_dev = 300};
            const int heard = hear(&t, -1, 3, &lock, &other);
            CHECK(heard == n && other == 0, "tone %d heard as %d, %d DCS readings", n, heard, other);
        }
        /* The turn-off tone is no code. */
        const air_t off = {.sx1262 = sx, .tone = 134.4, .tone_dev = 300};
        const int heard = hear(&off, -1, 2, &lock, &other);
        CHECK(heard < 39 && other == 0, "turn-off tone heard as %d", heard);
    }
}

/* The wrong polarity is another code's word: 023 upside down is 047. */
static void test_polarity(void)
{
    double lock;
    int other;
    const air_t a = {.dev = 400, .baud = 134.4, .inverted = true};
    CHECK(hear(&a, 0, 2, &lock, &other) == 45, "023 inverted is 047");
    CHECK(hear(&a, 6, 2, &lock, &other) == 39, "047 inverted is 023");
}

/* What we send, back to a level a bit: a low-pass on the +-1 stream. */
static void test_transmit(void)
{
    static uint8_t bits[100000 / 8];
    static double y[100000];
    double top = 0;
    for (int c = 0; c < 83; c++) {
        walkie_tx_t *tx = malloc(sizeof *tx);
        walkie_tx_init(tx, 39 + c);
        walkie_tx_pull(tx, bits, sizeof bits);
        double s[3] = {0};
        for (size_t i = 0; i < 100000; i++) {
            const double x = bits[i / 8] >> (7 - i % 8) & 1 ? 1 : -1;
            s[0] += 0.02 * (x - s[0]);
            s[1] += 0.02 * (s[0] - s[1]);
            s[2] += 0.02 * (s[1] - s[2]);
            y[i] = s[2];
            top = fmax(top, fabs(y[i]));
        }
        /* The first word starts with its first bit; read two, in their
         * middles, 2 ms late for the filters. */
        uint32_t got[2] = {0};
        for (int b = 0; b < 46; b++) {
            const size_t at = (size_t)((b + 0.5) / 134.4 * 100000) + 200;
            got[b / 23] = got[b / 23] << 1 | (y[at] > 0);
        }
        CHECK(got[0] == REF[c].word && got[1] == REF[c].word, "%03o sent as %06x %06x", REF[c].octal, got[0], got[1]);

        /* The end: 180 ms of 134.4 Hz, and only once. */
        if (c == 0) {
            CHECK(!walkie_tx_finish(tx), "the tail is still to come");
            int ms = 0;
            for (; ms < 1000 && !walkie_tx_finish(tx); ms++) {
                walkie_tx_pull(tx, bits, 13);       /* 1.04 ms */
            }
            printf("turn-off tone: %.0f ms\n", ms * 1.04);
            CHECK(fabs(ms * 1.04 - 180) < 5, "tail of %d ms", ms);
        }
        free(tx);
    }
    printf("DCS deviation: %.0f Hz at most\n", top * 2500);
    CHECK(top > 0.18 && top < 0.23, "level %.3f", top);

    walkie_tx_t *tx = malloc(sizeof *tx);
    walkie_tx_init(tx, 1);
    CHECK(walkie_tx_finish(tx), "CTCSS has no tail");
    walkie_tx_init(tx, 0);
    CHECK(walkie_tx_finish(tx), "nor has no code");
    free(tx);
}

int main(void)
{
    test_words();
    test_receive();
    test_nothing();
    test_polarity();
    test_transmit();
    if (fails) {
        printf("walkie_dcs: %d FAILED\n", fails);
        return 1;
    }
    printf("walkie_dcs: ok\n");
    return 0;
}
