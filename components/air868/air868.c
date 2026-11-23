/* The 868 MHz beacon decoders: air868.h has the contract, test/host/test_air868.c the references. */
#include "air868.h"
#include <string.h>

int air_man_decode(const uint8_t *chips, int n, uint8_t *out)
{
    int bad = 0;
    for (int i = 0; i < n; i++) {
        const uint16_t w = (uint16_t)(chips[2 * i] << 8 | chips[2 * i + 1]);
        uint8_t b = 0;
        for (int k = 7; k >= 0; k--) {
            const unsigned pair = (w >> (2 * k)) & 3u;
            b = (uint8_t)(b << 1);
            if (pair == 1u) {
                b |= 1;          /* 01 = 1 */
            } else if (pair != 2u) {
                bad++;      /* 10 = 0; 00 and 11 are not Manchester */
            }
        }
        out[i] = b;
    }
    return bad;
}

uint16_t air_crc16_ccitt(uint16_t crc, const uint8_t *p, size_t n)
{
    while (n--) {
        crc ^= (uint16_t)(*p++ << 8);
        for (int k = 0; k < 8; k++) {
            crc = (crc & 0x8000) ? (uint16_t)(crc << 1 ^ 0x1021) : (uint16_t)(crc << 1);
        }
    }
    return crc;
}

/* The Mode S parity: the generator of ADS-L 4 SRD860 E.3.1, run over the data
 * and its three parity bytes, leaves 0 for a good block. */
uint32_t air_crc24_syndrome(const uint8_t *p, size_t n)
{
    uint32_t crc = 0;
    for (size_t i = 0; i < n; i++) {
        crc ^= (uint32_t)p[i] << 16;
        for (int k = 0; k < 8; k++) {
            crc <<= 1;
            if (crc & 0x1000000u) {
                crc ^= 0x1FFF409u;
            }
        }
    }
    return crc & 0xFFFFFFu;
}

#define XX_DELTA 0x9e3779b9u
#define XX_MX    (((z >> 5 ^ y << 2) + (y >> 3 ^ z << 4)) ^ ((sum ^ y) + (key[(p & 3) ^ e] ^ z)))

void air_xxtea_encrypt(uint32_t *v, int n, const uint32_t key[4], int rounds)
{
    uint32_t y;
    uint32_t z = v[n - 1];
    uint32_t sum = 0;
    uint32_t e;
    int p;
    while (rounds-- > 0) {
        sum += XX_DELTA;
        e = (sum >> 2) & 3;
        for (p = 0; p < n - 1; p++) {
            y = v[p + 1];
            z = v[p] += XX_MX;
        }
        y = v[0];
        z = v[n - 1] += XX_MX;
    }
}

void air_xxtea_decrypt(uint32_t *v, int n, const uint32_t key[4], int rounds)
{
    uint32_t y = v[0];
    uint32_t z;
    uint32_t sum = (uint32_t)rounds * XX_DELTA;
    uint32_t e;
    int p;
    while (rounds-- > 0) {
        e = (sum >> 2) & 3;
        for (p = n - 1; p > 0; p--) {
            z = v[p - 1];
            y = v[p] -= XX_MX;
        }
        z = v[n - 1];
        y = v[0] -= XX_MX;
        sum -= XX_DELTA;
    }
}

static int popcount8(uint8_t x)
{
    int c = 0;
    while (x) {
        c += x & 1;
        x >>= 1;
    }
    return c;
}

static int sync_dist(const uint8_t *b, const uint8_t *want)
{
    return popcount8(b[0] ^ want[0]) + popcount8(b[1] ^ want[1]) + popcount8(b[2] ^ want[2]);
}

static uint32_t le24(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16;
}
static int32_t sle24(const uint8_t *p)
{
    int32_t v = (int32_t)le24(p);
    return (v & 0x800000) ? v - 0x1000000 : v;
}

static void decode_flarm(const uint8_t *b, air_pkt_t *o)
{
    /* b: 31 FA B6, 24 payload bytes, CRC-16 big-endian. The CRC starts at
     * 0xFFFF and covers the three sync bytes too (SoftRF radiolib.cpp). */
    const uint16_t crc = air_crc16_ccitt(0xFFFF, b, 3 + 24);
    o->kind = AIR_FLARM;
    o->crc_ok = crc == (uint16_t)(b[27] << 8 | b[28]);
    const uint8_t *p = b + 3;
    o->addr = le24(p);                 /* the header word is sent in clear */
    o->msg_type = p[3] & 0x0F;
    o->addr_type = (p[3] >> 4) & 0x07;
    memcpy(o->bytes, p, 26);
    o->nbytes = 26;
}

