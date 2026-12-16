/* Host test for apps/cheatsheets/src/cs_logic.c.
 *
 * Expectations are worked from the standards, never from the code's own
 * output: the colour tables of IEC 60062:2016, the E24/E96 series of
 * IEC 60063 (E96 against its defining formula), the channel numbering of
 * IEEE 802.11 and the PMR446 plan of ECC Decision (15)05. */
#include "cs_logic.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static int failures;

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);               \
            failures++;                                                          \
        }                                                                        \
    } while (0)

#define CHECK_STR(got, want)                                                     \
    do {                                                                         \
        if (strcmp((got), (want)) != 0) {                                        \
            printf("FAIL %s:%d  got \"%s\" want \"%s\"\n", __FILE__, __LINE__, (got), (want)); \
            failures++;                                                          \
        }                                                                        \
    } while (0)

static void decode_case(const int8_t *b, int n, uint32_t mant, int exp, int tol, int ppm)
{
    cs_res_t r;
    CHECK(cs_res_decode(b, n, &r));
    CHECK(r.mant == mant && r.exp == exp && r.tol == tol && r.ppm == ppm);
}

static void test_decode(void)
{
    /* 4.7 k, 5 %: yellow violet red gold */
    decode_case((int8_t[]){CS_YELLOW, CS_VIOLET, CS_RED, CS_GOLD}, 4, 47, 2, 500, 0);
    /* 100 R, 5 %: brown black brown gold */
    decode_case((int8_t[]){CS_BROWN, CS_BLACK, CS_BROWN, CS_GOLD}, 4, 1, 2, 500, 0);
    /* 0.47 R, 10 %: yellow violet silver silver */
    decode_case((int8_t[]){CS_YELLOW, CS_VIOLET, CS_SILVER, CS_SILVER}, 4, 47, -2, 1000, 0);
    /* 1 M, 5 %: brown black green gold */
    decode_case((int8_t[]){CS_BROWN, CS_BLACK, CS_GREEN, CS_GOLD}, 4, 1, 6, 500, 0);
    /* 10 k, 1 %: brown black black red brown */
    decode_case((int8_t[]){CS_BROWN, CS_BLACK, CS_BLACK, CS_RED, CS_BROWN}, 5, 1, 4, 100, 0);
    /* 4.99 k, 1 %: yellow white white brown brown */
    decode_case((int8_t[]){CS_YELLOW, CS_WHITE, CS_WHITE, CS_BROWN, CS_BROWN}, 5, 499, 1, 100, 0);
    /* 249 R, 0.1 %, 50 ppm/K: red yellow white black violet red */
    decode_case((int8_t[]){CS_RED, CS_YELLOW, CS_WHITE, CS_BLACK, CS_VIOLET, CS_RED}, 6, 249, 0, 10, 50);
    /* 1 R with a 0.05 % orange tolerance and a 1 ppm/K grey coefficient */
    decode_case((int8_t[]){CS_BROWN, CS_BLACK, CS_BLACK, CS_SILVER, CS_ORANGE, CS_GREY}, 6, 1, 0, 5, 1);

    cs_res_t r;
    /* the first digit is never black; gold is not a digit; white is not a tolerance */
    CHECK(!cs_res_decode((int8_t[]){CS_BLACK, CS_BROWN, CS_BROWN, CS_GOLD}, 4, &r));
    CHECK(!cs_res_decode((int8_t[]){CS_BROWN, CS_GOLD, CS_BROWN, CS_GOLD}, 4, &r));
    CHECK(!cs_res_decode((int8_t[]){CS_BROWN, CS_BLACK, CS_BROWN, CS_WHITE}, 4, &r));
    CHECK(!cs_res_decode((int8_t[]){CS_BROWN, CS_BLACK, CS_BROWN, CS_GOLD}, 3, &r));
}

