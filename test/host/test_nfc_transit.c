#include "nfc_file.h"
#include "nfc_memory.h"
#include "nfc_transit.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint8_t dump[NFC_DUMP_MAX];

static void check_date(nfc_transit_date_t d, unsigned year, unsigned month, unsigned day)
{
    if (d.year != year || d.month != month || d.day != day) {
        fprintf(stderr, "Expected %04u-%02u-%02u, got %04u-%02u-%02u\n", year, month, day, d.year, d.month,
            d.day);
    }
    assert(d.year == year && d.month == month && d.day == day);
}

static board_nfc_tag_t classic_sample(unsigned blocks)
{
    memset(dump, 0, blocks * 16u);
    return (board_nfc_tag_t){.kind = BOARD_NFC_A,
        .type = BOARD_NFC_T_CLASSIC,
        .blocks = blocks,
        .block_size = 16,
        .uid_len = 4,
        .uid = {1, 2, 3, 4}};
}

static void sample_block(board_nfc_tag_t *tag, unsigned block, const char *data, unsigned size)
{
    assert(block < 64 && size <= 16);
    tag->valid_blocks[0] |= UINT64_C(1) << block;
    memcpy(dump + 16 * block, data, size);
}

static void sample_key(board_nfc_tag_t *tag, unsigned sector, const char *key)
{
    tag->key_a_mask |= UINT64_C(1) << sector;
    memcpy(dump + 16 * (sector * 4 + 3), key, 6);
}

static void more_classic(void)
{
    nfc_transit_t result;
    board_nfc_tag_t tag = classic_sample(64);
    sample_key(&tag, 1, "\x5e\xc3\x9b\x02\x2f\x2b");
    sample_block(&tag, 5, "\x00\x16", 2);
    sample_block(&tag, 6, "\x00\x15", 2);
    sample_block(&tag, 9, "\x00\x00\x00\x00\x00\x00\x20", 7); /* Stale purse. */
    sample_block(&tag, 12, "\x11\x00\x00\x00\x00\x00\x08\x05\x20", 9);
    sample_block(&tag, 13, "\x00\x02\x01\x48\x00\x09\xa4", 7);
    nfc_transit_parse(&tag, dump, 1024, &result);
    assert(
        result.profile == TRANSIT_CHARLIE && result.count == 4 && !strcmp(result.card_number, "5-16909060"));
    assert(result.rows[0].number == 1234 && result.rows[1].number == 20);
    check_date(result.rows[2].date, 2004, 1, 1);
    check_date(result.rows[3].date, 2004, 12, 31);
    tag.valid_blocks[0] &= ~(UINT64_C(1) << 6);
    nfc_transit_parse(&tag, dump, 1024, &result);
    assert(result.profile == TRANSIT_CHARLIE && !result.count);

    tag = classic_sample(64);
    sample_block(&tag, 1, "\x00\x16\x18\x1a\x1b\x1c\x1d\x1e\x1f\x5a\x5b\x20\x21\x22\x23", 15);
    sample_block(&tag, 4, "\x00\x00\x90\x01", 4);
    sample_block(&tag, 5, "\x00\x00\x34\x80", 4);
    dump[5 * 16 + 13] = 1;
    sample_block(&tag, 6, "\x00\x00\x00\x00\x7a\xb7\x24\x01", 8);
    nfc_transit_parse(&tag, dump, 1024, &result);
    assert(result.profile == TRANSIT_GO_CARD && result.count == 2 && result.rows[0].number == -52);
    check_date(result.rows[1].date, 2027, 11, 26);
    assert(result.rows[1].date.hour == 9 && result.rows[1].date.minute == 45);
    dump[16 + 2] ^= 1;
    nfc_transit_parse(&tag, dump, 1024, &result);
    assert(result.profile == TRANSIT_NONE);

    tag = classic_sample(64);
    sample_key(&tag, 1, "\x9c\x61\x65\x85\xe2\x6d");
    sample_block(&tag, 5, "\xf4\x01", 2);
    nfc_transit_parse(&tag, dump, 1024, &result);
    assert(result.profile == TRANSIT_METROMONEY && result.count == 1 && result.rows[0].number == 400);
    assert(!strcmp(result.card_number, "67305985"));

    tag = classic_sample(64);
    sample_key(&tag, 0, "\x20\x31\xd1\xe5\x7a\x3b");
    sample_block(&tag, 1, "\x00\x00\x00\x00\x00\x00\x00\x12\x34\x56\x78", 11);
    sample_block(&tag, 14, "\x00\x00\x00\x00\x00\x00\x00\xd2\x04", 9);
    sample_block(&tag, 40, "\x01\x00\x00\x80\x51\x01\x00\x00\x00\x00\x00\x00\x00\x7d\x00", 15);
    nfc_transit_parse(&tag, dump, 1024, &result);
    assert(result.profile == TRANSIT_SMARTRIDER && result.count == 2 && result.rows[0].number == 1234);
    assert(!strcmp(result.card_number, "SR012345678") && result.rows[1].number == -125);
    check_date(result.rows[1].date, 2000, 1, 2);

    tag = classic_sample(256);
    sample_key(&tag, 4, "\xe5\x6a\xc1\x27\xdd\x45");
    sample_key(&tag, 8, "\xa7\x3f\x5d\xc1\xd3\x33");
    sample_block(&tag, 16, "\x38\x18\x00\x00", 4);
    nfc_transit_parse(&tag, dump, 4096, &result);
    assert(result.profile == TRANSIT_TWO_CITIES && result.count == 1 && result.rows[0].number == 6200);
    assert(result.rows[0].section == TRANSIT_PODOROZHNIK_WALLET);

    tag = classic_sample(64);
    sample_block(&tag, 32, "\x12\x34\x56\x78\xed\xcb\xa9\x87", 8);
    sample_block(&tag, 33, "\x00\x36\x64\x00\x00\x00\x00\x00\x00\x12\x34\x56", 12);
    sample_block(&tag, 34, "\x35\x7e\x00\x00\x00\x00\x35\x41\x00\x14\x25", 11);
    nfc_transit_parse(&tag, dump, 1024, &result);
    assert(result.profile == TRANSIT_UMARSH && result.count == 4 && result.rows[0].number == 2037);
    assert(!strcmp(result.card_number, "1193046"));
    check_date(result.rows[1].date, 2027, 3, 4);
    check_date(result.rows[2].date, 2026, 11, 30);
    check_date(result.rows[3].date, 2026, 10, 1);
    tag.valid_blocks[0] &= ~(UINT64_C(1) << 34);
    nfc_transit_parse(&tag, dump, 1024, &result);
    assert(result.profile == TRANSIT_NONE);
}