static void decode_adsl(const uint8_t *b, air_pkt_t *o)
{
    /* b: 72 4B 18, Version, 20 scrambled bytes, CRC-24. */
    const uint8_t *p = b + 3;
    o->kind = AIR_ADSL;
    o->crc_ok = air_crc24_syndrome(p, 24) == 0;
    memcpy(o->bytes, p, 24);
    o->nbytes = 24;
    if (!o->crc_ok) {
        return;
    }
    uint32_t w[5];
    for (int i = 0; i < 5; i++) {
        w[i] = (uint32_t)p[1 + 4 * i] | (uint32_t)p[2 + 4 * i] << 8 | (uint32_t)p[3 + 4 * i] << 16 |
               (uint32_t)p[4 + 4 * i] << 24;
    }
    static const uint32_t key0[4] = {0, 0, 0, 0};
    air_xxtea_decrypt(w, 5, key0, 6);
    uint8_t d[20];
    for (int i = 0; i < 5; i++) {
        d[4 * i] = (uint8_t)w[i];
        d[4 * i + 1] = (uint8_t)(w[i] >> 8);
        d[4 * i + 2] = (uint8_t)(w[i] >> 16);
        d[4 * i + 3] = (uint8_t)(w[i] >> 24);
    }
    memcpy(o->bytes + 1, d, 20);       /* keep the descrambled data for the log */
    o->msg_type = d[0];
    const uint32_t a = (uint32_t)d[1] | (uint32_t)d[2] << 8 | (uint32_t)d[3] << 16 | (uint32_t)d[4] << 24;
    o->addr = (a >> 6) & 0xFFFFFF;
    o->addr_type = d[1] & 0x3F;
    if ((d[0] & 0x7F) == 0x02) {       /* Traffic payload, after the five-byte header */
        const uint8_t version = p[0] & 0x0F;
        const uint8_t category = d[6] & 0x1F;  /* ADS-L 4 SRD860 G.1, bits 8–12 */
        /* Issue 1 uses 7 for both hang gliders and paragliders. Issue 2
         * distinguishes them and adds categories 14–17 (E.1.1 and G.1.3). */
        if ((version == 0 && category <= 13 && category != 7) || (version == 1 && category <= 17)) {
            o->aircraft_category = category;
        }
        const uint8_t *pos = d + 7;
        int32_t lat = (int32_t)(le24(pos) << 8) >> 1;   /* FANET cordic */
        int32_t lon = (int32_t)(le24(pos + 3) << 8);
        const double conv = 90.0007295677 / 1073741824.0;
        o->lat = conv * lat;
        o->lon = conv * lon;
        o->has_pos = 1;
        const int word = (pos[8] & 0x3F) << 8 | pos[7];
        o->alt_m = word < 4096 ? word - 320 : AIR_NO_ALT;   /* only the linear range is certain */
    }
}

void air_decode_fsk(const uint8_t chips[AIR_CHIPS], air_pkt_t *o)
{
    static const uint8_t FLARM_SYNC[3] = {0x31, 0xFA, 0xB6};
    static const uint8_t ADSL_SYNC[3] = {0x72, 0x4B, 0x18};
    uint8_t b[29];
    memset(o, 0, sizeof *o);
    o->alt_m = AIR_NO_ALT;
    const int bad3 = air_man_decode(chips, 3, b);
    (void)bad3;
    if (sync_dist(b, FLARM_SYNC) <= 2) {
        o->man_errs = air_man_decode(chips, 29, b);
        decode_flarm(b, o);
    } else if (sync_dist(b, ADSL_SYNC) <= 2) {
        o->man_errs = air_man_decode(chips, 27, b);
        decode_adsl(b, o);
    } else {
        o->kind = AIR_NONE;
        memcpy(o->bytes, b, 3);
        o->nbytes = 3;
    }
}

void air_decode_fanet(const uint8_t *p, int n, air_pkt_t *o)
{
    memset(o, 0, sizeof *o);
    o->alt_m = AIR_NO_ALT;
    o->kind = AIR_FANET;
    o->crc_ok = 1;
    o->nbytes = n > 32 ? 32 : n;
    memcpy(o->bytes, p, (size_t)o->nbytes);
    if (n < 4) {
        return;
    }
    o->msg_type = p[0] & 0x3F;
    o->addr_type = p[1];                       /* vendor */
    o->addr = (uint32_t)p[1] << 16 | (uint32_t)p[2] | (uint32_t)p[3] << 8;
    const int ext = p[0] >> 7;
    if (!ext && (o->msg_type == 1 || o->msg_type == 7) && n >= 10) {
        o->lat = sle24(p + 4) / 93206.0;
        o->lon = sle24(p + 7) / 46603.0;
        o->has_pos = 1;
        if (o->msg_type == 1 && n >= 12) {
            o->aircraft_category = (p[11] >> 4) & 7;  /* FANET Tracking, bits 12–14 */
            const int a = (p[11] & 0x07) << 8 | p[10];
            o->alt_m = (p[11] & 0x08) ? a * 4 : a;
        }
    }
}
