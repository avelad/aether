/* Host test for the Mode S / ADS-B decoder and the aircraft table.
 *
 * Expected values come from outside this code: pyModeS's test suite
 * (junzis/pyModeS, tests/) and "The 1090 MHz Riddle" (Junzi Sun), cited per
 * vector. The chip-level cases use frames and noise the LR2021 actually
 * received in Madrid (docs/apps/TRAFFIC.md §8.2). */
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "adsb.h"
#include "adsb_table.h"
#include "adsb_db.h"

static int fails;
#define CHECK(cond, msg)                                     \
    do {                                                     \
        if (!(cond)) {                                       \
            printf("  FAIL: %s (line %d)\n", msg, __LINE__); \
            fails++;                                         \
        }                                                    \
    } while (0)
#define NEAR(a, b, eps) (fabs((double)(a) - (double)(b)) < (eps))

static adsb_frame_t hex(const char *h)
{
    adsb_frame_t f;
    memset(&f, 0, sizeof f);
    const size_t n = strlen(h) / 2;
    for (size_t i = 0; i < n && i < sizeof f.b; i++) {
        unsigned v;
        sscanf(h + 2 * i, "%2x", &v);
        f.b[i] = (uint8_t)v;
    }
    f.nbits = (uint8_t)(n * 8);
    return f;
}

static bool decode_hex(const char *h, adsb_msg_t *m)
{
    adsb_frame_t f = hex(h);
    const int df = adsb_df(f.b);
    uint32_t icao = (df == 17 || df == 18 || df == 11) ? ((uint32_t)f.b[1] << 16 | f.b[2] << 8 | f.b[3])
                                                       : adsb_crc(f.b, f.nbits);
    return adsb_decode(&f, icao, m);
}

static void cpr_fields(const char *h, bool *odd, uint32_t *lat, uint32_t *lon)
{
    adsb_msg_t m;
    decode_hex(h, &m);
    *odd = m.cpr_odd;
    *lat = m.cpr_lat;
    *lon = m.cpr_lon;
}

static void test_crc(void)
{
    printf("crc\n");
    adsb_frame_t f = hex("8D4840D6202CC371C32CE0576098");          /* Riddle §1 */
    CHECK(adsb_crc(f.b, 112) == 0, "clean DF17 has zero remainder");
    f.b[6] ^= 0x10;
    CHECK(adsb_crc(f.b, 112) != 0, "one flipped bit is caught");
    f = hex("8D406B902015A678D4D220AA4BDA");                         /* pyModeS test_core */
    CHECK(adsb_crc(f.b, 112) == 0, "pyModeS DF17 clean");
    /* pyModeS test_bits: the DF20 remainder is the address. */
    f = hex("a000029cffbaa11e2004727281f1");
    CHECK(adsb_crc(f.b, 112) == 0x4243D0, "DF20 address 4243D0");
    f = hex("a000139381951536e024d4ccf6b5");
    CHECK(adsb_crc(f.b, 112) == 0x3C4DD2, "DF20 address 3C4DD2");
}

static void test_fields(void)
{
    printf("altitude and identity codes\n");
    int32_t ft = 0;
    /* pyModeS test_bits / test_altcode_gray. */
    CHECK(adsb_altcode13(0x1030, &ft) && ft == 25000, "Q=1 0x1030 is 25000 ft");
    CHECK(adsb_altcode13(0x0010, &ft) && ft == -1000, "Q=1 zero is -1000 ft");
    CHECK(!adsb_altcode13(0, &ft), "all-zero altitude is unknown");
    CHECK(!adsb_altcode13((1 << 12) | (1 << 8), &ft), "Gillham 100-ft code 6 is invalid");
    const uint16_t gillham = (1 << 10) | (1 << 9) | (1 << 5) | (1 << 1) | 1;
    CHECK(adsb_altcode13(gillham, &ft) && ft > 45000 && ft < 60000,
        "Gillham code decodes to the pyModeS range");
    char sq[5];
    adsb_squawk(0x0808, sq);
    CHECK(!strcmp(sq, "1200"), "squawk 1200");
    adsb_squawk(0x0AA2, sq);
    CHECK(!strcmp(sq, "7500"), "squawk 7500");
    adsb_squawk(0x1FBF, sq);
    CHECK(!strcmp(sq, "7777"), "squawk 7777");
    adsb_squawk(0, sq);
    CHECK(!strcmp(sq, "0000"), "squawk 0000");

    /* pyModeS test_cpr. */
    CHECK(adsb_cpr_nl(0.0) == 59 && adsb_cpr_nl(-0.1) == 59, "NL at the equator");
    CHECK(adsb_cpr_nl(45.0) == 42, "NL at 45");
    CHECK(adsb_cpr_nl(80.0) == 10, "NL at 80");
    CHECK(adsb_cpr_nl(87.0) == 2 && adsb_cpr_nl(-87.0) == 2, "NL at 87");
    CHECK(adsb_cpr_nl(87.5) == 1, "NL past 87");
}

