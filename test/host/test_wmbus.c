/*
 * The wM-Bus app's decoding (apps/wmbus/src): AES-128, CMAC, the layers,
 * security modes 5 and 7, the ELL's AES-CTR, the data records and Techem's
 * Compact V layout.
 *
 * Every expectation comes from elsewhere: AES from FIPS-197 appendix C.1,
 * CBC from SP 800-38A F.2.2, CMAC from RFC 4493 section 4; the telegrams,
 * their keys and their values from wmbusmeters' own tests
 * (drivers/src/<driver>.xmq, tests/generated_tests.xmq, simulations/serial_aes.msg,
 * commit 110e858d), which decode them with code written apart from this.
 * Two frames were heard by the boards here (docs/RADIO.md); for those only
 * the header fields, readable by eye, are checked.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "wm_aes.h"
#include "wm_frame.h"

static int s_fail;

#define CHECK(what, cond)              \
    do {                               \
        if (!(cond)) {                 \
            printf("FAIL %s\n", what); \
            s_fail++;                  \
        }                              \
    } while (0)

/* Hex, '_' ignored, into out; returns the bytes. */
static size_t hex(const char *s, uint8_t *out)
{
    size_t n = 0;
    int half = -1;
    for (; *s; s++) {
        int v;
        if (*s >= '0' && *s <= '9') {
            v = *s - '0';
        } else if (*s >= 'a' && *s <= 'f') {
            v = *s - 'a' + 10;
        } else if (*s >= 'A' && *s <= 'F') {
            v = *s - 'A' + 10;
        } else {
            continue;
        }
        if (half < 0) {
            half = v;
        } else {
            out[n++] = (uint8_t)(half << 4 | v);
            half = -1;
        }
    }
    return n;
}

/* A telegram as wmbusmeters writes it, from L: parsed from C on. */
static bool parse(const char *telegram, const char *key_hex, wm_frame_t *f)
{
    uint8_t b[300];
    const size_t n = hex(telegram, b);
    uint8_t key[16];
    if (key_hex) {
        hex(key_hex, key);
    }
    return wm_frame_parse(b + 1, n - 1, key_hex ? key : NULL, f);
}

static const wm_record_t *find(const wm_frame_t *f, wm_quantity_t q, uint32_t storage)
{
    for (int i = 0; i < f->records; i++) {
        if (f->rec[i].q == q && f->rec[i].storage == storage) {
            return &f->rec[i];
        }
    }
    return NULL;
}

static bool near(double a, double b)
{
    return fabs(a - b) < 1e-6 * (fabs(b) > 1 ? fabs(b) : 1);
}

static void aes_tests(void)
{
    uint8_t k[16], p[16], c[16], want[16];
    wm_aes_t a;
    hex("000102030405060708090a0b0c0d0e0f", k);
    hex("00112233445566778899aabbccddeeff", p);
    hex("69c4e0d86a7b0430d8cdb78070b4c55a", want);
    wm_aes_init(&a, k);
    wm_aes_encrypt(&a, p, c);
    CHECK("fips-197 c.1 encrypt", memcmp(c, want, 16) == 0);
    wm_aes_decrypt(&a, want, c);
    CHECK("fips-197 c.1 decrypt", memcmp(c, p, 16) == 0);

    uint8_t key[16], iv[16], ct[64], pt[64], out[64];
    hex("2b7e151628aed2a6abf7158809cf4f3c", key);
    hex("000102030405060708090a0b0c0d0e0f", iv);
    hex("7649abac8119b246cee98e9b12e9197d5086cb9b507219ee95db113a917678b2"
        "73bed6b8e3c1743b7116e69e222295163ff1caa1681fac09120eca307586e1a7",
        ct);
    hex("6bc1bee22e409f96e93d7e117393172aae2d8a571e03ac9c9eb76fac45af8e51"
        "30c81c46a35ce411e5fbc1191a0a52eff69f2445df4f9b17ad2b417be66c3710",
        pt);
    wm_aes_init(&a, key);
    wm_aes_cbc_decrypt(&a, iv, ct, out, 64);
    CHECK("sp800-38a f.2.2", memcmp(out, pt, 64) == 0);

    static const struct {
        size_t n;
        const char *mac;
    } CMAC[] = {
        {0, "bb1d6929e95937287fa37d129b756746"},
        {16, "070a16b46b4d4144f79bdd9dd04a287c"},
        {40, "dfa66747de9ae63030ca32611497c827"},
        {64, "51f0bebf7e3b9d92fc49741779363cfe"},
    };
    for (size_t i = 0; i < sizeof CMAC / sizeof *CMAC; i++) {
        uint8_t mac[16];
        hex(CMAC[i].mac, want);
        wm_aes_cmac(key, pt, CMAC[i].n, mac);
        CHECK("rfc 4493 cmac", memcmp(mac, want, 16) == 0);
    }
}