static void test_tables(void)
{
    /* IEC 60062:2016 tolerance and temperature coefficient columns */
    const int tol[] = {-1, 100, 200, 5, 2, 50, 25, 10, 1, -1, 500, 1000};
    const int ppm[] = {250, 100, 50, 15, 25, 20, 10, 5, 1, -1, -1, -1};
    for (int c = 0; c < CS_COLOURS; c++) {
        CHECK(cs_res_tol_of(c) == tol[c]);
        CHECK(cs_res_ppm_of(c) == ppm[c]);
        if (tol[c] >= 0) CHECK(cs_res_tol_colour(tol[c]) == c);
    }
    CHECK(cs_res_tol_colour(7) == -1);
    CHECK(cs_res_role(4, 2) == CS_ROLE_MULT && cs_res_role(4, 3) == CS_ROLE_TOL);
    CHECK(cs_res_role(5, 2) == CS_ROLE_DIGIT && cs_res_role(5, 3) == CS_ROLE_MULT);
    CHECK(cs_res_role(6, 5) == CS_ROLE_TCR);
}

static void encode_case(uint32_t mant, int exp, int n, cs_enc_t want, const int8_t *bands, int count)
{
    int8_t b[CS_BANDS_MAX];
    memset(b, -1, sizeof b);
    CHECK(cs_res_encode(mant, exp, n, b) == want);
    if (bands) CHECK(memcmp(b, bands, (size_t)count) == 0);
}

static void test_encode(void)
{
    encode_case(47, 2, 4, CS_ENC_OK, (int8_t[]){CS_YELLOW, CS_VIOLET, CS_RED}, 3);       /* 4.7 k */
    encode_case(1, 2, 4, CS_ENC_OK, (int8_t[]){CS_BROWN, CS_BLACK, CS_BROWN}, 3);        /* 100 R */
    encode_case(47, -2, 4, CS_ENC_OK, (int8_t[]){CS_YELLOW, CS_VIOLET, CS_SILVER}, 3);   /* 0.47 R */
    encode_case(1, 0, 4, CS_ENC_OK, (int8_t[]){CS_BROWN, CS_BLACK, CS_GOLD}, 3);         /* 1 R */
    encode_case(1, -1, 4, CS_ENC_OK, (int8_t[]){CS_BROWN, CS_BLACK, CS_SILVER}, 3);      /* 0.1 R */
    encode_case(1, 4, 5, CS_ENC_OK, (int8_t[]){CS_BROWN, CS_BLACK, CS_BLACK, CS_RED}, 4); /* 10 k */
    encode_case(499, 1, 5, CS_ENC_OK, (int8_t[]){CS_YELLOW, CS_WHITE, CS_WHITE, CS_BROWN}, 4);
    encode_case(1, 0, 5, CS_ENC_OK, (int8_t[]){CS_BROWN, CS_BLACK, CS_BLACK, CS_SILVER}, 4); /* 1 R */
    encode_case(99, 9, 4, CS_ENC_OK, (int8_t[]){CS_WHITE, CS_WHITE, CS_WHITE}, 3);       /* 99 G */

    /* more digits than the bands carry: 4.99 k on 4 bands is 5.0 k, rounded */
    encode_case(499, 1, 4, CS_ENC_ROUNDED, (int8_t[]){CS_GREEN, CS_BLACK, CS_RED}, 3);
    /* 996 rounds up through a new decade: 9.96 k on 4 bands is 10 k */
    encode_case(996, 1, 4, CS_ENC_ROUNDED, (int8_t[]){CS_BROWN, CS_BLACK, CS_ORANGE}, 3);
    /* 4.7 k with a fourth digit that is not zero: 4.701 k on 5 bands is 4.70 k */
    encode_case(4701, 0, 5, CS_ENC_ROUNDED, (int8_t[]){CS_YELLOW, CS_VIOLET, CS_BLACK, CS_BROWN}, 4);

    encode_case(1, -2, 4, CS_ENC_RANGE, NULL, 0);  /* 0.01 R */
    encode_case(1, -1, 5, CS_ENC_RANGE, NULL, 0);  /* 0.1 R needs 100 x 0.001 */
    encode_case(1, 11, 4, CS_ENC_RANGE, NULL, 0);  /* 100 G */
    encode_case(0, 0, 4, CS_ENC_RANGE, NULL, 0);
    /* rounding that crosses a range edge: 0.0996 R on 4 bands is 0.10 R, the
     * smallest value they carry; 999.6 G on 5 bands would be 1000 G, past white */
    encode_case(996, -4, 4, CS_ENC_ROUNDED, (int8_t[]){CS_BROWN, CS_BLACK, CS_SILVER}, 3);
    encode_case(9996, 8, 5, CS_ENC_RANGE, NULL, 0);
    /* 999 G is the largest 5-band value: white white white white */
    encode_case(999, 9, 5, CS_ENC_OK, (int8_t[]){CS_WHITE, CS_WHITE, CS_WHITE, CS_WHITE}, 4);
}