static void test_messages(void)
{
    printf("messages\n");
    adsb_msg_t m;
    /* Riddle §3, identification. */
    CHECK(decode_hex("8D4840D6202CC371C32CE0576098", &m), "ident decodes");
    CHECK(m.icao == 0x4840D6 && m.tc == 4, "KLM address and TC4");
    CHECK(m.has_callsign && !strcmp(m.callsign, "KLM1023"), "callsign KLM1023");
    /* pyModeS test_bds08: category 0 is no information. */
    CHECK(decode_hex("8D406B902015A678D4D220AA4BDA", &m), "EZY decodes");
    CHECK(!strcmp(m.callsign, "EZY85MH") && m.category == 0, "EZY85MH, no category");
    /* TC4, A7 (rotorcraft), eight blank characters, Mode S CRC-24. */
    CHECK(decode_hex("8D4840D627000000000000C8711F", &m), "category-only frame decodes");
    CHECK(!m.has_callsign && m.category == 0xA7, "category does not require a callsign");

    /* pyModeS test_bds05: airborne position, 39000 ft, even. */
    CHECK(decode_hex("8D40058B58C901375147EFD09357", &m), "position decodes");
    CHECK(m.tc == 11 && m.has_alt && m.alt_ft == 39000, "39000 ft");
    CHECK(m.has_cpr && !m.cpr_odd, "even frame");
    CHECK(decode_hex("8D40058B58C904A87F402D3B8C59", &m) && m.cpr_odd, "odd frame");

    /* pyModeS test_bds09. */
    CHECK(decode_hex("8D485020994409940838175B284F", &m), "velocity decodes");
    CHECK(m.has_velocity && !m.velocity_is_air && lround(m.speed_kt) == 159, "159 kt ground");
    CHECK(m.has_track && NEAR(m.track_deg, 182.88, 0.1), "track 182.88");
    CHECK(m.has_vrate && m.vrate_fpm == -832, "-832 ft/min");
    CHECK(decode_hex("8DA05F219B06B6AF189400CBC33F", &m), "airspeed decodes");
    CHECK(m.velocity_is_air && lround(m.speed_kt) == 375, "375 kt TAS");
    CHECK(m.has_track && NEAR(m.track_deg, 243.98, 0.1), "heading 243.98");
    CHECK(m.vrate_fpm == -2304, "-2304 ft/min");
    CHECK(decode_hex("8D4841409B04000CA04400000000", &m), "IAS decodes");
    CHECK(lround(m.speed_kt) == 100 && m.vrate_fpm == 1024, "100 kt, +1024 ft/min");

    /* pyModeS test_bds61. */
    CHECK(decode_hex("8DA2C1B6E112B600000000760759", &m), "status decodes");
    CHECK(m.has_squawk && !strcmp(m.squawk, "6513") && m.emergency == 0, "squawk 6513");

    /* pyModeS test_surv. */
    CHECK(decode_hex("20001718029FCD", &m) && m.df == 4, "DF4 decodes");
    CHECK(m.has_alt && m.alt_ft == 36000, "DF4 36000 ft");
    CHECK(decode_hex("2A00516D492B80", &m) && m.df == 5, "DF5 decodes");
    CHECK(m.has_squawk && !strcmp(m.squawk, "0356"), "DF5 squawk 0356");

    /* pyModeS test_allcall. */
    CHECK(decode_hex("5D484FDEA248F5", &m) && m.df == 11 && m.icao == 0x484FDE, "DF11 484FDE");
    adsb_frame_t f = hex("5D484FDEA248F5");
    CHECK((adsb_crc(f.b, 56) & ~0x7Fu) == 0, "DF11 parity carries only an interrogator code");
}