static void compact5_tests(void)
{
    /* drivers/src/compact5.xmq: current_kwh, previous_kwh. */
    static const struct {
        const char *telegram;
        uint32_t current, previous;
    } V[] = {
        {"36446850626262624543A1_009F2777010060780000000A000000000000000000000000000000000000000000000000A0400000B4010000",
         120, 375},
        {"37446850336633663943a2_10672c866100181c01000480794435d50000000000000000000000000000000000000000000000000000000000",
         284, 24966},
        {"37446850792055673943A2_109F2F13C500608F1D00008066E8A69B26988D335F6411450C564C5145145CA0F1DA35B9DD37A1936BBF3D31D8",
         7567, 50451},
        {"3d446850221471414543a100ff32406002c8cd0000019f81071f68e001072c0c9106642075B5a6ac6ad229e993376aa7d10e1e5c60c1050000000056fed3",
         205, 155712},
    };
    for (size_t i = 0; i < sizeof V / sizeof *V; i++) {
        wm_frame_t f;
        CHECK("compact5 parse", parse(V[i].telegram, NULL, &f));
        CHECK("compact5 found", f.compact5 && f.sec == WM_PLAIN);
        CHECK("compact5 current", f.c5_current == V[i].current);
        CHECK("compact5 previous", f.c5_previous == V[i].previous);
        CHECK("compact5 heat", wm_medium(f.m, f.a[5]) == WM_MEDIUM_HEAT);
    }
    wm_frame_t f;
    parse("36446850626262624543A1_009F2777010060780000000A0000", NULL, &f);
    char m[4], id[9];
    wm_mfct(f.m, m);
    wm_id_text(f.a, id);
    CHECK("manufacturer letters", strcmp(m, "TCH") == 0);
    CHECK("id as printed", strcmp(id, "62626262") == 0);
}

static void record_tests(void)
{
    wm_frame_t f;
    const wm_record_t *r;

    /* iperl: total_m3 7.704, max_flow_m3h 0. */
    parse("1E44AE4C9956341268077A360010002F2F0413181E0000023B00002F2F2F2F", NULL, &f);
    r = find(&f, WM_Q_VOLUME, 0);
    CHECK("iperl volume", r && near(r->value, 7.704));
    r = find(&f, WM_Q_FLOW, 0);
    CHECK("iperl flow", r && near(r->value, 0));
    CHECK("iperl plain", f.sec == WM_PLAIN && f.tpl_ci == 0x7A);

    /* dme_07: total_m3 251.63. */
    parse("1E44A511781820737B077A890010052F2F0413EED6030002FD1700002F2F2F", NULL, &f);
    r = find(&f, WM_Q_VOLUME, 0);
    CHECK("dme_07 volume", r && near(r->value, 251.63));
    CHECK("dme_07 says mode 5, is plain", f.sec_mode == 5 && f.sec == WM_PLAIN);

    /* ev200: total_m3 49.5849 (BCD), target_m3 45.7555 (storage 1). */
    parse("2E449215303099990D077AB50820452F2F0C12495849004C12557545000FB10445007022C50BFFFFFFFF0000FFF000", NULL, &f);
    r = find(&f, WM_Q_VOLUME, 0);
    CHECK("ev200 volume", r && near(r->value, 49.5849));
    r = find(&f, WM_Q_VOLUME, 1);
    CHECK("ev200 target", r && near(r->value, 45.7555));

    /* aerius: total_m3 6842.784 behind a VIF extension, temperature_c 15.9,
     * target_datetime 2022-12-31 23:59. */
    parse("2E44A5119870659930037A060020052F2F0C933E842784060A3B00000A5A5901C4016D3B37DF2CCC01933E24032606", NULL,
        &f);
    r = find(&f, WM_Q_VOLUME, 0);
    CHECK("aerius volume", r && near(r->value, 6842.784));
    r = find(&f, WM_Q_FLOW_TEMP, 0);
    CHECK("aerius temperature", r && near(r->value, 15.9));
    bool dt = false;
    for (int i = 0; i < f.records; i++) {
        dt = dt || (f.rec[i].q == WM_Q_DATETIME && f.rec[i].value == 20221231 && f.rec[i].minutes == 23 * 60 + 59);
    }
    CHECK("aerius datetime", dt);

    /* emerlin868: total_m3 5.461. */
    parse("2E4492159293949511377ABE0020252F2F04135515000004FD971D80800000441300000000426C000002FDFD02B300", NULL, &f);
    r = find(&f, WM_Q_VOLUME, 0);
    CHECK("emerlin volume", r && near(r->value, 5.461));
}