static void test_roundtrip_range(void)
{
    /* every 4-band colour combination decodes, and re-encoding it gives the
     * same bands back */
    for (int a = 1; a <= 9; a++)
        for (int b = 0; b <= 9; b++)
            for (int m = 0; m < CS_COLOURS; m++) {
                int8_t in[4] = {(int8_t)a, (int8_t)b, (int8_t)m, CS_GOLD};
                int8_t out[4];
                cs_res_t r;
                CHECK(cs_res_decode(in, 4, &r));
                CHECK(cs_res_encode(r.mant, r.exp, 4, out) == CS_ENC_OK);
                CHECK(memcmp(in, out, 3) == 0);
            }
}

static void test_parse(void)
{
    uint32_t m;
    int e;
    CHECK(cs_res_parse("4.7", 3, &m, &e) && m == 47 && e == 2);
    CHECK(cs_res_parse("4700", 0, &m, &e) && m == 47 && e == 2);
    CHECK(cs_res_parse("0.47", 0, &m, &e) && m == 47 && e == -2);
    CHECK(cs_res_parse("00.470", 0, &m, &e) && m == 47 && e == -2);
    CHECK(cs_res_parse(".5", 6, &m, &e) && m == 5 && e == 5);
    CHECK(cs_res_parse("1", 9, &m, &e) && m == 1 && e == 9);
    CHECK(cs_res_parse("1000000000", 0, &m, &e) && m == 1 && e == 9);
    CHECK(cs_res_parse("123456789", 0, &m, &e) && m == 123456789u && e == 0);
    CHECK(!cs_res_parse("1234567891", 0, &m, &e));
    CHECK(!cs_res_parse("", 0, &m, &e));
    CHECK(!cs_res_parse(".", 0, &m, &e));
    CHECK(!cs_res_parse("0", 0, &m, &e));
    CHECK(!cs_res_parse("0.00", 0, &m, &e));
    CHECK(!cs_res_parse("1.2.3", 0, &m, &e));
    CHECK(!cs_res_parse("4k7", 0, &m, &e));
}