static void test_cpr(void)
{
    printf("cpr\n");
    bool eo, oo;
    uint32_t elat, elon, olat, olon;
    cpr_fields("8D40058B58C901375147EFD09357", &eo, &elat, &elon);
    cpr_fields("8D40058B58C904A87F402D3B8C59", &oo, &olat, &olon);
    double lat, lon;
    /* pyModeS test_cpr TestAirbornePositionPair. */
    CHECK(adsb_cpr_airborne_pair(elat, elon, olat, olon, true, &lat, &lon), "pair, odd newer");
    CHECK(NEAR(lat, 49.81755, 0.001) && NEAR(lon, 6.08442, 0.001), "odd-newer position");
    CHECK(adsb_cpr_airborne_pair(elat, elon, olat, olon, false, &lat, &lon), "pair, even newer");
    CHECK(NEAR(lat, 49.82410, 0.001) && NEAR(lon, 6.06785, 0.001), "even-newer position");
    CHECK(!adsb_cpr_airborne_pair(8192, 0, 114688, 0, false, &lat, &lon), "zone mismatch refused");
    CHECK(!adsb_cpr_airborne_pair(113939, 119217, 72761, 59498, true, &lat, &lon),
        "impossible latitude refused");
    /* TestAirbornePositionWithRef. */
    adsb_cpr_airborne_ref(false, elat, elon, 49.0, 6.0, &lat, &lon);
    CHECK(NEAR(lat, 49.82410, 0.001) && NEAR(lon, 6.06785, 0.001), "even with reference");
    adsb_cpr_airborne_ref(true, olat, olon, 49.0, 6.0, &lat, &lon);
    CHECK(NEAR(lat, 49.81755, 0.001) && NEAR(lon, 6.08442, 0.001), "odd with reference");
    bool o;
    uint32_t la, lo;
    cpr_fields("8D06A15358BF17FF7D4A84B47B95", &o, &la, &lo);
    adsb_cpr_airborne_ref(o, la, lo, 30.508474576271183, 7.2 * 5.0 + 3e-15, &lat, &lon);
    CHECK(NEAR(lat, 30.50540, 0.001) && NEAR(lon, 33.44787, 0.001), "zone-boundary reference");
    /* TestSurfacePositionWithRef: DF18 at LFBO. */
    adsb_msg_t m;
    CHECK(decode_hex("903a23ff426a4e65f7487a775d17", &m) && m.cpr_surface && m.on_ground, "surface frame");
    adsb_cpr_surface_ref(m.cpr_odd, m.cpr_lat, m.cpr_lon, 43.63, 1.37, &lat, &lon);
    CHECK(NEAR(lat, 43.62646, 0.001) && NEAR(lon, 1.37476, 0.001), "surface with reference");
}

/* Chips as the LR2021's OOK engine delivers them: `lead` chips of whatever
 * the detector left before the frame, then two chips a bit. */
static size_t to_chips(const adsb_frame_t *f, int lead, uint8_t *out, size_t cap)
{
    memset(out, 0, cap);
    for (int i = 0; i < f->nbits; i++) {
        const int bit = (f->b[i >> 3] >> (7 - (i & 7))) & 1;
        const int c = lead + 2 * i;
        if (bit) {
            out[c >> 3] |= (uint8_t)(0x80u >> (c & 7));
        } else {
            out[(c + 1) >> 3] |= (uint8_t)(0x80u >> ((c + 1) & 7));
        }
    }
    return cap;
}

static bool known_one(void *ctx, uint32_t icao)
{
    return icao == *(uint32_t *)ctx;
}

