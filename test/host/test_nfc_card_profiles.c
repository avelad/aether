#include "nfc_card_profile.h"
#include "flipper_nfc_felica.h"
#include "flipper_nfc_profile_keys.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint8_t data[4096];
static nfc_card_profile_t profile;

static board_nfc_tag_t classic(unsigned blocks)
{
    memset(data, 0, sizeof data);
    return (board_nfc_tag_t){.kind = BOARD_NFC_A,
        .type = BOARD_NFC_T_CLASSIC,
        .blocks = blocks,
        .uid_len = 4,
        .uid = {1, 2, 3, 4}};
}

static void captured(board_nfc_tag_t *tag, unsigned index, const char *value, size_t size)
{
    assert(size <= 16);
    memcpy(data + index * 16, value, size);
    nfc_classic_mark(tag->valid_blocks, index);
}

static void key(board_nfc_tag_t *tag, unsigned sector, bool b, const char *value)
{
    uint64_t *mask = b ? &tag->key_b_mask : &tag->key_a_mask;
    *mask |= UINT64_C(1) << sector;
    memcpy(data + sector * 64 + 48 + (b ? 10 : 0), value, 6);
}

static void check(board_nfc_tag_t *tag, size_t size, const char *name)
{
    nfc_card_profile(tag, data, size, &profile);
    if (name) {
        assert(profile.name && !strcmp(profile.name, name));
    } else {
        assert(!profile.name && !profile.count);
    }
}

static bool has(nfc_card_field_t field, const char *value)
{
    for (unsigned i = 0; i < profile.count; i++) {
        if (profile.rows[i].field == field && !strcmp(profile.rows[i].value, value)) {
            return true;
        }
    }
    return false;
}