int main(int argc, char **argv)
{
    assert(argc == 35);
    board_nfc_tag_t tag;
    size_t size;
    nfc_transit_t result;
    assert(nfc_file_load(argv[1], &tag, dump, sizeof dump, &size));
    nfc_transit_parse(&tag, dump, size, &result);
    assert(result.profile == TRANSIT_BIP && !strcmp(result.card_number, "123456789"));
    assert(result.count == 5 && result.rows[0].field == TRANSIT_BALANCE && result.rows[0].number == 12345);
    assert(result.rows[1].field == TRANSIT_TRANSFER_END && result.rows[1].date.second == 45);
    assert(result.rows[2].field == TRANSIT_TOP_UP && result.rows[2].number == 2000);
    assert(result.rows[3].field == TRANSIT_FARE && result.rows[3].number == 830 &&
           result.rows[3].date.hour == 9);
    assert(result.rows[4].field == TRANSIT_FARE && result.rows[4].number == 800);
    /* Negative sample from the Bip! study, figure 5.4. */
    const uint8_t debit[] = {
        0x6e, 0, 0, 0xc0, 0x91, 0xff, 0xff, 0x3f, 0x6e, 0, 0, 0xc0, 0x31, 0xce, 0x31, 0xce};
    memcpy(dump + 33 * 16, debit, sizeof debit);
    nfc_transit_parse(&tag, dump, size, &result);
    assert(result.rows[0].field == TRANSIT_BALANCE && result.rows[0].number == -110);
    dump[33 * 16 + 8] ^= 1;
    nfc_transit_parse(&tag, dump, size, &result);
    assert(result.rows[0].field == TRANSIT_TRANSFER_END);
    tag.valid_blocks[0] &= ~(UINT64_C(1) << 33);
    nfc_transit_parse(&tag, dump, size, &result);
    assert(
        result.profile == TRANSIT_BIP && result.count == 4 && result.rows[0].field == TRANSIT_TRANSFER_END);
    tag.key_b_mask = 0;
    nfc_transit_parse(&tag, dump, size, &result);
    assert(result.profile == TRANSIT_NONE && !result.count);

    assert(nfc_file_load(argv[2], &tag, dump, sizeof dump, &size));
    nfc_transit_parse(&tag, dump, size, &result);
    assert(result.profile == TRANSIT_TROIKA && result.count == 6);
    assert(result.rows[0].section == TRANSIT_METRO && result.rows[0].field == TRANSIT_BALANCE &&
           result.rows[0].number == 4321);
    assert(result.rows[2].section == TRANSIT_EDINY && result.rows[2].field == TRANSIT_TRIPS_LEFT &&
           result.rows[2].number == 7);
    check_date(result.rows[3].date, 2024, 2, 29);
    check_date(result.rows[4].date, 2024, 3, 1);
    tag.valid_blocks[0] &= ~(UINT64_C(1) << 33);
    nfc_transit_parse(&tag, dump, size, &result);
    assert(result.count == 4 && result.rows[0].section == TRANSIT_EDINY);
    const uint8_t troika_4k_key[] = {0xa7, 0x3f, 0x5d, 0xc1, 0xd3, 0x33};
    memcpy(dump + 16 * 35, troika_4k_key, sizeof troika_4k_key);
    tag.blocks = 256;
    tag.key_a_mask = UINT64_C(1) << 8;
    nfc_transit_parse(&tag, dump, 4096, &result);
    assert(result.profile == TRANSIT_TROIKA && result.count == 4);

    assert(nfc_file_load(argv[3], &tag, dump, sizeof dump, &size));
    nfc_transit_parse(&tag, dump, size, &result);
    assert(result.profile == TRANSIT_OPAL && result.count == 3 && result.rows[0].number == -52);
    assert(result.rows[1].field == TRANSIT_WEEKLY && result.rows[1].number == 4);
    assert(result.rows[2].field == TRANSIT_LAST_TRANSACTION && result.rows[2].date.hour == 8 &&
           result.rows[2].date.minute == 12);
    check_date(result.rows[2].date, 2024, 2, 29);

    assert(nfc_file_load(argv[4], &tag, dump, sizeof dump, &size));
    nfc_transit_parse(&tag, dump, size, &result);
    assert(result.profile == TRANSIT_ITSO && result.count == 1 &&
           !strcmp(result.card_number, "633597123456789012"));
    assert(result.rows[0].field == TRANSIT_EXPIRY);
    check_date(result.rows[0].date, 2032, 2, 29);
    /* The public file is absent in the truncated native capture. */
    nfc_transit_parse(&tag, dump, 10, &result);
    assert(result.profile == TRANSIT_NONE && !result.count && !result.card_number[0]);
    for (int i = 7; i <= 8; i++) {
        assert(nfc_file_load(argv[i], &tag, dump, sizeof dump, &size));
        nfc_transit_parse(&tag, dump, size, &result);
        assert(result.profile == TRANSIT_NONE && !result.count);
    }

    assert(nfc_file_load(argv[5], &tag, dump, sizeof dump, &size));
    nfc_transit_parse(&tag, dump, size, &result);
    assert(
        result.profile == TRANSIT_CLIPPER && result.count == 4 && !strcmp(result.card_number, "4123456789"));
    assert(result.rows[0].field == TRANSIT_BALANCE && result.rows[0].number == -52);
    assert(result.rows[1].field == TRANSIT_LAST_TRANSACTION && result.rows[1].date.hour == 16 &&
           result.rows[1].date.minute == 22);
    check_date(result.rows[1].date, 2024, 2, 29);
    assert(
        result.rows[2].field == TRANSIT_FARE && result.rows[2].number == 530 && result.rows[2].agency == 4);
    assert(result.rows[3].field == TRANSIT_FARE && result.rows[3].number == -25 &&
           result.rows[3].agency == 18 && result.rows[3].date.hour == 13 && result.rows[3].date.minute == 8);
    assert(nfc_file_load(argv[9], &tag, dump, sizeof dump, &size));
    nfc_transit_parse(&tag, dump, size, &result);
    assert(result.profile == TRANSIT_CLIPPER && !result.count && !strcmp(result.card_number, "4123456789"));
    assert(nfc_file_load(argv[10], &tag, dump, sizeof dump, &size));
    nfc_transit_parse(&tag, dump, size, &result);
    assert(result.profile == TRANSIT_CLIPPER && result.count == 18 && result.rows[17].number == -25);

    assert(nfc_file_load(argv[6], &tag, dump, sizeof dump, &size));
    nfc_transit_parse(&tag, dump, size, &result);
    assert(result.profile == TRANSIT_PODOROZHNIK && result.count == 5);
    assert(result.rows[0].field == TRANSIT_BALANCE && result.rows[0].number == 64321);
    assert(result.rows[1].field == TRANSIT_TRIPS_USED && result.rows[1].number == 11);
    assert(result.rows[2].field == TRANSIT_LAST_RIDE && result.rows[2].date.hour == 8 &&
           result.rows[2].date.minute == 12);
    check_date(result.rows[2].date, 2024, 2, 29);
    assert(result.rows[3].field == TRANSIT_FARE && result.rows[3].number == 6700);
    assert(result.rows[4].field == TRANSIT_TOP_UP && result.rows[4].number == 125050 &&
           result.rows[4].date.hour == 18 && result.rows[4].date.minute == 15);
    check_date(result.rows[4].date, 2024, 2, 28);
    tag.valid_blocks[0] &= ~(UINT64_C(1) << 21);
    tag.blocks = 256;
    nfc_transit_parse(&tag, dump, 4096, &result);
    assert(result.profile == TRANSIT_PODOROZHNIK && result.count == 2);
    tag.key_a_mask = 0;
    nfc_transit_parse(&tag, dump, 4096, &result);
    assert(result.profile == TRANSIT_NONE && !result.count);

    assert(nfc_file_load(argv[11], &tag, dump, sizeof dump, &size));
    nfc_transit_parse(&tag, dump, size, &result);
    assert(result.profile == TRANSIT_MYKI && !result.count && !strcmp(result.card_number, "308425246801359"));

    assert(nfc_file_load(argv[12], &tag, dump, sizeof dump, &size));
    nfc_transit_parse(&tag, dump, size, &result);
    assert(result.profile == TRANSIT_TIANJIN && result.count == 2 && result.rows[0].number == 620);
    assert(result.rows[1].field == TRANSIT_SALE_DATE && result.rows[1].date.hour == 17 &&
           result.rows[1].date.minute == 43);
    check_date(result.rows[1].date, 2024, 2, 29);
    nfc_transit_parse(&tag, dump, 14 * 4, &result);
    assert(result.profile == TRANSIT_NONE);
    memcpy(dump + 11 * 4, dump + 13 * 4, 8);
    nfc_transit_parse(&tag, dump, 13 * 4, &result);
    assert(result.profile == TRANSIT_TIANJIN);
    dump[11 * 4 + 1] ^= 1;
    nfc_transit_parse(&tag, dump, 13 * 4, &result);
    assert(result.profile == TRANSIT_NONE);

    assert(nfc_file_load(argv[13], &tag, dump, sizeof dump, &size));
    nfc_transit_parse(&tag, dump, size, &result);
    assert(result.profile == TRANSIT_MOSCOW_SOCIAL && !strcmp(result.card_number, "9643907712345678900"));
    assert(result.count == 7 && result.rows[0].field == TRANSIT_EXPIRY);
    check_date(result.rows[0].date, 2028, 12, 0);
    assert(result.rows[1].section == TRANSIT_METRO && result.rows[1].number == 4321);
    assert(result.rows[3].section == TRANSIT_GROUND && result.rows[3].number == 7);
    tag.valid_blocks[0] &= ~(UINT64_C(1) << 17);
    tag.blocks = 256;
    nfc_transit_parse(&tag, dump, 4096, &result);
    assert(result.profile == TRANSIT_MOSCOW_SOCIAL && result.count == 3);
    dump[60 * 16 + 10] ^= 0x10;
    nfc_transit_parse(&tag, dump, 4096, &result);
    assert(result.profile == TRANSIT_NONE && !result.card_number[0]);

    assert(nfc_file_load(argv[14], &tag, dump, sizeof dump, &size));
    nfc_transit_parse(&tag, dump, size, &result);
    assert(result.profile == TRANSIT_ZARAGOZA_BUS && result.count == 4 &&
           !strcmp(result.card_number, "BE031234"));
    assert(result.rows[0].field == TRANSIT_BALANCE && result.rows[0].number == 9235);
    assert(result.rows[1].field == TRANSIT_TOP_UP && result.rows[1].number == 5000);
    assert(result.rows[2].field == TRANSIT_FARE && result.rows[2].number == 550 &&
           result.rows[2].date.hour == 16);
    assert(result.rows[3].date.hour == 15);
    check_date(result.rows[1].date, 2026, 2, 14);
    dump[8 * 16] ^= 1;
    nfc_transit_parse(&tag, dump, size, &result);
    assert(result.rows[0].field == TRANSIT_BALANCE && result.rows[0].number == 9235);
    tag.valid_blocks[0] &= ~(UINT64_C(1) << 9);
    nfc_transit_parse(&tag, dump, size, &result);
    assert(result.count == 3 && result.rows[0].field == TRANSIT_TOP_UP);
    dump[1 * 16 + 15] ^= 1;
    nfc_transit_parse(&tag, dump, size, &result);
    assert(result.profile == TRANSIT_NONE);

    assert(nfc_file_load(argv[15], &tag, dump, sizeof dump, &size));
    nfc_transit_parse(&tag, dump, size, &result);
    assert(result.profile == TRANSIT_LAZO && result.count == 2 && !strcmp(result.card_number, "CT420137"));
    assert(result.rows[0].field == TRANSIT_BALANCE && result.rows[0].number == 5000);
    assert(result.rows[1].field == TRANSIT_RIDE && result.rows[1].date.hour == 22 &&
           result.rows[1].date.minute == 44);
    check_date(result.rows[1].date, 2026, 8, 24);

    assert(nfc_file_load(argv[16], &tag, dump, sizeof dump, &size));
    nfc_transit_parse(&tag, dump, size, &result);
    assert(result.profile == TRANSIT_ZARAGOZA_BUS && result.count == 5 &&
           !strcmp(result.card_number, "BP876543"));
    assert(result.rows[0].field == TRANSIT_RIDE);
    assert(result.rows[1].section == TRANSIT_PASS_1 && result.rows[1].field == TRANSIT_VALID_FROM);
    check_date(result.rows[1].date, 2026, 2, 15);
    check_date(result.rows[2].date, 2026, 3, 16);
    assert(result.rows[3].section == TRANSIT_PASS_2);
    check_date(result.rows[4].date, 2026, 4, 30);

    assert(nfc_file_load(argv[17], &tag, dump, sizeof dump, &size));
    nfc_transit_parse(&tag, dump, size, &result);
    assert(result.profile == TRANSIT_RENFE_VALENCIA && result.count == 1);
    assert(result.rows[0].field == TRANSIT_TRIPS_LEFT && result.rows[0].number == 7);
    dump[5 * 16 + 4] = 0;
    nfc_transit_parse(&tag, dump, size, &result);
    assert(result.count == 1 && result.rows[0].number == 0);
    tag.valid_blocks[0] &= ~(UINT64_C(1) << 5);
    nfc_transit_parse(&tag, dump, size, &result);
    assert(result.profile == TRANSIT_RENFE_VALENCIA && !result.count);
    tag.key_a_mask &= ~(UINT64_C(1) << 2);
    nfc_transit_parse(&tag, dump, size, &result);
    assert(result.profile == TRANSIT_NONE);

    assert(nfc_file_load(argv[18], &tag, dump, sizeof dump, &size));
    nfc_transit_parse(&tag, dump, size, &result);
    assert(result.profile == TRANSIT_TMOBILITAT && !strcmp(result.card_number, "012345678DZ"));
    tag.ats[5] = 0x04;
    tag.ats[6] = 0x09; /* T-money has the same protocol. */
    nfc_transit_parse(&tag, dump, size, &result);
    assert(result.profile == TRANSIT_NONE);
    tag.ats[5] = 0x2a;
    tag.ats[6] = 0x26;
    tag.ats_len = tag.ats[0] = 6;
    nfc_transit_parse(&tag, dump, size, &result);
    assert(result.profile == TRANSIT_NONE);

    assert(nfc_file_load(argv[19], &tag, dump, sizeof dump, &size));
    assert(tag.files == 12 && !tag.files_read && tag.protected_content);
    nfc_transit_parse(&tag, dump, size, &result);
    assert(result.profile == TRANSIT_CRTM && !result.count);
    for (int i = 20; i <= 21; i++) {
        assert(nfc_file_load(argv[i], &tag, dump, sizeof dump, &size));
        nfc_transit_parse(&tag, dump, size, &result);
        assert(result.profile == TRANSIT_NONE);
    }
    assert(nfc_file_load(argv[22], &tag, dump, sizeof dump, &size));
    nfc_transit_parse(&tag, dump, size, &result);
    assert(result.profile == TRANSIT_RENFE && result.count == 3 && result.rows[0].number == 8);
    check_date(result.rows[1].date, 2026, 2, 1);
    check_date(result.rows[2].date, 2026, 4, 30);
    tag.key_a_mask = 0;
    nfc_transit_parse(&tag, dump, size, &result);
    assert(result.profile == TRANSIT_NONE);

    assert(nfc_file_load(argv[23], &tag, dump, sizeof dump, &size));
    nfc_transit_parse(&tag, dump, size, &result);
    assert(result.profile == TRANSIT_INTERTIC && result.count == 3 && result.rows[0].number == 0);
    check_date(result.rows[1].date, 2028, 6, 8);
    check_date(result.rows[2].date, 2025, 9, 2);
    assert(result.rows[2].date.hour == 17 && result.rows[2].date.minute == 11);
    nfc_transit_parse(&tag, dump, size - 4, &result);
    assert(result.profile == TRANSIT_NONE);

    assert(nfc_file_load(argv[24], &tag, dump, sizeof dump, &size));
    nfc_transit_parse(&tag, dump, size, &result);
    assert(result.profile == TRANSIT_NOL && !strcmp(result.card_number, "1234567890"));
    assert(nfc_file_load(argv[25], &tag, dump, sizeof dump, &size));
    nfc_transit_parse(&tag, dump, size, &result);
    assert(result.profile == TRANSIT_TMONEY && result.count == 1 && result.rows[0].number == 4400);
    nfc_transit_parse(&tag, NULL, 0, &result);
    assert(result.profile == TRANSIT_NONE);

    assert(nfc_file_load(argv[26], &tag, dump, sizeof dump, &size));
    nfc_transit_parse(&tag, dump, size, &result);
    assert(result.profile == TRANSIT_JAPAN_IC && result.count == 3 && result.rows[0].number == 27);
    check_date(result.rows[1].date, 2024, 10, 19);
    check_date(result.rows[2].date, 2024, 10, 7);
    assert(nfc_file_load(argv[27], &tag, dump, sizeof dump, &size));
    nfc_transit_parse(&tag, dump, size, &result);
    assert(result.profile == TRANSIT_OCTOPUS && result.count == 1 && result.rows[0].number == 5060);

    const nfc_transit_profile_t calypso[] = {TRANSIT_NAVIGO, TRANSIT_OPUS, TRANSIT_RAV_KAV};
    for (int i = 28; i < 31; i++) {
        assert(nfc_file_load(argv[i], &tag, dump, sizeof dump, &size));
        nfc_transit_parse(&tag, dump, size, &result);
        assert(result.profile == calypso[i - 28] && result.count == (i == 30 ? 2 : 1));
        check_date(result.rows[result.count - 1].date, 2027, 2, 13);
    }
    assert(nfc_file_load(argv[31], &tag, dump, sizeof dump, &size));
    nfc_transit_parse(&tag, dump, size, &result);
    assert(result.profile == TRANSIT_NONE);
    for (int i = 32; i < 35; i++) {
        assert(nfc_file_load(argv[i], &tag, dump, sizeof dump, &size));
        nfc_transit_parse(&tag, dump, size, &result);
        bool rav = i == 34;
        unsigned event = rav ? 3 : 1;
        assert(result.profile == calypso[i - 32] && result.count == (rav ? 6 : i == 32 ? 5 : 4));
        assert(result.rows[event].field == TRANSIT_TRANSACTION && result.rows[event].date.timed);
        check_date(result.rows[event].date, 2024, 2, 24);
        assert(result.rows[event].date.hour == 15 && result.rows[event].date.minute == 18);
        assert(result.rows[event + 1].field == TRANSIT_VALID_FROM &&
               result.rows[event + 2].field == TRANSIT_VALID_TO);
        check_date(result.rows[event + 1].date, 2024, 2, 1);
        check_date(result.rows[event + 2].date, 2024, 2, 29);
        if (i == 32) {
            assert(result.count == 5 && result.rows[2].section == TRANSIT_CALYPSO_PASS_2);
            assert(result.rows[4].field == TRANSIT_TRIPS_LEFT && result.rows[4].number == 7);
        }
        if (rav) {
            assert(result.rows[2].field == TRANSIT_BALANCE && result.rows[2].number == 5025);
        }
    }
    more_classic();
    puts("Transit: 29 profiles with independent vectors passed");
    return 0;
}