static void test_chips(void)
{
    printf("chips from the receiver\n");
    /* DF17s the LR2021 received in Madrid, from 4D0299. */
    static const char *MADRID[] = {
        "8D4D029958D302E28B1BAFE8A578",
        "8D4D02999914EDB510045052D8B3",
        "8D4D0299E11A2B000000009F5785",
        "8D4D0299F8230002004ABC0FC677",
    };
    uint8_t chips[30];
    for (size_t i = 0; i < sizeof MADRID / sizeof MADRID[0]; i++) {
        adsb_frame_t f = hex(MADRID[i]), g;
        CHECK(adsb_crc(f.b, 112) == 0, "Madrid frame is clean");
        to_chips(&f, 13, chips, sizeof chips);
        uint32_t icao = 0;
        int off = -1;
        CHECK(adsb_from_chips(chips, sizeof chips, 13, NULL, NULL, &g, &icao, &off),
            "found at the measured offset");
        CHECK(off == 13 && icao == 0x4D0299 && !memcmp(g.b, f.b, 14), "same frame back");
        to_chips(&f, 9, chips, sizeof chips);
        CHECK(adsb_from_chips(chips, sizeof chips, 13, NULL, NULL, &g, &icao, &off) && off == 9,
            "found at another offset");
    }

    /* One bit whose chips came out "11": tried both ways. */
    adsb_frame_t f = hex(MADRID[0]), g;
    to_chips(&f, 13, chips, sizeof chips);
    const int c = 13 + 2 * 60;                      /* bit 60, a data bit */
    chips[c >> 3] |= (uint8_t)(0x80u >> (c & 7));
    chips[(c + 1) >> 3] |= (uint8_t)(0x80u >> ((c + 1) & 7));
    uint32_t icao = 0;
    int off = -1;
    CHECK(adsb_from_chips(chips, sizeof chips, 13, NULL, NULL, &g, &icao, &off) && !memcmp(g.b, f.b, 14),
        "an ambiguous bit is repaired");

    /* A DF4 address/parity reply: only for a known address. 20001718029FCD
     * is pyModeS's; its remainder is its address. */
    adsb_frame_t df4 = hex("20001718029FCD");
    uint32_t who = adsb_crc(df4.b, 56);
    to_chips(&df4, 13, chips, sizeof chips);
    CHECK(!adsb_from_chips(chips, sizeof chips, 13, NULL, NULL, &g, &icao, &off),
        "address/parity refused without a known address");
    CHECK(adsb_from_chips(chips, sizeof chips, 13, known_one, &who, &g, &icao, &off) && icao == who &&
              g.nbits == 56,
        "address/parity accepted for a known address");

    /* Noise the detector fired on in the same session: nothing in it. */
    static const char *NOISE[] = {
        "060D3CEE68BEF7FFFC677FFDFFD5FFFEFFF7FFFF2F77CFFEFEFF9ED7FFFF",
        "E100000008CB3671FF07F7B7BFBFFFFFFFFFFEFFF3FFF7F9FFFF9BFFFABF",
        "E7FFE77FFFDF7FBD5FDFDFFFFBFFFFFFFFFF7FEFFFFFFEFFFF7FF9FFB3FF",
        "97CDF677BFF7FFFFFFFFFFFFF7FF7FFFF7FFE7FFFFD7F7FFF7BFFEC77EBF",
        "F900083A36DFF7FFFFC57FDFFFFFFFFF7FFFF7FF7FFFFFFFFBFFBDEFFFF9",
        "F9F7FFFDFFFF3EEDFFFAFFFFEE5FFFFFFB9FFFFEBFFFFFFF6FF7FFDFFFFF",
    };
    for (size_t i = 0; i < sizeof NOISE / sizeof NOISE[0]; i++) {
        for (int k = 0; k < 30; k++) {
            unsigned v;
            sscanf(NOISE[i] + 2 * k, "%2x", &v);
            chips[k] = (uint8_t)v;
        }
        CHECK(!adsb_from_chips(chips, sizeof chips, 13, NULL, NULL, &g, &icao, &off), "noise refused");
    }
}