static void test_series(void)
{
    /* E12 is every other value of E24 (IEC 60063) */
    const uint32_t e12[] = {10, 12, 15, 18, 22, 27, 33, 39, 47, 56, 68, 82};
    for (size_t i = 0; i < 12; i++) CHECK(cs_res_series(e12[i]) == 24);
    CHECK(cs_res_series(16) == 24 && cs_res_series(160) == 24 && cs_res_series(1) == 24);

    /* 162 and 140 are E96 only; 141 and 144 are in neither */
    CHECK(cs_res_series(162) == 96 && cs_res_series(14) == 96);
    CHECK(cs_res_series(141) == 0 && cs_res_series(144) == 0);
    CHECK(cs_res_series(1234) == 0 && cs_res_series(0) == 0);

    /* E24 is the literal list of the standard; E96 is round(10^(i/96) * 100).
     * A three-digit number is in a series exactly when one of them has it. */
    const uint32_t e24[] = {10, 11, 12, 13, 15, 16, 18, 20, 22, 24, 27, 30, 33, 36, 39, 43, 47, 51, 56, 62, 68, 75, 82, 91};
    for (uint32_t m3 = 100; m3 <= 999; m3++) {
        bool want = false;
        for (int i = 0; i < 96; i++)
            if ((uint32_t)lround(pow(10.0, i / 96.0) * 100.0) == m3) want = true;
        for (size_t i = 0; i < 24; i++)
            if (e24[i] * 10u == m3) want = true;
        CHECK((cs_res_series(m3) != 0) == want);
    }
}

static void nearest_case(uint32_t mant, int exp, int series, uint32_t want_m, int want_e)
{
    uint32_t m;
    int e;
    cs_res_nearest(mant, exp, series, &m, &e);
    if (m != want_m || e != want_e) {
        printf("FAIL nearest(%u e%d, E%d) = %u e%d, want %u e%d\n", mant, exp, series, m, e, want_m, want_e);
        failures++;
    }
}

static void test_nearest(void)
{
    nearest_case(47, 2, 24, 47, 2);     /* 4.7 k is E24 */
    nearest_case(48, 2, 24, 47, 2);     /* 4.8 k -> 4.7 k */
    nearest_case(49, 2, 24, 47, 2);     /* 4.9 k is 200 R from 4.7 k and from 5.1 k: the lower one */
    nearest_case(499, 1, 24, 51, 2);    /* 4.99 k -> 5.1 k */
    nearest_case(1, 0, 24, 1, 0);       /* 1 R */
    nearest_case(99, 0, 24, 1, 2);      /* 99 R -> 100 R, the decade above */
    nearest_case(95, 1, 24, 91, 1);     /* 950 R is 40 R from 910 R and 50 R from 1 k */
    nearest_case(96, 1, 24, 1, 3);      /* 960 R -> 1 k */
    nearest_case(10, 0, 24, 1, 1);      /* 10 R */
    nearest_case(1, 1, 96, 1, 1);       /* 10 R is E96 too */
    nearest_case(1005, 0, 96, 1, 3);    /* 1005 R -> 1 k */
    nearest_case(4, 0, 24, 39, -1);     /* 4 R -> 3.9 R */
}

static void test_format(void)
{
    char s[40], lo[40], hi[40];
    cs_fmt_scaled(47, 2, 3, s, sizeof s);  CHECK_STR(s, "4.7");
    cs_fmt_scaled(47, -2, 0, s, sizeof s); CHECK_STR(s, "0.47");
    cs_fmt_scaled(47, 2, 0, s, sizeof s);  CHECK_STR(s, "4700");
    cs_fmt_scaled(1, 9, 9, s, sizeof s);   CHECK_STR(s, "1");
    cs_fmt_scaled(5, -3, 0, s, sizeof s);  CHECK_STR(s, "0.005");
    cs_fmt_scaled(120, 0, 0, s, sizeof s); CHECK_STR(s, "120");
    cs_fmt_scaled(0, 0, 0, s, sizeof s);   CHECK_STR(s, "0");

    CHECK(cs_res_prefix(47, 2) == 1 && cs_res_prefix(1, 0) == 0 && cs_res_prefix(47, -2) == 0);
    CHECK(cs_res_prefix(1, 3) == 1 && cs_res_prefix(999, 0) == 0 && cs_res_prefix(1, 6) == 2);
    CHECK(cs_res_prefix(1, 9) == 3 && cs_res_prefix(99, 9) == 3 && cs_res_prefix(47, 1) == 0);

    /* 4.7 k ±5 % = 4465 .. 4935 */
    cs_res_range(47, 2, 500, 0, lo, hi, sizeof lo);
    CHECK_STR(lo, "4465"); CHECK_STR(hi, "4935");
    cs_res_range(47, 2, 500, 3, lo, hi, sizeof lo);
    CHECK_STR(lo, "4.465"); CHECK_STR(hi, "4.935");
    /* 100 R ±1 % = 99 .. 101; ±0.01 % = 99.99 .. 100.01 */
    cs_res_range(1, 2, 100, 0, lo, hi, sizeof lo);
    CHECK_STR(lo, "99"); CHECK_STR(hi, "101");
    cs_res_range(1, 2, 1, 0, lo, hi, sizeof lo);
    CHECK_STR(lo, "99.99"); CHECK_STR(hi, "100.01");

    cs_fmt_mhz(446006250u, s, sizeof s); CHECK_STR(s, "446.00625");
    cs_fmt_mhz(446003125u, s, sizeof s); CHECK_STR(s, "446.003125");
    cs_fmt_mhz(446100000u, s, sizeof s); CHECK_STR(s, "446.100");
    cs_fmt_mhz(446193750u, s, sizeof s); CHECK_STR(s, "446.19375");
}

