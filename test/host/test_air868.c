/* Host test for components/air868 against independent references:
 * - SoftRF's ManchesterDecode table (libraries/OGN/manchester.h, verbatim below)
 * - SoftRF's comment vector Manchester(F5724B18) = 55 99 95 A6 9A 65 A9 6A
 * - CRC-16/CCITT-FALSE catalogue check value: "123456789" -> 0x29B1
 * - a real ADS-B frame, 8D4840D6202CC371C32CE0576098 (Mode S parity = ADS-L CRC-24)
 * - the ADS-L spec's own CRC-24 sample (E.3.1), verbatim
 * - SoftRF's btea() (Legacy.cpp, ROUNDS 6), verbatim
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "air868.h"

static int fails;
#define CHECK(c, ...)                                   \
    do {                                                \
        if (!(c)) {                                     \
            fails++;                                    \
            printf("FAIL %s:%d: ", __FILE__, __LINE__); \
            printf(__VA_ARGS__);                        \
            printf("\n");                               \
        }                                               \
    } while (0)

static const uint8_t ManchesterDecode[0x100] = {0xF0, 0xE1, 0xE0, 0xF1, 0xD2, 0xC3, 0xC2, 0xD3, 0xD0, 0xC1,
    0xC0, 0xD1, 0xF2, 0xE3, 0xE2, 0xF3, 0xB4, 0xA5, 0xA4, 0xB5, 0x96, 0x87, 0x86, 0x97, 0x94, 0x85, 0x84,
    0x95, 0xB6, 0xA7, 0xA6, 0xB7, 0xB0, 0xA1, 0xA0, 0xB1, 0x92, 0x83, 0x82, 0x93, 0x90, 0x81, 0x80, 0x91,
    0xB2, 0xA3, 0xA2, 0xB3, 0xF4, 0xE5, 0xE4, 0xF5, 0xD6, 0xC7, 0xC6, 0xD7, 0xD4, 0xC5, 0xC4, 0xD5, 0xF6,
    0xE7, 0xE6, 0xF7, 0x78, 0x69, 0x68, 0x79, 0x5A, 0x4B, 0x4A, 0x5B, 0x58, 0x49, 0x48, 0x59, 0x7A, 0x6B,
    0x6A, 0x7B, 0x3C, 0x2D, 0x2C, 0x3D, 0x1E, 0x0F, 0x0E, 0x1F, 0x1C, 0x0D, 0x0C, 0x1D, 0x3E, 0x2F, 0x2E,
    0x3F, 0x38, 0x29, 0x28, 0x39, 0x1A, 0x0B, 0x0A, 0x1B, 0x18, 0x09, 0x08, 0x19, 0x3A, 0x2B, 0x2A, 0x3B,
    0x7C, 0x6D, 0x6C, 0x7D, 0x5E, 0x4F, 0x4E, 0x5F, 0x5C, 0x4D, 0x4C, 0x5D, 0x7E, 0x6F, 0x6E, 0x7F, 0x70,
    0x61, 0x60, 0x71, 0x52, 0x43, 0x42, 0x53, 0x50, 0x41, 0x40, 0x51, 0x72, 0x63, 0x62, 0x73, 0x34, 0x25,
    0x24, 0x35, 0x16, 0x07, 0x06, 0x17, 0x14, 0x05, 0x04, 0x15, 0x36, 0x27, 0x26, 0x37, 0x30, 0x21, 0x20,
    0x31, 0x12, 0x03, 0x02, 0x13, 0x10, 0x01, 0x00, 0x11, 0x32, 0x23, 0x22, 0x33, 0x74, 0x65, 0x64, 0x75,
    0x56, 0x47, 0x46, 0x57, 0x54, 0x45, 0x44, 0x55, 0x76, 0x67, 0x66, 0x77, 0xF8, 0xE9, 0xE8, 0xF9, 0xDA,
    0xCB, 0xCA, 0xDB, 0xD8, 0xC9, 0xC8, 0xD9, 0xFA, 0xEB, 0xEA, 0xFB, 0xBC, 0xAD, 0xAC, 0xBD, 0x9E, 0x8F,
    0x8E, 0x9F, 0x9C, 0x8D, 0x8C, 0x9D, 0xBE, 0xAF, 0xAE, 0xBF, 0xB8, 0xA9, 0xA8, 0xB9, 0x9A, 0x8B, 0x8A,
    0x9B, 0x98, 0x89, 0x88, 0x99, 0xBA, 0xAB, 0xAA, 0xBB, 0xFC, 0xED, 0xEC, 0xFD, 0xDE, 0xCF, 0xCE, 0xDF,
    0xDC, 0xCD, 0xCC, 0xDD, 0xFE, 0xEF, 0xEE, 0xFF};

/* ADS-L 4 SRD860 Issue 2, E.3.1, verbatim. */
static uint32_t _crc24_polypass(uint32_t crc, uint8_t input)
{
    const uint32_t poly = 0xFFFA0480;
    crc |= input;
    for (uint8_t bit = 0; bit < 8; bit++) {
        if (crc & 0x80000000) {
            crc ^= poly;
        }
        crc <<= 1;
    }
    return crc;
}
static uint32_t crc24(const uint8_t *data, size_t len_data)
{
    uint32_t crc = 0;
    for (size_t idx = 0; idx < len_data; idx++) {
        crc = _crc24_polypass(crc, data[idx]);
    }
    crc = _crc24_polypass(crc, 0);
    crc = _crc24_polypass(crc, 0);
    crc = _crc24_polypass(crc, 0);
    return crc >> 8;
}