static void test_table(void)
{
    printf("table\n");
    static adsb_table_t t;
    adsb_table_reset(&t);
    adsb_msg_t m;

    /* An address/parity reply never creates a row. */
    decode_hex("20001718029FCD", &m);
    CHECK(adsb_table_ingest(&t, &m, -170, 1000, false, 0, 0) == NULL && t.n == 0,
        "DF4 alone makes no aircraft");

    decode_hex("8D40058B58C901375147EFD09357", &m);
    adsb_aircraft_t *a = adsb_table_ingest(&t, &m, -170, 1000, false, 0, 0);
    CHECK(a && t.n == 1 && a->has_alt && a->alt_ft == 39000 && !a->has_pos,
        "one even frame: altitude, no position");
    decode_hex("8D40058B58C904A87F402D3B8C59", &m);
    a = adsb_table_ingest(&t, &m, -168, 2000, false, 0, 0);
    CHECK(a && a->has_pos && NEAR(a->lat, 49.81755, 0.001) && NEAR(a->lon, 6.08442, 0.001),
        "the pair places it");
    CHECK(a->track_len == 1, "first track point");

    /* A pair more than ten seconds apart is not a pair. */
    static adsb_table_t u;
    adsb_table_reset(&u);
    decode_hex("8D40058B58C901375147EFD09357", &m);
    adsb_table_ingest(&u, &m, 0, 1000, true, 49.5, 6.3);
    decode_hex("8D40058B58C904A87F402D3B8C59", &m);
    a = adsb_table_ingest(&u, &m, 0, 12001, true, 49.5, 6.3);
    CHECK(a && !a->has_pos, "stale pair refused");

    /* The pyModeS pair places the same aircraft with any receiver fix.
     * From 380 km away the even frame alone aliases to the wrong zone. */
    static adsb_table_t v;
    static const double refs[][2] = {{46.4, 6.08442}, {40.4, -3.7}};
    for (size_t i = 0; i < sizeof refs / sizeof refs[0]; i++) {
        adsb_table_reset(&v);
        decode_hex("8D40058B58C901375147EFD09357", &m);
        a = adsb_table_ingest(&v, &m, 0, 1000, true, refs[i][0], refs[i][1]);
        CHECK(a && !a->has_pos, "one airborne frame with GNSS only creates a row");
        decode_hex("8D40058B58C904A87F402D3B8C59", &m);
        a = adsb_table_ingest(&v, &m, 0, 2000, true, refs[i][0], refs[i][1]);
        CHECK(a && a->has_pos && NEAR(a->lat, 49.81755, 0.001) && NEAR(a->lon, 6.08442, 0.001),
            "distant pair places the aircraft at the known position");
        decode_hex("8D40058B58C901375147EFD09357", &m);
        a = adsb_table_ingest(&v, &m, 0, 13000, true, refs[i][0], refs[i][1]);
        CHECK(a && a->pos_ms == 13000 && NEAR(a->lat, 49.82410, 0.001) && NEAR(a->lon, 6.06785, 0.001),
            "single frame updates a track against its own position");
    }

    adsb_table_reset(&v);
    decode_hex("903a23ff426a4e65f7487a775d17", &m);
    a = adsb_table_ingest(&v, &m, 0, 1000, false, 0, 0);
    CHECK(a && !a->has_pos, "first surface position needs a nearby GNSS reference");
    a = adsb_table_ingest(&v, &m, 0, 2000, true, 43.63, 1.37);
    CHECK(a && a->has_pos && NEAR(a->lat, 43.62646, 0.001) && NEAR(a->lon, 1.37476, 0.001),
        "surface frame places the aircraft near the receiver");

    /* Velocity and identity land on the same row; the DF4 now updates it. */
    decode_hex("8D40058B99440994083817000000", &m);   /* not a frame: decode only */
    m.icao = 0x40058B;
    adsb_table_ingest(&t, &m, 0, 3000, false, 0, 0);
    adsb_msg_t d;
    decode_hex("20001718029FCD", &d);
    d.icao = 0x40058B;
    a = adsb_table_ingest(&t, &d, -150, 4000, false, 0, 0);
    CHECK(a && a->alt_ft == 36000 && a->msgs == 4, "known address takes a DF4");

    CHECK(adsb_table_expire(&t, 4000 + 60001, 60000) == 1 && t.n == 0, "expiry");

    decode_hex("8D4840D627000000000000C8711F", &m);
    a = adsb_table_ingest(&t, &m, 0, 1000, false, 0, 0);
    CHECK(a && a->category == 0xA7 && !a->callsign[0], "table retains category without a callsign");
}

static void test_country(void)
{
    printf("country\n");
    const char *c = adsb_country(0x3443C5);
    CHECK(c && !strcmp(c, "ES"), "3443C5 is Spain");
    c = adsb_country(0xA0F0E0);
    CHECK(c && !strcmp(c, "US"), "A0F0E0 is the US");
    c = adsb_country(0x4D2238);
    CHECK(c && !strcmp(c, "MT"), "4D2238 is Malta");
    c = adsb_country(0x424135);
    CHECK(c && !strcmp(c, "KY"), "a Cayman block inside the UK's");
    c = adsb_country(0x406B90);
    CHECK(c && !strcmp(c, "GB"), "the UK around it");
    c = adsb_country(0x400100);
    CHECK(c && !strcmp(c, "BM"), "Annex 10 gives 400000-4001BF to Bermuda");
    CHECK(adsb_country(0xF00000) == NULL, "unallocated");
}