static void test_pmr(void)
{
    /* ECC Decision (15)05 Annex: 446.00625 .. 446.19375 MHz in 12.5 kHz,
     * 446.003125 .. 446.196875 MHz in 6.25 kHz */
    CHECK(cs_pmr_hz(1) == 446006250u && cs_pmr_hz(8) == 446093750u);
    CHECK(cs_pmr_hz(9) == 446106250u && cs_pmr_hz(16) == 446193750u);
    CHECK(cs_pmr_hz(0) == 0 && cs_pmr_hz(17) == 0);
    CHECK(cs_dpmr_hz(1) == 446003125u && cs_dpmr_hz(19) == 446115625u);
    CHECK(cs_dpmr_hz(32) == 446196875u && cs_dpmr_hz(33) == 0);
}

static int plan(cs_band_t band, int width, bool eu, cs_wifi_ch_t *out)
{
    return cs_wifi_channels(band, width, eu, out, CS_WIFI_MAX);
}

static void test_wifi(void)
{
    cs_wifi_ch_t c[CS_WIFI_MAX];

    /* IEEE 802.11 channel numbering */
    CHECK(cs_wifi_centre(CS_B24, 1) == 2412 && cs_wifi_centre(CS_B24, 13) == 2472);
    CHECK(cs_wifi_centre(CS_B24, 14) == 2484);
    CHECK(cs_wifi_centre(CS_B5, 36) == 5180 && cs_wifi_centre(CS_B5, 149) == 5745);
    CHECK(cs_wifi_centre(CS_B5, 165) == 5825);
    CHECK(cs_wifi_centre(CS_B6, 1) == 5955 && cs_wifi_centre(CS_B6, 233) == 7115);
    /* 6 GHz channel 2 sits below channel 1, at 5935 MHz (IEEE 802.11ax) */
    CHECK(cs_wifi_centre(CS_B6, 2) == 5935);

    CHECK(!cs_wifi_width_ok(CS_B24, 80) && cs_wifi_width_ok(CS_B24, 40));
    CHECK(!cs_wifi_width_ok(CS_B5, 320) && cs_wifi_width_ok(CS_B5, 160));
    CHECK(cs_wifi_width_ok(CS_B6, 320) && !cs_wifi_width_ok(CS_B6, 10));
    CHECK(plan(CS_B5, 320, true, c) == 0 && plan(CS_B24, 160, false, c) == 0);

    /* 2.4 GHz */
    CHECK(plan(CS_B24, 20, true, c) == 13 && plan(CS_B24, 20, false, c) == 11);
    CHECK(c[0].f_lo == 2402 && c[10].f_hi == 2472);
    CHECK(plan(CS_B24, 40, true, c) == 9 && plan(CS_B24, 40, false, c) == 7);
    CHECK(c[0].ch == 3 && c[0].lo == 1 && c[0].hi == 5 && c[0].f_lo == 2402 && c[0].f_hi == 2442);

    /* 5 GHz: EU stops at 5725 MHz, US runs to channel 165 */
    CHECK(plan(CS_B5, 20, false, c) == 25 && c[24].ch == 165 && c[24].f_hi == 5835);
    CHECK(plan(CS_B5, 20, true, c) == 19 && c[18].ch == 140 && c[18].f_hi == 5710);
    CHECK(plan(CS_B5, 40, false, c) == 12 && plan(CS_B5, 40, true, c) == 9);
    CHECK(plan(CS_B5, 80, false, c) == 6 && plan(CS_B5, 80, true, c) == 4);
    CHECK(plan(CS_B5, 160, false, c) == 2 && plan(CS_B5, 160, true, c) == 2);
    CHECK(c[0].ch == 50 && c[0].lo == 36 && c[0].hi == 64 && c[0].f_lo == 5170 && c[0].f_hi == 5330);
    CHECK(c[0].dfs && c[1].dfs);

    /* DFS covers 5250-5350 and 5470-5725 MHz: channels 52-64 and 100-144 */
    plan(CS_B5, 20, false, c);
    for (int i = 0; i < 25; i++) CHECK(c[i].dfs == (c[i].ch >= 52 && c[i].ch <= 144));
    plan(CS_B5, 80, false, c);
    CHECK(!c[0].dfs && c[1].dfs && c[2].dfs && c[5].ch == 155 && !c[5].dfs);

    /* 6 GHz, US: 5925-7125 MHz; 5925-5945 holds channel 2 */
    CHECK(plan(CS_B6, 20, false, c) == 60 && c[0].ch == 2 && c[1].ch == 1 && c[59].ch == 233);
    CHECK(c[0].f_lo == 5925 && c[0].f_hi == 5945 && c[0].lo == 2 && c[0].hi == 2);
    CHECK(plan(CS_B6, 40, false, c) == 29 && c[0].ch == 3 && c[28].ch == 227);
    CHECK(plan(CS_B6, 80, false, c) == 14 && c[0].ch == 7 && c[13].ch == 215);
    CHECK(plan(CS_B6, 160, false, c) == 7 && c[0].ch == 15 && c[6].ch == 207);
    CHECK(plan(CS_B6, 320, false, c) == 6);
    const int c320[] = {31, 63, 95, 127, 159, 191};
    for (int i = 0; i < 6; i++) CHECK(c[i].ch == c320[i] && c[i].set == (i % 2 == 0 ? 1 : 2));
    CHECK(c[0].f_lo == 5945 && c[0].f_hi == 6265 && c[0].lo == 1 && c[0].hi == 61);
    CHECK(!c[0].dfs);

    /* 6 GHz, EU: 5945-6425 MHz */
    CHECK(plan(CS_B6, 20, true, c) == 24 && c[0].ch == 1 && c[23].ch == 93);
    CHECK(plan(CS_B6, 40, true, c) == 12 && c[11].ch == 91);
    CHECK(plan(CS_B6, 80, true, c) == 6 && c[5].ch == 87);
    CHECK(plan(CS_B6, 160, true, c) == 3 && c[2].ch == 79);
    CHECK(plan(CS_B6, 320, true, c) == 2 && c[0].ch == 31 && c[1].ch == 63);
    CHECK(c[1].f_hi == 6425);
}

int main(void)
{
    test_decode();
    test_tables();
    test_encode();
    test_roundtrip_range();
    test_parse();
    test_series();
    test_nearest();
    test_format();
    test_pmr();
    test_wifi();
    if (failures) {
        printf("%d failure(s)\n", failures);
        return 1;
    }
    printf("cheatsheets: ok\n");
    return 0;
}
