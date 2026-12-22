/*
 * The wM-Bus app's decoding (apps/wmbus/src): AES-128, CMAC, the layers,
 * security modes 5 and 7, the ELL's AES-CTR, the data records and Techem's
 * own layouts.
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
#include "wm_compact.h"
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

/* Techem's own layouts, against drivers/src/<driver>.xmq's tests at commit
 * 110e858d: total, current and previous; dates; temperatures; status. */
static void techem_tests(void)
{
    static const struct {
        const char *telegram;
        wm_tch_model_t model;
        double current, previous, total;
        uint32_t prev_date, curr_date;
        double t_room, t_radiator; /* 0: none */
        wm_medium_t medium;
    } V[] = {
        /* compact5.xmq: current_kwh, previous_kwh, total_kwh. */
        {"36446850626262624543A1_009F2777010060780000000A000000000000000000000000000000000000000000000000A0400000B4010000",
         WM_TCH_COMPACT5, 120, 375, 495, 0, 0, 0, 0, WM_MEDIUM_HEAT},
        {"37446850336633663943a2_10672c866100181c01000480794435d50000000000000000000000000000000000000000000000000000000000",
         WM_TCH_COMPACT5, 284, 24966, 25250, 0, 0, 0, 0, WM_MEDIUM_HEAT},
        {"37446850792055673943A2_109F2F13C500608F1D00008066E8A69B26988D335F6411450C564C5145145CA0F1DA35B9DD37A1936BBF3D31D8",
         WM_TCH_COMPACT5, 7567, 50451, 58018, 0, 0, 0, 0, WM_MEDIUM_HEAT},
        {"3d446850221471414543a100ff32406002c8cd0000019f81071f68e001072c0c9106642075B5a6ac6ad229e993376aa7d10e1e5c60c1050000000056fed3",
         WM_TCH_COMPACT5, 205, 155712, 155917, 0, 0, 0, 0, WM_MEDIUM_HEAT},
        /* vario451.xmq. */
        {"374468506549235827C3A2_129F25383300A8622600008200800A2AF862115175552877A36F26C9AB1CB24400000004000000000004908002",
         WM_TCH_VARIO451, 2729.444444, 3642.222222, 6371.666667, 0, 0, 0, 0, WM_MEDIUM_HEAT},
        /* fhkvdataiii.xmq: current_hca, previous_hca, the dates, temp_room_c, temp_radiator_c. */
        {"34446850226677116980A0119F27020480048300C408F709143C003D341A2B0B2A0707000000000000062D114457563D71A1850000",
         WM_TCH_FHKV3, 131, 1026, 0, 20191231, 20200208, 22.44, 25.51, WM_MEDIUM_HCA},
        {"33446850341211119480A2_0F9F292D005024040011BD08380904000000070000000000000000000000000001000000000003140E",
         WM_TCH_FHKV3, 4, 45, 0, 20201231, 20210205, 22.37, 23.6, WM_MEDIUM_HCA},
        {"32446850059605416980A0_019F334805400CFE029808B1080000000000060F4F3467AEA9A88D7B8D503E000000000000000000",
         WM_TCH_FHKV3, 766, 1352, 0, 20251231, 20260604, 22, 22.25, WM_MEDIUM_HCA},
        {"33446850828712129480A2_0F9F3344042016960091E807DC0701030003030000000000000000010001020F05161635162A1B4018",
         WM_TCH_FHKV3, 150, 1092, 0, 20251231, 20261102, 20.24, 20.12, WM_MEDIUM_HCA},
        /* mkradio3.xmq: target_m3 is the last period, total_m3 the sum. */
        {"2F446850313233347462A2_069F255900B029310000000306060906030609070606050509050505050407040605070500",
         WM_TCH_MKRADIO3, 4.9, 8.9, 13.8, 20181231, 20190427, 0, 0, WM_MEDIUM_WARM_WATER},
        {"2F446850313233347462A2_067F245900B029310000000306060906030609070606050509050505050407040605070500",
         WM_TCH_MKRADIO3, 4.9, 8.9, 13.8, 20180331, 20180427, 0, 0, WM_MEDIUM_WARM_WATER},
        {"2F446850313233347462A2_067F245900F007310000000306060906030609070606050509050505050407040605070500",
         WM_TCH_MKRADIO3, 4.9, 8.9, 13.8, 20180331, 20190331, 0, 0, WM_MEDIUM_WARM_WATER},
        {"2F446850313233347462A2_067F2459001008310000000306060906030609070606050509050505050407040605070500",
         WM_TCH_MKRADIO3, 4.9, 8.9, 13.8, 20180331, 20180401, 0, 0, WM_MEDIUM_WARM_WATER},
        /* mkradio4.xmq. */
        {"2F446850200141029562A2_06702901006017030004000300000000000000000000000000000000000000000000000000",
         WM_TCH_MKRADIO4, 0.3, 0.1, 0.4, 0, 0, 0, 0, WM_MEDIUM_WARM_WATER},
        /* mkradio3a.xmq: total_m3 and target_date. */
        {"36446850420656625072A2_0C007C3110250000293400373A002E38000E15002F37003A39003835002F24003930001D2500312500162900",
         WM_TCH_MKRADIO3A, 0, 0, 948.8, 0, 20241128, 0, 0, WM_MEDIUM_WATER},
        /* tsd2.xmq: OK, then its prev_date. */
        {"294468506935639176F0A0_009F2782290060822900000401D6311AF93E1BF93E008DC3009ED4000FE500",
         WM_TCH_TSD2, 0, 0, 0, 20191231, 0, 0, 0, WM_MEDIUM_SMOKE},
    };
    for (size_t i = 0; i < sizeof V / sizeof *V; i++) {
        wm_frame_t f;
        char what[48];
        snprintf(what, sizeof what, "techem %zu parse", i);
        CHECK(what, parse(V[i].telegram, NULL, &f) && f.sec == WM_PLAIN);
        snprintf(what, sizeof what, "techem %zu model", i);
        CHECK(what, f.tch.model == V[i].model && wm_model(f.m, f.a[4], f.a[5]) != NULL);
        snprintf(what, sizeof what, "techem %zu periods", i);
        CHECK(what, !f.tch.has_periods || (near(f.tch.current, V[i].current) && near(f.tch.previous, V[i].previous)));
        CHECK(what, f.tch.has_periods == (V[i].previous != 0));
        snprintf(what, sizeof what, "techem %zu total", i);
        CHECK(what, f.tch.has_total == (V[i].total != 0) && (!f.tch.has_total || fabs(f.tch.total - V[i].total) < 1e-5));
        snprintf(what, sizeof what, "techem %zu dates", i);
        CHECK(what, f.tch.prev_date == V[i].prev_date && f.tch.curr_date == V[i].curr_date);
        snprintf(what, sizeof what, "techem %zu temperatures", i);
        CHECK(what, f.tch.has_temps == (V[i].t_room != 0) &&
                        (!f.tch.has_temps || (near(f.tch.t_room, V[i].t_room) && near(f.tch.t_radiator, V[i].t_radiator))));
        snprintf(what, sizeof what, "techem %zu medium", i);
        CHECK(what, wm_medium(f.m, f.a[5]) == V[i].medium);
    }

    /* tsd2.xmq: SMOKE, DEFECT, an unknown status, and a payload too short to read. */
    static const struct {
        const char *telegram;
        bool read;
        uint8_t status;
    } S[] = {
        {"294468506935639176F0A0_019F2782290060822900000401D6311AF93E1BF93E008DC3009ED4000FE500", true, 0x01},
        {"294468506935639176F0A0_809F2782290060822900000401D6311AF93E1BF93E008DC3009ED4000FE580", true, 0x80},
        {"294468506935639176F0A0_719F2782290060822900000401D6311AF93E1BF93E008DC3009ED4000FE500", true, 0x71},
        {"0C4468506935639176F0A0_019F", false, 0},
    };
    for (size_t i = 0; i < sizeof S / sizeof *S; i++) {
        wm_frame_t f;
        CHECK("tsd2 parse", parse(S[i].telegram, NULL, &f));
        CHECK("tsd2 status", (f.tch.model == WM_TCH_TSD2) == S[i].read && f.tch.status == S[i].status);
    }

    /* Techem's OMS meters: named, and read by the record walker.
     * fhkvdataiv.xmq (mode 7, already decrypted): current_consumption_hca 619,
     * consumption_at_set_date_hca 487, set_date 2025-12-31. */
    wm_frame_t f;
    CHECK("fhkvdataiv parse",
        parse("3E446850655527266A088C2000900F002C25DC4A0500FDD3B109719CA3717A3C001007102F2F_036E6B0200436EE70100426C3F3C0F0F15380EC8D8592B0E14",
            NULL, &f));
    CHECK("fhkvdataiv named", wm_model(f.m, f.a[4], f.a[5]) && !strcmp(wm_model(f.m, f.a[4], f.a[5]), "FHKV data IV"));
    const wm_record_t *r = find(&f, WM_Q_HCA, 0);
    CHECK("fhkvdataiv now", r && near(r->value, 619));
    r = find(&f, WM_Q_HCA, 1);
    CHECK("fhkvdataiv set date value", r && near(r->value, 487));
    r = find(&f, WM_Q_DATE, 1);
    CHECK("fhkvdataiv set date", r && r->value == 20251231);

    /* vario411.xmq: target_kwh 6625 at 2021-12-31. */
    CHECK("vario411 parse",
        parse("624468507578626728048C00F3900F002C25FEEB0600BA84134D9202A1327AFF003007102F2F_4406E1190000426CBF2C0F206730E2E7516874F5DB46B5A97816F575A29A1EA2717D6ADE5C2FE64517ED2B0497EE0FF64C2674CD0832572C484DDFED30",
            NULL, &f));
    CHECK("vario411 named", wm_model(f.m, f.a[4], f.a[5]) && !strcmp(wm_model(f.m, f.a[4], f.a[5]), "Vario 4.1.1"));
    r = find(&f, WM_Q_ENERGY, 1);
    CHECK("vario411 target", r && near(r->value, 6625000));
    r = find(&f, WM_Q_DATE, 1);
    CHECK("vario411 target date", r && r->value == 20211231);

    /* mkradio4a.xmq: behind a Techem converter, target_m3 16.1 and 75.2 at 2021-12-31. */
    static const struct {
        const char *telegram;
        double target;
        wm_medium_t medium;
    } M[] = {
        {"4B44685036494600953772253895662423FE064E0030052F2F_4315A10000426CBF2C0F542CF2DD8BEC869511B2DB8301C3ABA390FB4FDB6F1144DA1F3897DD55F2AD0D194F68510FF8FADFB9",
         16.1, WM_MEDIUM_WARM_WATER},
        {"4B4468508644710095377202007701A85CFE078A0030052F2F_4315F00200426CBF2C0FEE456BF6F802216503E25EB73E9377D54F672681B76C469696E4C7BCCC9072CC79F712360FC3F57D85",
         75.2, WM_MEDIUM_WATER},
    };
    for (size_t i = 0; i < sizeof M / sizeof *M; i++) {
        CHECK("mkradio4a parse", parse(M[i].telegram, NULL, &f));
        uint16_t m;
        const uint8_t *a;
        wm_meter_address(&f, &m, &a);
        CHECK("mkradio4a medium", wm_medium(m, a[5]) == M[i].medium);
        r = find(&f, WM_Q_VOLUME, 1);
        CHECK("mkradio4a target", r && near(r->value, M[i].target));
        r = find(&f, WM_Q_DATE, 1);
        CHECK("mkradio4a target date", r && r->value == 20211231);
    }
    {
        uint16_t m;
        const uint8_t *a;
        parse(M[0].telegram, NULL, &f);
        wm_meter_address(&f, &m, &a);
        CHECK("mkradio4a named", wm_model(m, a[4], a[5]) && !strcmp(wm_model(m, a[4], a[5]), "MK Radio 4a"));
    }

    /* vario451mid.xmq: total_energy_consumption_kwh 18377, energy_at_set_date_kwh 17960 at 2020-12-31. */
    CHECK("vario451mid parse",
        parse("734468501204439417048c0084900f002c2536700000B767B64527c50ac67a33005007102f2f8404062846000082046c9f2c8d04861f1e72fe00000000000000000000000000000000000000000000000000000000440600000000426cffff0406c94700002f2f2f2f2f2f2f2f2f2f2f2f2f2f2f",
            NULL, &f));
    CHECK("vario451mid named", wm_model(f.m, f.a[4], f.a[5]) && !strcmp(wm_model(f.m, f.a[4], f.a[5]), "Vario 4.5.1 MID"));
    r = find(&f, WM_Q_ENERGY, 0);
    CHECK("vario451mid total", r && near(r->value, 18377000));
    r = find(&f, WM_Q_ENERGY, 8);
    CHECK("vario451mid at set date", r && near(r->value, 17960000));
    r = find(&f, WM_Q_DATE, 8);
    CHECK("vario451mid set date", r && r->value == 20201231);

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

/* The manufacturers' own layouts, over every telegram wmbusmeters tests its
 * drivers with. */
#define ANY_TAG 255 /* an OMS record: only that the value is there */

typedef struct {
    int q, tag, n;
    double value;
    int minutes;
    bool absent;
} want_t;

static const struct {
    const char *name, *key, *status, *telegram;
    int wants;
    want_t want[32];
} LAYOUTS[] = {
#include "wmbus_layout_vectors.inc"
};

static bool has(const wm_frame_t *f, const want_t *w)
{
    for (int i = 0; i < f->records; i++) {
        const wm_record_t *r = &f->rec[i];
        if (r->q != w->q || (w->tag != ANY_TAG && (r->tag != w->tag || r->n != w->n))) {
            continue;
        }
        /* wmbusmeters rounds to six decimals of its own unit (kWh, not Wh). */
        const double tol = r->q == WM_Q_ENERGY ? 0.001 : 0.000001;
        if (w->absent || (fabs(r->value - w->value) <= tol && (r->q != WM_Q_DATETIME || r->minutes == w->minutes))) {
            return true;
        }
    }
    return false;
}

static void test_layouts(void)
{
    for (size_t i = 0; i < sizeof LAYOUTS / sizeof *LAYOUTS; i++) {
        static wm_frame_t f;
        CHECK(LAYOUTS[i].name, parse(LAYOUTS[i].telegram, LAYOUTS[i].key, &f));
        if (f.layout == WM_L_NONE) {
            printf("FAIL %s: no layout\n", LAYOUTS[i].name);
            s_fail++;
        }
        if (LAYOUTS[i].status && strcmp(f.status, LAYOUTS[i].status) != 0) {
            printf("FAIL %s: status \"%s\", not \"%s\"\n", LAYOUTS[i].name, f.status, LAYOUTS[i].status);
            s_fail++;
        }
        for (int k = 0; k < LAYOUTS[i].wants; k++) {
            const want_t *w = &LAYOUTS[i].want[k];
            if (has(&f, w) == w->absent) {
                printf("FAIL %s: q %d tag %d n %d, %.6f\n", LAYOUTS[i].name, w->q, w->tag, w->n, w->value);
                s_fail++;
            }
        }
    }
}

/* The meters that send OMS records, over every telegram wmbusmeters tests
 * its drivers with: each value it reads is among the records, as the same
 * quantity, and the status is the same. */
#define ANY_TEMP     WM_Q_COUNT /* a temperature, whichever */
#define COLD_OR_BACK 0x100 /* cooling energy: marked so, or as flowing the other way */

typedef struct {
    int q;
    double value;
    int minutes; /* of a date, -1: any */
    int mods;
    int phase;
} oms_want_t;

static const struct {
    const char *name, *key, *status, *telegram;
    const char *before; /* the full frame that came before a compact one, or NULL */
    int wants;
    oms_want_t want[96];
} OMS[] = {
#include "wmbus_oms_vectors.inc"
};

static bool temperature(int q)
{
    return q >= WM_Q_FLOW_TEMP && q <= WM_Q_EXT_TEMP;
}

/* wmbusmeters rounds to six decimals of its own unit (kWh, not Wh). */
static bool kilo(int q)
{
    return q == WM_Q_ENERGY || q == WM_Q_POWER || (q >= WM_Q_REACTIVE_ENERGY && q <= WM_Q_APPARENT_POWER);
}

static bool oms_has(const wm_frame_t *f, const oms_want_t *w)
{
    for (int i = 0; i < f->records; i++) {
        const wm_record_t *r = &f->rec[i];
        const int q = r->q == WM_Q_DATETIME ? WM_Q_DATE : w->q == ANY_TEMP && temperature(r->q) ? ANY_TEMP : r->q;
        const int mods = w->mods == COLD_OR_BACK ? 0 : w->mods;
        if (q != w->q || (r->mods & mods) != mods || r->phase != w->phase ||
            (w->mods == COLD_OR_BACK && !(r->mods & (WM_MOD_COOLING | WM_MOD_REVERSE)))) {
            continue;
        }
        /* Batteries come in years there, of 365 or 365.25 days. */
        const double tol = fmax(fabs(w->value) * (w->q == WM_Q_DAYS ? 1e-3 : 1e-6), kilo(w->q) ? 0.001 : 0.000001);
        if (fabs(r->value - w->value) <= tol && (w->minutes < 0 || r->minutes == w->minutes)) {
            return true;
        }
    }
    return false;
}

static void test_oms(void)
{
    for (size_t i = 0; i < sizeof OMS / sizeof *OMS; i++) {
        static wm_frame_t f;
        wm_compact_forget(); /* each stands on the drivers' own formats */
        if (OMS[i].before) {
            CHECK(OMS[i].name, parse(OMS[i].before, OMS[i].key, &f));
        }
        CHECK(OMS[i].name, parse(OMS[i].telegram, OMS[i].key, &f) && !f.compact_unread);
        if (OMS[i].status && strcmp(f.status, OMS[i].status) != 0) {
            printf("FAIL %s: status \"%s\", not \"%s\" (security %d)\n", OMS[i].name, f.status, OMS[i].status, f.sec);
            s_fail++;
        }
        for (int k = 0; k < OMS[i].wants; k++) {
            const oms_want_t *w = &OMS[i].want[k];
            if (!oms_has(&f, w)) {
                printf("FAIL %s: q %d mods %X phase %d, %.6f\n", OMS[i].name, w->q, w->mods, w->phase, w->value);
                s_fail++;
            }
        }
    }
}

static const char *oms_telegram(const char *name, bool before)
{
    for (size_t i = 0; i < sizeof OMS / sizeof *OMS; i++) {
        if (strcmp(OMS[i].name, name) == 0) {
            return before ? OMS[i].before : OMS[i].telegram;
        }
    }
    printf("FAIL no telegram %s\n", name);
    exit(1);
}

/* A compact frame whose headers no driver of wmbusmeters gives (kamheat 4)
 * waits for the meter's full frame; one that was altered stays unread. */
static void test_compact(void)
{
    static wm_frame_t f;
    const char *compact = oms_telegram("kamheat 4", false);
    wm_compact_forget();
    CHECK("compact before its full frame", parse(compact, NULL, &f) && f.compact_unread && !f.records);
    CHECK("compact: the full frame", parse(oms_telegram("kamheat 4", true), NULL, &f) && !f.compact_unread && f.records);
    CHECK("compact after its full frame", parse(compact, NULL, &f) && !f.compact_unread && f.records);

    /* No link layer CRC over it: the full frame's is what tells. */
    uint8_t b[300];
    const size_t n = hex(oms_telegram("sensostar 7", false), b);
    CHECK("compact, as sent", wm_frame_parse(b + 1, n - 1, NULL, &f) && !f.compact_unread && f.records);
    b[30] ^= 1;
    CHECK("compact, altered", wm_frame_parse(b + 1, n - 1, NULL, &f) && f.compact_unread && !f.records);
}

int main(void)
{
    test_compact();
    test_oms();
    test_layouts();
    aes_tests();
    techem_tests();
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