/* SoftRF Legacy.cpp btea(), verbatim with ROUNDS 6. Kept verbatim because it
 * is the reference: its own unsigned/signed loop comparison stays, and the
 * warning about it is silenced for this function only. */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wsign-compare"
static void btea(uint32_t *v, int8_t n, const uint32_t key[4])
{
    uint32_t y, z, sum;
    uint32_t p, rounds, e;
#define DELTA  0x9e3779b9
#define ROUNDS 6
#define MX     (((z >> 5 ^ y << 2) + (y >> 3 ^ z << 4)) ^ ((sum ^ y) + (key[(p & 3) ^ e] ^ z)))
    if (n > 1) {
        rounds = ROUNDS;
        sum = 0;
        z = v[n - 1];
        do {
            sum += DELTA;
            e = (sum >> 2) & 3;
            for (p = 0; p < n - 1; p++) {
                y = v[p + 1];
                z = v[p] += MX;
            }
            y = v[0];
            z = v[n - 1] += MX;
        } while (--rounds);
    } else if (n < -1) {
        n = -n;
        rounds = ROUNDS;
        sum = rounds * DELTA;
        y = v[0];
        do {
            e = (sum >> 2) & 3;
            for (p = n - 1; p > 0; p--) {
                z = v[p - 1];
                y = v[p] -= MX;
            }
            z = v[n - 1];
            y = v[0] -= MX;
            sum -= DELTA;
        } while (--rounds);
    }
}
#pragma GCC diagnostic pop

static void man_encode(const uint8_t *in, int n, uint8_t *chips)
{
    for (int i = 0; i < n; i++) {
        uint16_t w = 0;
        for (int k = 7; k >= 0; k--) {
            w = (uint16_t)(w << 2 | (((in[i] >> k) & 1) ? 1 : 2));
        }
        chips[2 * i] = (uint8_t)(w >> 8);
        chips[2 * i + 1] = (uint8_t)w;
    }
}

