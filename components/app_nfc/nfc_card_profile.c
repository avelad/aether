#include "nfc_card_profile.h"
#include "cal_dates.h"
#include "flipper_nfc_felica.h"
#include "flipper_nfc_profile_keys.h"
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "nfc_card_profile_data.inc"

static void field(nfc_card_profile_t *out, nfc_card_field_t label, const char *format, ...)
{
    if (out->count >= sizeof out->rows / sizeof out->rows[0]) {
        return;
    }
    unsigned i = out->count++;
    out->rows[i].field = label;
    va_list args;
    va_start(args, format);
    vsnprintf(out->rows[i].value, sizeof out->rows[i].value, format, args);
    va_end(args);
}

static uint64_t be(const uint8_t *p, unsigned bytes)
{
    uint64_t value = 0;
    while (bytes--) {
        value = value << 8 | *p++;
    }
    return value;
}

static uint32_t le(const uint8_t *p, unsigned bytes)
{
    uint32_t value = 0;
    for (unsigned i = 0; i < bytes; i++) {
        value |= (uint32_t)p[i] << (8 * i);
    }
    return value;
}

static const uint8_t *block(const board_nfc_tag_t *tag, const uint8_t *data, unsigned i)
{
    return i < tag->blocks && nfc_classic_valid(tag->valid_blocks, i) ? data + i * 16u : NULL;
}

static bool key(const board_nfc_tag_t *tag, const uint8_t *data, unsigned sector, bool b, uint64_t value)
{
    if (sector >= tag->blocks / 4) {
        return false; /* All profiled sectors are four-block sectors. */
    }
    uint64_t known = b ? tag->key_b_mask : tag->key_a_mask;
    return (known & (UINT64_C(1) << sector)) && be(data + sector * 64u + 48 + (b ? 10 : 0), 6) == value;
}

static void hex_field(nfc_card_profile_t *out, nfc_card_field_t label, const uint8_t *p, unsigned n)
{
    char text[33];
    if (n > 16) {
        return;
    }
    for (unsigned i = 0; i < n; i++) {
        snprintf(text + 2 * i, sizeof text - 2 * i, "%02X", p[i]);
    }
    if (n) {
        field(out, label, "%s", text);
    }
}

static void access_code(nfc_card_profile_t *out, const uint8_t *p)
{
    for (unsigned i = 0; i < 10; i++) {
        if ((p[i] >> 4) > 9 || (p[i] & 15) > 9) {
            return;
        }
    }
    field(out, NFC_CARD_ACCESS_CODE, "%04X %04X %04X %04X %04X", (unsigned)be(p, 2), (unsigned)be(p + 2, 2),
        (unsigned)be(p + 4, 2), (unsigned)be(p + 6, 2), (unsigned)be(p + 8, 2));
}

static void euros(nfc_card_profile_t *out, nfc_card_field_t label, unsigned cents)
{
    field(out, label, "%u.%02u EUR", cents / 100, cents % 100);
}

static bool date_ok(unsigned y, unsigned m, unsigned d)
{
    return m >= 1 && m <= 12 && d >= 1 && d <= (unsigned)cal_days_in_month(y, m);
}

static void hotel_date(nfc_card_profile_t *out, nfc_card_field_t label, const uint8_t *p)
{
    unsigned y = 2000 + p[0];
    unsigned m = p[1];
    unsigned d = p[2];
    if (date_ok(y, m, d) && p[3] < 24 && p[4] < 60) {
        field(out, label, "%04u-%02u-%02u %02u:%02u", y, m, d, p[3], p[4]);
    }
}

static bool gallagher(nfc_card_profile_t *out, const uint8_t *cred, const uint8_t *signature)
{
    if (!cred || !signature || memcmp(signature, "www.cardax.com  ", 16) != 0) {
        return false;
    }
    uint8_t d[8];
    for (unsigned i = 0; i < 8; i++) {
        if ((cred[i] ^ cred[i + 8]) != 255) {
            return false;
        }
        d[i] = gallagher_decode[cred[i]];
    }
    out->name = "Gallagher";
    unsigned facility = ((unsigned)(d[5] & 15) << 12) | ((unsigned)d[1] << 4) | (d[7] >> 4);
    unsigned number =
        ((unsigned)d[0] << 16) | ((unsigned)(d[4] & 31) << 11) | ((unsigned)d[2] << 3) | (d[3] >> 5);
    field(out, NFC_CARD_FACILITY, "%c%u", 'A' + ((d[3] >> 1) & 15), facility);
    field(out, NFC_CARD_NUMBER, "%u", number);
    field(out, NFC_CARD_ISSUE, "%u", (unsigned)(d[7] & 15));
    return true;
}