static void test_geometry(void)
{
    printf("geometry\n");
    /* Madrid Puerta del Sol to Barajas T4: about 13.4 km, bearing NE. */
    const double d = adsb_distance_m(40.4169, -3.7035, 40.4917, -3.5931);
    CHECK(d > 12500 && d < 13500, "Sol to T4 distance");
    const double b = adsb_bearing_deg(40.4169, -3.7035, 40.4917, -3.5931);
    CHECK(b > 40 && b < 55, "Sol to T4 bearing");
}

/* The database builder, on rows as tar1090-db's aircraft.csv.gz carries them
 * (fetched), cut across feeds at awkward places. */
static uint8_t s_recs[8][ADSB_DB_RECORD];
static int s_nrec;
static bool collect(void *ctx, const uint8_t rec[ADSB_DB_RECORD])
{
    (void)ctx;
    if (s_nrec >= 8) {
        return false;
    }
    memcpy(s_recs[s_nrec++], rec, ADSB_DB_RECORD);
    return true;
}

static void test_db(void)
{
    printf("database\n");
    static const char CSV[] =
        "000001;;;10;;;Miscode - VARIOUS;\n"
        "344303;EC-LST;AT72;00;ATR-72-202;;;\r\n"
        "344304;EC-LUB;A333;00;AIRBUS A-330-300;;;\n"
        "344300;EC-OLD;B738;00;out of order;;;\n"
        "3443zz;EC-BAD;A320;00;not hex;;;\n"
        "AE1234;;C17;10;BOEING C-17A GLOBEMASTER III;;;\n"
        "344305;EC-LUK;A333;00;AIRBUS A-330-300;;;";
    adsb_db_builder_t b;
    s_nrec = 0;
    adsb_db_builder_init(&b, collect, NULL);
    /* Odd slice sizes: lines must survive being cut anywhere. */
    for (size_t i = 0; i < sizeof CSV - 1; i += 7) {
        adsb_db_builder_feed(&b, CSV + i, (sizeof CSV - 1 - i) < 7 ? sizeof CSV - 1 - i : 7);
    }
    adsb_db_builder_finish(&b);
    CHECK(b.rows == 3 && s_nrec == 3, "three records: the empty, unordered and bad rows go");
    CHECK(b.skipped == 4, "four rows skipped, including the late ascending one");
    adsb_db_entry_t e;
    adsb_db_unpack(s_recs[0], &e);
    CHECK(e.icao == 0x344303 && !strcmp(e.reg, "EC-LST") && !strcmp(e.type, "AT72") &&
              !strcmp(e.desc, "ATR-72-202") && !e.military,
        "EC-LST, an ATR 72");
    adsb_db_unpack(s_recs[2], &e);
    CHECK(e.icao == 0xAE1234 && e.military && !strcmp(e.type, "C17") &&
              !strcmp(e.desc, "BOEING C-17A GLOBEMASTER II"),
        "the military flag; a description cut to the record's 27 bytes");

    uint8_t h[ADSB_DB_HEADER];
    adsb_db_header(h, 623216);
    CHECK(adsb_db_header_count(h) == 623216, "header round trip");
    h[0] = 'X';
    CHECK(adsb_db_header_count(h) < 0, "a foreign file is refused");

    /* RFC 1952 headers: plain, and with FNAME as gzip(1) writes it. */
    static const uint8_t plain[10] = {0x1F, 0x8B, 8, 0, 0, 0, 0, 0, 0, 3};
    CHECK(adsb_gzip_header_len(plain, 10) == 10, "a ten-byte header");
    CHECK(adsb_gzip_header_len(plain, 9) == 0, "an incomplete header asks for more");
    static const uint8_t named[] = {0x1F, 0x8B, 8, 0x08, 0, 0, 0, 0, 0, 3, 'a', '.', 'c', 's', 'v', 0, 0xAA};
    CHECK(adsb_gzip_header_len(named, sizeof named) == 16, "FNAME skipped");
    static const uint8_t zip[10] = {'P', 'K', 3, 4, 0, 0, 0, 0, 0, 0};
    CHECK(adsb_gzip_header_len(zip, 10) < 0, "not gzip");
}