int main(void)
{
    board_nfc_tag_t tag = classic(64);
    key(&tag, 0, false, "\x57\x43\x43\x46\x76\x32");
    captured(&tag, 1, "SBSD", 4);
    captured(&tag, 2, "\0\0\0\0\0\0\x12\x34\x56\x78\x90\x12\x34\x56\x78\x90", 16);
    check(&tag, 1024, "Aime");
    assert(has(NFC_CARD_ACCESS_CODE, "1234 5678 9012 3456 7890"));
    tag.valid_blocks[0] &= ~UINT64_C(4);
    check(&tag, 1024, "Aime");
    assert(profile.count == 1 && profile.rows[0].field == NFC_CARD_CHECKSUM);
    tag.key_a_mask = 0;
    check(&tag, 1024, NULL);

    tag = classic(64);
    key(&tag, 0, false, "\x60\x90\xd0\x06\x32\xf5");
    key(&tag, 0, true, "\x01\x97\x61\xaa\x80\x82");
    captured(&tag, 1, "\0\0NBGIC", 7);
    captured(&tag, 2, "\x78\x56\x34\x12\x87\xa9\xcb\xed\x78\x56\x34\x12\x02\xfd\x02\xfd", 16);
    check(&tag, 1024, "Banapass");
    assert(has(NFC_CARD_VALUE, "12345678"));

    tag = classic(64);
    key(&tag, 0, false, "\x4b\x0b\x20\x10\x7c\xcb");
    captured(&tag, 1, "\x01", 1);
    check(&tag, 1024, "Skylanders");
    assert(has(NFC_CARD_NUMBER, "0001") && has(NFC_CARD_FIGURE, "Sonic Boom"));
    data[16] = 0;
    check(&tag, 1024, "Skylanders");
    assert(has(NFC_CARD_FIGURE, "Whirlwind"));

    tag = classic(20);
    tag.uid_len = 7;
    memcpy(tag.uid, "\x04\x11\x22\x33\x44\x55\x66", 7);
    const char infinity[] = "\xa7\xb7\x40\x03\xb1\x03"; /* Python hashlib known-answer vector. */
    key(&tag, 0, false, infinity);
    check(&tag, 320, "Disney Infinity");
    uint8_t candidate[6];
    assert(flipper_nfc_profile_candidate(tag.uid, 7, 20, 3, 0, candidate) && !memcmp(candidate, infinity, 6));
    assert(!flipper_nfc_profile_candidate(tag.uid, 7, 20, 3, 1, candidate));

    tag = classic(256);
    captured(&tag, 60, "\x00\x01\x02\x03\x04\x05\x06\x07\xff\xfe\xfd\xfc\xfb\xfa\xf9\xf8", 16);
    captured(&tag, 61, "www.cardax.com  ", 16);
    check(&tag, 4096, "Gallagher");
    assert(has(NFC_CARD_FACILITY, "P63207") && has(NFC_CARD_NUMBER, "3141358") && has(NFC_CARD_ISSUE, "6"));
    data[60 * 16 + 8] ^= 1;
    check(&tag, 4096, NULL);

    tag = classic(64);
    key(&tag, 1, false, "HID IS");
    captured(&tag, 5, "\0\0\0\0\0\0\0\0\0\0\0\0\x05\x23\x45\x67", 16);
    check(&tag, 1024, "HID");
    assert(has(NFC_CARD_BITS, "26") && has(NFC_CARD_NUMBER, "1234567"));

    tag = classic(64);
    tag.uid_len = 7;
    key(&tag, 0, true, "\x30\x87\x1c\xf6\x0c\xf1");
    check(&tag, 1024, "HI!");

    tag = classic(64);
    key(&tag, 1, false, "\x54\x30\x71\x54\x30\x71");
    key(&tag, 1, true, "\x5f\x01\x01\x5f\x01\x01");
    captured(&tag, 5, "\0\0\x18\x02\x1d\x15\x30\x18\x03\x02\x0b\0\0\x06\x1e", 15);
    check(&tag, 1024, "H World");
    assert(has(NFC_CARD_ROOM, "630") && has(NFC_CARD_START, "2024-02-29 21:48"));

    tag = classic(64);
    key(&tag, 1, false, "\x2a\x2c\x13\xcc\x24\x2a");
    check(&tag, 1024, "Saflok");
    key(&tag, 1, false, "\x8a\x19\xd4\x0c\xf2\xb5");
    check(&tag, 1024, "Onity");
    key(&tag, 2, true, "\0\0\x01\x4b\x5c\x31");
    check(&tag, 1024, "VingCard");

    tag = classic(64);
    key(&tag, 1, false, "\x0b\x98\xad\x7f\x21\xf3"); /* UID sum 0x0A, XOR each published constant. */
    captured(&tag, 4, "\0\0\0\0\0\x85\x02", 7);
    check(&tag, 1024, "Microel");
    assert(has(NFC_CARD_BALANCE, "6.45 EUR"));

    tag = classic(20);
    key(&tag, 0, true, "\xb4\xc1\x32\x43\x9e\xef");
    captured(&tag, 8, "\0\x12\x00", 3);
    captured(&tag, 9, "\0\xd2\x04", 3);
    captured(&tag, 10, "\x55", 1);
    check(&tag, 320, "MiZIP");
    assert(has(NFC_CARD_BALANCE, "12.34 EUR") && has(NFC_CARD_PREVIOUS_BALANCE, "0.18 EUR"));
    assert(flipper_nfc_profile_candidate(tag.uid, 4, 20, 2, 1, candidate) &&
           !memcmp(candidate, "\x70\xe3\x98\xfc\x31\x45", 6));

    tag = classic(64);
    key(&tag, 1, false, "\xc7\x8a\x3d\x0e\x1b\xcd");
    captured(&tag, 4, "\0\0\x04\xd2", 4);
    check(&tag, 1024, "WashCity");
    assert(has(NFC_CARD_BALANCE, "12.34 EUR"));

    memset(data, 0, sizeof data);
    tag = (board_nfc_tag_t){.kind = BOARD_NFC_A, .type = BOARD_NFC_T_ULTRALIGHT};
    memcpy(data + 16, "\x45\xd9\xb8\x17\xa2\xa4\xba", 7);
    data[32] = 5;
    check(&tag, 36, "All-In-One");
    assert(has(NFC_CARD_NUMBER, "2172267083") && has(NFC_CARD_RIDES, "5"));
    check(&tag, 24, "All-In-One");
    assert(profile.count == 1);

    tag = (board_nfc_tag_t){
        .kind = BOARD_NFC_ST25TB, .blocks = 128, .system_otp_read = true, .system_otp = 0xfeffffff};
    memset(data, 255, sizeof data);
    memcpy(data + 28, "\x12\x34\x56\x78\x29\x02\x24\x00", 8);
    check(&tag, 36, "MyKey");
    assert(has(NFC_CARD_PRODUCTION, "2024-02-29") && has(NFC_CARD_NUMBER, "12345678"));
    data[32] = 0x30;
    check(&tag, 36, NULL);

    tag = (board_nfc_tag_t){.kind = BOARD_NFC_F, .uid_len = 8, .protocol_data = {0, 0xf1}};
    memset(data, 0xff, sizeof data);
    memcpy(data, "\0\0\x48\xb6\xd8\xec\x38\x51\xf1\xbf\xe7\x78\x21\x9e\x63\xd5\xde\xaf", 18);
    memset(data + 18 * NFC_F_RECORD_BYTES, 0, 18);
    data[18 * NFC_F_RECORD_BYTES + 11] = 0x78;
    check(&tag, NFC_F_DUMP_BYTES, "Amusement IC");
    assert(has(NFC_CARD_TYPE, "SEGA Aime") && has(NFC_CARD_ACCESS_CODE, "5012 3456 7890 1234 5678"));
    data[0] = 1;
    check(&tag, NFC_F_DUMP_BYTES, "Amusement IC");
    assert(profile.count == 1);
    puts("NFC card profiles and sector-specific key vectors passed");
}