static void skylanders(nfc_card_profile_t *out, const uint8_t *b)
{
    out->name = "Skylanders";
    if (!b) {
        return;
    }
    unsigned id = le(b, 2);
    field(out, NFC_CARD_NUMBER, "%04X", id);
    unsigned lo = 0;
    unsigned hi = sizeof skylanders_figures / sizeof skylanders_figures[0];
    while (lo < hi) {
        unsigned mid = (lo + hi) / 2;
        if (skylanders_figures[mid].id < id) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    if (lo < sizeof skylanders_figures / sizeof skylanders_figures[0] && skylanders_figures[lo].id == id) {
        field(out, NFC_CARD_FIGURE, "%s", skylanders_figures[lo].name);
    }
}

/* Arcade and toy cards, told apart by their sector 0 keys. */
static void game_profile(nfc_card_profile_t *out, const board_nfc_tag_t *tag, const uint8_t *d,
    const uint8_t *b1, const uint8_t *b2)
{
    if (b1 && !memcmp(b1, "SBSD", 4) && key(tag, d, 0, false, UINT64_C(0x574343467632))) {
        out->name = "Aime";
        if (b2) {
            access_code(out, b2 + 6);
        }
        hex_field(out, NFC_CARD_CHECKSUM, b1 + 13, 3);
    } else if (b1 && !memcmp(b1 + 2, "NBGIC", 5) && key(tag, d, 0, false, UINT64_C(0x6090d00632f5))) {
        out->name = "Banapass";
        if (b2 && key(tag, d, 0, true, UINT64_C(0x574343467632))) {
            access_code(out, b2 + 6);
        }
        if (b2 && key(tag, d, 0, true, UINT64_C(0x019761aa8082)) &&
            (le(b2, 4) ^ le(b2 + 4, 4)) == UINT32_MAX && le(b2, 4) == le(b2 + 8, 4) && b2[12] == b2[14] &&
            b2[13] == b2[15] && (b2[12] ^ b2[13]) == 255) {
            field(out, NFC_CARD_VALUE, "%08" PRIX32, le(b2, 4));
        }
        hex_field(out, NFC_CARD_CHECKSUM, b1 + 8, 8);
    } else if (tag->uid_len == 4 && key(tag, d, 0, false, UINT64_C(0x4b0b20107ccb))) {
        skylanders(out, b1);
    } else if (tag->uid_len == 7 && (tag->key_a_mask & 1)) {
        uint8_t infinity[6];
        if (flipper_nfc_infinity_key(tag->uid, infinity) && key(tag, d, 0, false, be(infinity, 6))) {
            out->name = "Disney Infinity";
        }
    }
}

/* A HID credential: block 5 holds the number behind a leading marker bit. */
static void hid_profile(nfc_card_profile_t *out, const uint8_t *b5)
{
    uint64_t encoded = b5 ? be(b5 + 8, 8) : 0;
    if (encoded > 1) {
        unsigned bits = 63u - (unsigned)__builtin_clzll(encoded);
        uint64_t value = encoded ^ (UINT64_C(1) << bits);
        if (value) {
            out->name = "HID";
            field(out, NFC_CARD_BITS, "%u", bits);
            field(out, NFC_CARD_NUMBER, "%0*" PRIX64, (int)((bits + 3) / 4), value);
        }
    }
}

static void hworld_profile(
    nfc_card_profile_t *out, const board_nfc_tag_t *tag, const uint8_t *d, const uint8_t *b5)
{
    out->name = "H World";
    if (key(tag, d, 5, true, UINT64_C(0x200510241234))) {
        field(out, NFC_CARD_TYPE, "VIP");
    }
    if (b5) {
        if (b5[14] < 100) {
            field(out, NFC_CARD_ROOM, "%u%02u", b5[13], b5[14]);
        }
        hotel_date(out, NFC_CARD_START, b5 + 2);
        hotel_date(out, NFC_CARD_END, b5 + 7);
    }
}

static void mizip_profile(nfc_card_profile_t *out, const board_nfc_tag_t *tag, const uint8_t *d)
{
    out->name = "MiZIP";
    const uint8_t *selector = block(tag, d, 10);
    if (selector) {
        unsigned active = selector[0] == 0x55 ? 9 : 8;
        const uint8_t *current = block(tag, d, active);
        const uint8_t *previous = block(tag, d, 17 - active);
        if (current) {
            euros(out, NFC_CARD_BALANCE, le(current + 1, 2));
        }
        if (previous) {
            euros(out, NFC_CARD_PREVIOUS_BALANCE, le(previous + 1, 2));
        }
    }
}

static void microel_profile(nfc_card_profile_t *out, const board_nfc_tag_t *tag, const uint8_t *d,
    const uint8_t *b4, const uint8_t *b5)
{
    uint8_t microel[6];
    flipper_nfc_microel_key(tag->uid, false, microel);
    if (key(tag, d, 1, false, be(microel, 6))) {
        out->name = "Microel";
        if (b4) {
            euros(out, NFC_CARD_BALANCE, le(b4 + 5, 2));
        }
        if (b5) {
            euros(out, NFC_CARD_PREVIOUS_BALANCE, le(b5 + 5, 2));
        }
    }
}

static void classic_profile(nfc_card_profile_t *out, const board_nfc_tag_t *tag, const uint8_t *d)
{
    const uint8_t *b1 = block(tag, d, 1);
    const uint8_t *b2 = block(tag, d, 2);
    const uint8_t *b4 = block(tag, d, 4);
    const uint8_t *b5 = block(tag, d, 5);
    game_profile(out, tag, d, b1, b2);
    if (out->name) {
        return;
    }
    if (gallagher(out, block(tag, d, 60), block(tag, d, 61))) {
        return;
    }
    if (key(tag, d, 1, false, UINT64_C(0x484944204953))) {
        hid_profile(out, b5);
    } else if (tag->blocks == 64 && key(tag, d, 1, false, UINT64_C(0x543071543071)) &&
               key(tag, d, 1, true, UINT64_C(0x5f01015f0101))) {
        hworld_profile(out, tag, d, b5);
    } else if (tag->blocks == 64 && tag->uid_len == 7 && key(tag, d, 0, true, UINT64_C(0x30871cf60cf1))) {
        out->name = "HI!";
    } else if ((tag->blocks == 20 || tag->blocks == 64) && key(tag, d, 0, true, UINT64_C(0xb4c132439eef))) {
        mizip_profile(out, tag, d);
    } else if (tag->blocks == 64 && key(tag, d, 1, false, UINT64_C(0xc78a3d0e1bcd))) {
        out->name = "WashCity";
        if (b4) {
            euros(out, NFC_CARD_BALANCE, (unsigned)be(b4 + 2, 2));
        }
    } else if (key(tag, d, 2, true, UINT64_C(0x0000014b5c31))) {
        out->name = "VingCard";
    } else if (key(tag, d, 1, false, UINT64_C(0x2a2c13cc242a))) {
        out->name = "Saflok";
    } else if (key(tag, d, 1, false, UINT64_C(0x8a19d40cf2b5))) {
        out->name = "Onity";
    } else if (tag->blocks == 64 && tag->uid_len == 4 && (tag->key_a_mask & 2)) {
        microel_profile(out, tag, d, b4, b5);
    }
}

static void all_in_one(nfc_card_profile_t *out, const uint8_t *data, size_t size)
{
    if (size < 24 || data[16] != 0x45 || data[17] != 0xd9) {
        return;
    }
    out->name = "All-In-One";
    field(out, NFC_CARD_NUMBER, "%" PRIu32, (uint32_t)(be(data + 18, 5) >> 4));
    unsigned layout = data[22] & 15;
    if (layout == 10 && size >= 36) {
        field(out, NFC_CARD_RIDES, "%u", data[32]);
    }
    if (layout == 13 && size >= 40) {
        field(out, NFC_CARD_RIDES, "%u", data[37]);
    }
}

static unsigned bcd(uint8_t value)
{
    unsigned hi = value >> 4;
    unsigned lo = value & 15;
    return hi < 10 && lo < 10 ? hi * 10 + lo : 100;
}

static void mykey(nfc_card_profile_t *out, const board_nfc_tag_t *tag, const uint8_t *p, size_t size)
{
    if (tag->blocks != 128 || !tag->system_otp_read || tag->system_otp != UINT32_C(0xfeffffff) || size < 36) {
        return;
    }
    for (unsigned i = 0; i < 5; i++) {
        if (le(p + i * 4, 4) != UINT32_MAX) {
            return;
        }
    }
    unsigned year = bcd(p[34]);
    unsigned month = bcd(p[33]);
    unsigned day = bcd(p[32]);
    if (!year || year > 99 || !date_ok(year + 2000, month, day)) {
        return;
    }
    out->name = "MyKey";
    if (!le(p + 24, 4)) {
        return;
    }
    hex_field(out, NFC_CARD_NUMBER, p + 28, 4);
    field(out, NFC_CARD_PRODUCTION, "%04u-%02u-%02u", year + 2000, month, day);
    if (size >= 0x1au * 4 && le(p + 0x18u * 4, 4) == UINT32_C(0x480fcd8f) &&
        le(p + 0x19u * 4, 4) == UINT32_C(0x070082c0)) {
        return;
    }
    if (size >= 0x13u * 4) {
        field(out, NFC_CARD_OPERATIONS, "%u", (unsigned)be(p + 0x12u * 4 + 1, 3));
    }
    if (size < 0x3du * 4 || le(p + 0x3cu * 4, 4) == UINT32_MAX) {
        return;
    }
    uint32_t pointer = le(p + 0x3cu * 4, 4) ^ le(p + 28, 4);
    unsigned index = ((pointer >> 28) & 3) | ((pointer >> 18) & 4);
    for (unsigned i = 0; i < 8; i++) {
        uint32_t record = (uint32_t)be(p + 4 * (0x34 + ((index + 8 - i) % 8)), 4);
        if (record == UINT32_MAX) {
            break;
        }
        unsigned y = 2000 + ((record >> 16) & 127);
        unsigned m = (record >> 23) & 15;
        unsigned d = record >> 27;
        unsigned cents = record & 65535;
        if (!i) {
            euros(out, NFC_CARD_BALANCE, cents);
        }
        if (date_ok(y, m, d)) {
            field(out, NFC_CARD_HISTORY, "%04u-%02u-%02u · %u.%02u EUR", y, m, d, cents / 100, cents % 100);
        }
    }
}

static void amusement(nfc_card_profile_t *out, const board_nfc_tag_t *tag, const uint8_t *p, size_t size)
{
    enum {
        ID_SLOT = 18
    };
    if ((tag->protocol_data[1] != 0xf0 && tag->protocol_data[1] != 0xf1) || size != NFC_F_DUMP_BYTES ||
        !flipper_felica_block_read(p, ID_SLOT)) {
        return;
    }
    const uint8_t *id = p + ID_SLOT * NFC_F_RECORD_BYTES + 2;
    if (id[8]) {
        return;
    }
    const char *issuer;
    switch (id[9]) {
    case 0x2a:
    case 0x3a:
        issuer = "Bandai Namco Passport";
        break;
    case 0x68:
        issuer = "Konami e-amusement pass";
        break;
    case 0x78:
        issuer = "SEGA Aime";
        break;
    case 0x79:
        issuer = "Taito NESiCA";
        break;
    default:
        return;
    }
    out->name = "Amusement IC";
    field(out, NFC_CARD_TYPE, "%s", issuer);
    if (!flipper_felica_block_read(p, 0)) {
        return;
    }
    uint8_t plain[16];
    for (unsigned i = 0; i < 16; i++) {
        plain[i] = amusement_sbox[8][p[i + 2]];
    }
    unsigned rounds = (plain[15] >> 4) + 7;
    unsigned table = plain[15] + 5 * rounds;
    for (unsigned round = 0; round < rounds; round++) {
        table -= 5;
        uint8_t prior = plain[14];
        for (unsigned i = 0; i < 15; i++) {
            uint8_t current = plain[i];
            uint8_t index = (current >> 5) | (prior << 3);
            plain[i] = amusement_sbox[table % 8][index];
            prior = current;
        }
    }
    access_code(out, plain + 6);
}

void nfc_card_profile(const board_nfc_tag_t *tag, const uint8_t *data, size_t size, nfc_card_profile_t *out)
{
    memset(out, 0, sizeof *out);
    if (!tag || !data || !size) {
        return;
    }
    if (tag->type == BOARD_NFC_T_CLASSIC && (tag->blocks == 20 || tag->blocks == 64 || tag->blocks == 256) &&
        size == 16u * tag->blocks) {
        classic_profile(out, tag, data);
    } else if (tag->type == BOARD_NFC_T_ULTRALIGHT) {
        all_in_one(out, data, size);
    } else if (tag->kind == BOARD_NFC_ST25TB) {
        mykey(out, tag, data, size);
    } else if (tag->kind == BOARD_NFC_F) {
        amusement(out, tag, data, size);
    }
}