/* Airlines: entries exactly as Mictronics' operators.json carries them
 * (fetched); expected values from Python's json module. */
static uint8_t s_ops[8][ADSB_OPS_RECORD];
static int s_nops;
static bool collect_op(void *ctx, const uint8_t rec[ADSB_OPS_RECORD])
{
    (void)ctx;
    if (s_nops >= 8) {
        return false;
    }
    memcpy(s_ops[s_nops++], rec, ADSB_OPS_RECORD);
    return true;
}

static void test_operators(void)
{
    printf("airlines\n");
    static const char JSON[] =
        "{\"AZA\":[\"Alitalia Societ\\u00c2\\u00bf Aerea Italiana\",\"Italy\",\"ALITALIA\"],"
        "\"FIRE LEAD\":[\"US Forest Service\",\"United States\",\"FLDE\"],"
        "\"HAT\":[\"Air Horizont\",\"Malta\",\"SKY RUNNER\"],\n"
        "\"IBB\":[\"Binter Canarias\",\"Spain\",\"\"],"
        "\"IBS\":[\"Compania Operadora De Corto Y Medio Radio Iberia Express\",\"Spain\",\"IBEREXPRES\"]}";
    adsb_ops_builder_t b;
    s_nops = 0;
    adsb_ops_builder_init(&b, collect_op, NULL);
    bool ok = true;
    for (size_t i = 0; i < sizeof JSON - 1; i += 5) {
        ok &= adsb_ops_builder_feed(&b, JSON + i, (sizeof JSON - 1 - i) < 5 ? sizeof JSON - 1 - i : 5);
    }
    CHECK(ok && !b.malformed, "parses in five-byte slices");
    CHECK(b.rows == 4 && b.skipped == 1, "four designators; FIRE LEAD is not one");
    adsb_operator_t o;
    adsb_ops_unpack(s_ops[0], &o);
    CHECK(!strcmp(o.code, "AZA") && !strcmp(o.name, "Alitalia Societ\xC3\x82\xC2\xBF Aerea Italiana") &&
              !strcmp(o.radio, "ALITALIA") && !strcmp(o.country, "Italy"),
        "a \\u escape becomes UTF-8");
    adsb_ops_unpack(s_ops[1], &o);
    CHECK(!strcmp(o.code, "HAT") && !strcmp(o.radio, "SKY RUNNER") && !strcmp(o.name, "Air Horizont"),
        "Air Horizont is SKY RUNNER");
    adsb_ops_unpack(s_ops[2], &o);
    CHECK(!strcmp(o.code, "IBB") && o.radio[0] == '\0' && !strcmp(o.name, "Binter Canarias"),
        "no radio name stays empty");
    adsb_ops_unpack(s_ops[3], &o);
    CHECK(!strcmp(o.radio, "IBEREXPRES") &&
              !strcmp(o.name, "Compania Operadora De Corto Y Medio Radio Iberia Express"),
        "a long registered name survives whole");
    adsb_ops_builder_init(&b, collect_op, NULL);
    CHECK(!adsb_ops_builder_feed(&b, "[1,2]", 5), "not the operators table");

    char d[4];
    CHECK(adsb_callsign_designator("IBE3170", d) && !strcmp(d, "IBE"), "IBE3170 is Iberia's");
    CHECK(adsb_callsign_designator("SVW92NC", d) && !strcmp(d, "SVW"), "SVW92NC");
    CHECK(!adsb_callsign_designator("ECMSS", d), "a registration is not a designator");
    CHECK(!adsb_callsign_designator("N838MH", d), "nor a US registration");
    CHECK(!adsb_callsign_designator("AB", d), "too short");
}

int main(void)
{
    test_crc();
    test_fields();
    test_messages();
    test_cpr();
    test_chips();
    test_table();
    test_country();
    test_geometry();
    test_db();
    test_operators();
    printf(fails ? "adsb: %d FAILED\n" : "adsb: all passed\n", fails);
    return fails ? 1 : 0;
}