int main(void)
{
    /* Manchester against SoftRF's table: every chip byte, as either half. */
    for (int c = 0; c < 256; c++) {
        const uint8_t chips[2] = {(uint8_t)c, 0xAA};      /* 0xAA = 0000, valid */
        uint8_t out;
        const int bad = air_man_decode(chips, 1, &out);
        const uint8_t ref = ManchesterDecode[c];
        int refbad = 0;
        for (int k = 0; k < 4; k++) {
            refbad += (ref >> (4 + k)) & 1;
        }
        CHECK(bad == refbad, "bad pairs of 0x%02X: %d vs %d", c, bad, refbad);
        if (!(ref >> 4)) {
            CHECK((out >> 4) == (ref & 0x0F), "nibble of 0x%02X", c);
        }
    }
    {
        const uint8_t in[4] = {0xF5, 0x72, 0x4B, 0x18};
        const uint8_t want[8] = {0x55, 0x99, 0x95, 0xA6, 0x9A, 0x65, 0xA9, 0x6A};
        uint8_t chips[8], back[4];
        man_encode(in, 4, chips);
        CHECK(!memcmp(chips, want, 8), "Manchester(F5724B18)");
        CHECK(air_man_decode(want, 4, back) == 0 && !memcmp(back, in, 4), "decode of SoftRF's vector");
    }
    /* CRC-16/CCITT-FALSE check value. */
    CHECK(air_crc16_ccitt(0xFFFF, (const uint8_t *)"123456789", 9) == 0x29B1, "CCITT check");
    /* Mode S parity on a real ADS-B frame. */
    {
        const uint8_t f[14] = {
            0x8D, 0x48, 0x40, 0xD6, 0x20, 0x2C, 0xC3, 0x71, 0xC3, 0x2C, 0xE0, 0x57, 0x60, 0x98};
        CHECK(air_crc24_syndrome(f, 14) == 0, "ADS-B frame parity");
        uint8_t g[14];
        memcpy(g, f, 14);
        g[5] ^= 0x10;
        CHECK(air_crc24_syndrome(g, 14) != 0, "flipped bit detected");
    }
    /* The spec's CRC sample against ours, on random blocks. */
    srand(1);
    for (int t = 0; t < 1000; t++) {
        uint8_t blk[24];
        for (int i = 0; i < 21; i++) {
            blk[i] = (uint8_t)rand();
        }
        const uint32_t c = crc24(blk, 21);
        blk[21] = (uint8_t)(c >> 16);
        blk[22] = (uint8_t)(c >> 8);
        blk[23] = (uint8_t)c;
        CHECK(air_crc24_syndrome(blk, 24) == 0, "spec CRC block %d", t);
    }
    /* XXTEA: SoftRF's btea both ways against ours, key 0 and a random key. */
    for (int t = 0; t < 200; t++) {
        uint32_t key[4] = {0, 0, 0, 0};
        if (t & 1) {
            for (int i = 0; i < 4; i++) {
                key[i] = (uint32_t)rand() * 2654435761u;
            }
        }
        uint32_t v[5], a[5], b[5];
        for (int i = 0; i < 5; i++) {
            v[i] = (uint32_t)rand() * 40503u + (uint32_t)rand();
        }
        memcpy(a, v, sizeof v);
        memcpy(b, v, sizeof v);
        btea(a, 5, key);
        air_xxtea_encrypt(b, 5, key, 6);
        CHECK(!memcmp(a, b, sizeof a), "encrypt %d", t);
        air_xxtea_decrypt(b, 5, key, 6);
        CHECK(!memcmp(b, v, sizeof v), "our round trip %d", t);
        btea(a, -5, key);
        CHECK(!memcmp(a, v, sizeof v), "SoftRF decrypt %d", t);
    }

    /* A whole ADS-L frame built from the spec's pieces, through the FSK path:
     * address 0x3D5A1C in table 6 (FLARM), Madrid, the chip bytes after 0x5599. */
    {
        uint8_t d[20] = {0};
        d[0] = 0x02;
        const uint32_t addrw = (0x3D5A1Cu << 6) | 6u;
        d[1] = (uint8_t)addrw;
        d[2] = (uint8_t)(addrw >> 8);
        d[3] = (uint8_t)(addrw >> 16);
        d[4] = (uint8_t)(addrw >> 24);
        d[6] = 0x30;  /* G.1/G.1.3: hang glider (16) and emergency status (1). */
        const double lat = 40.39, lon = -3.66, conv = 90.0007295677 / 1073741824.0;
        const int32_t la = (int32_t)lrint(lat / conv), lo = (int32_t)lrint(lon / conv);
        const int32_t la3 = (la + 0x40) >> 7, lo3 = (lo + 0x80) >> 8;       /* ads-l.h setLat/setLon */
        d[7] = (uint8_t)la3;
        d[8] = (uint8_t)(la3 >> 8);
        d[9] = (uint8_t)(la3 >> 16);
        d[10] = (uint8_t)lo3;
        d[11] = (uint8_t)(lo3 >> 8);
        d[12] = (uint8_t)(lo3 >> 16);
        const int altw = 650 + 320;                                        /* 650 m, linear range */
        d[14] = (uint8_t)altw;
        d[15] = (uint8_t)(altw >> 8);
        uint32_t w[5];
        memcpy(w, d, 20);                                                  /* little-endian host */
        const uint32_t key0[4] = {0, 0, 0, 0};
        btea(w, 5, key0);                                                  /* SoftRF scrambles */
        uint8_t pkt[27] = {0x72, 0x4B, 0x18, 0x01};  /* E.1.1: Issue 2 uses version 1. */
        memcpy(pkt + 4, w, 20);
        const uint32_t c = crc24(pkt + 3, 21);
        pkt[24] = (uint8_t)(c >> 16);
        pkt[25] = (uint8_t)(c >> 8);
        pkt[26] = (uint8_t)c;
        uint8_t chips[AIR_CHIPS];
        memset(chips, 0x5A, sizeof chips);
        man_encode(pkt, 27, chips);
        air_pkt_t o;
        air_decode_fsk(chips, &o);
        CHECK(o.kind == AIR_ADSL && o.crc_ok && o.man_errs == 0, "ADS-L kind/crc");
        CHECK(o.addr == 0x3D5A1C && o.addr_type == 6 && o.msg_type == 0x02, "ADS-L address %06X/%u",
            (unsigned)o.addr, o.addr_type);
        CHECK(o.has_pos && fabs(o.lat - lat) < 1e-4 && fabs(o.lon - lon) < 1e-4, "ADS-L position %f %f",
            o.lat, o.lon);
        CHECK(o.alt_m == 650, "ADS-L altitude %d", o.alt_m);
        CHECK(o.aircraft_category == 16, "ADS-L category excludes the emergency bits");
        chips[30] ^= 0x03; /* one chip pair: 01 <-> 10 flips a bit */
        air_decode_fsk(chips, &o);
        CHECK(o.kind == AIR_ADSL && !o.crc_ok, "ADS-L bit error caught");

        d[6] = 7;
        memcpy(w, d, 20);
        btea(w, 5, key0);
        pkt[3] = 0; /* Issue 1, combined hang glider and paraglider category. */
        memcpy(pkt + 4, w, 20);
        const uint32_t v1_crc = crc24(pkt + 3, 21);
        pkt[24] = (uint8_t)(v1_crc >> 16);
        pkt[25] = (uint8_t)(v1_crc >> 8);
        pkt[26] = (uint8_t)v1_crc;
        man_encode(pkt, 27, chips);
        air_decode_fsk(chips, &o);
        CHECK(o.crc_ok && o.has_pos && !o.aircraft_category, "ADS-L Issue 1 free flight is ambiguous");
    }
    /* A FLARM frame: CRC from the catalogue algorithm over 31 FA B6 + payload. */
    {
        uint8_t pkt[29] = {0x31, 0xFA, 0xB6, 0x1C, 0x5A, 0x3D, 0x26};
        for (int i = 7; i < 27; i++) {
            pkt[i] = (uint8_t)(i * 37);
        }
        const uint16_t c = air_crc16_ccitt(0xFFFF, pkt, 27);
        pkt[27] = (uint8_t)(c >> 8);
        pkt[28] = (uint8_t)c;
        uint8_t chips[AIR_CHIPS];
        man_encode(pkt, 29, chips);
        air_pkt_t o;
        air_decode_fsk(chips, &o);
        CHECK(o.kind == AIR_FLARM && o.crc_ok && o.addr == 0x3D5A1C && o.msg_type == 6 && o.addr_type == 2,
            "FLARM %d %d %06X %u %u", o.kind, o.crc_ok, (unsigned)o.addr, o.msg_type, o.addr_type);
        chips[40] ^= 0x03;
        air_decode_fsk(chips, &o);
        CHECK(o.kind == AIR_FLARM && !o.crc_ok, "FLARM bit error caught");
    }
    /* FANET tracking: SoftRF's scale factors (FANET.cpp payload_absolut2coord). */
    {
        uint8_t p[12] = {0x01, 0x08, 0x34, 0x12};
        const int32_t la = (int32_t)lrint(40.39 * 93206.0), lo = (int32_t)lrint(-3.66 * 46603.0);
        p[4] = (uint8_t)la;
        p[5] = (uint8_t)(la >> 8);
        p[6] = (uint8_t)(la >> 16);
        p[7] = (uint8_t)lo;
        p[8] = (uint8_t)(lo >> 8);
        p[9] = (uint8_t)(lo >> 16);
        p[10] = 0xF4;
        p[11] = 0x80 | 0x20 | 0x08 | 0x01; /* Online, hang glider, 500 x4 m. */
        air_pkt_t o;
        air_decode_fanet(p, 12, &o);
        CHECK(o.msg_type == 1 && o.addr == 0x081234 && o.has_pos && fabs(o.lat - 40.39) < 2e-5 &&
                  fabs(o.lon + 3.66) < 3e-5 && o.alt_m == 2000,
            "FANET %06X %f %f %d", (unsigned)o.addr, o.lat, o.lon, o.alt_m);
        CHECK(o.aircraft_category == 2, "FANET type excludes altitude and the online bit");
        p[0] = 7;
        air_decode_fanet(p, 12, &o);
        CHECK(o.has_pos && !o.aircraft_category, "FANET ground tracking carries no aircraft type");
    }
    printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails != 0;
}