static void security_tests(void)
{
    wm_frame_t f;

    /* Mode 5, Apator, an all-zero key (simulations/serial_aes.msg). */
    static const char *const APATOR =
        "6e4401068888888805077a85006085bc2630713819512eb4cd87fba554fb43f67cf9654a68ee8e194088160df752e716238292e8af1ac2"
        "0986202ee561d743602466915e42f1105d9c6782a54504e4f099e65a7656b930c73a30775122d2fdf074b5035cfaa7e0050bf32faae03a77";
    parse(APATOR, NULL, &f);
    CHECK("mode 5 without a key", f.sec == WM_ENCRYPTED && f.sec_mode == 5);
    parse(APATOR, "00000000000000000000000000000000", &f);
    CHECK("mode 5 opens", f.sec == WM_DECRYPTED && f.data[f.data_at] == 0x2F && f.data[f.data_at + 1] == 0x2F);
    /* What it carries is Apator 162's own layout (wmbusmeters reads it with
     * driver_apator162.cc, not as DIF/VIF): no values made up from it. */
    CHECK("mode 5 proprietary content is not records", f.records == 0);
    parse(APATOR, "00000000000000000000000000000001", &f);
    CHECK("mode 5 wrong key", f.sec == WM_BAD_KEY);

    /* Mode 7 behind an ELL and an AFL with an 8-byte CMAC (xeeny.xmq). */
    static const char *const XEENY = "4344A560190000000237_8C2080900F002C25265B0000F1D5D79F_DD106B1B7A8020200710671E3B8F9E17_"
                                     "67A5D00A8105A70B6E713488867AE396_3AA200536119DEBF3C7B";
    parse(XEENY, NULL, &f);
    CHECK("mode 7 layers", f.ell && f.afl && f.afl_has_mcr && f.afl_mac_len == 8 && f.tpl_ci == 0x7A &&
                               f.sec_mode == 7 && f.sec == WM_ENCRYPTED);
    CHECK("mode 7 counter", f.afl_mcr[0] == 0x26 && f.afl_mcr[1] == 0x5B);
    parse(XEENY, "33112233445566778899AABBCCDDEEEE", &f);
    CHECK("mode 7 opens", f.sec == WM_DECRYPTED);
    CHECK("mode 7 mac", f.mac_ok);
    parse(XEENY, "33112233445566778899AABBCCDDEEEF", &f);
    CHECK("mode 7 wrong key", f.sec == WM_BAD_KEY && !f.mac_ok);

    /* The ELL's AES-CTR, Kamstrup, checked by the payload CRC
     * (simulations/serial_aes.msg; total_m3 6.408 is in a compact frame
     * this app does not lay out). */
    static const char *const KAM =
        "2A442D2C998734761B168D2091D37CAC21E1D68CDAFFCD3DC452BD802913FF7B1706CA9E355D6C2701CC24";
    parse(KAM, NULL, &f);
    CHECK("ctr without a key", f.ell && f.sec == WM_ENCRYPTED);
    parse(KAM, "28F64A24988064A079AA2C807D6102AE", &f);
    CHECK("ctr opens", f.sec == WM_DECRYPTED);
    parse(KAM, "28F64A24988064A079AA2C807D6102AF", &f);
    CHECK("ctr wrong key", f.sec == WM_BAD_KEY);
}

/* Heard here: a Techem radio converter on a Hydrometer warm-water meter. */
static void air_tests(void)
{
    static const uint8_t C1[] = {
        0x44, 0x68, 0x50, 0x83, 0x96, 0x72, 0x00, 0x52, 0x37, 0x8C, 0x00, 0xE1, 0x90, 0x0F, 0x00, 0x2C, 0x25,
        0x87, 0x33, 0x03, 0x00, 0xE0, 0xB2, 0x47, 0xE9, 0xF3, 0xD7, 0x4A, 0xD0, 0x72, 0x83, 0x38, 0x86, 0x79,
        0x24, 0x23, 0xFE, 0x06, 0xFE, 0x00, 0x40, 0x07, 0x10, 0x34, 0x9C, 0x41, 0x26, 0xEC,
    };
    wm_frame_t f;
    wm_frame_parse(C1, sizeof C1, NULL, &f);
    uint16_t m;
    const uint8_t *a;
    wm_meter_address(&f, &m, &a);
    char mf[4], id[9];
    wm_mfct(m, mf);
    wm_id_text(a, id);
    CHECK("air converter", wm_medium(f.m, f.a[5]) == WM_MEDIUM_CONVERTER);
    CHECK("air meter", strcmp(mf, "HYD") == 0 && strcmp(id, "79863883") == 0 && a[5] == 0x06);
    CHECK("air security", f.sec_mode == 7 && f.sec == WM_ENCRYPTED && f.afl_has_mcr && f.afl_mcr[0] == 0x87);
}

static void key_tests(void)
{
    wm_key_t k[4];
    const int n = wm_keys_parse("# keys\n"
                                "79863883 000102030405060708090A0B0C0D0E0F  my warm water  # note\r\n"
                                "  bad line\n"
                                "12345678 00112233445566778899aabbccddeeff\n"
                                "1234567 00112233445566778899aabbccddeeff\n",
        k, 4);
    CHECK("keys count", n == 2);
    CHECK("key id", k[0].id[0] == 0x83 && k[0].id[3] == 0x79);
    CHECK("key bytes", k[0].key[0] == 0x00 && k[0].key[15] == 0x0F && k[1].key[15] == 0xFF);
    CHECK("key label", strcmp(k[0].label, "my warm water") == 0 && k[1].label[0] == '\0');
}

int main(void)
{
    aes_tests();
    compact5_tests();
    record_tests();
    security_tests();
    air_tests();
    key_tests();
    if (s_fail) {
        printf("wmbus: %d failed\n", s_fail);
        return 1;
    }
    printf("wmbus: ok\n");
    return 0;
}
