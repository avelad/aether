#include "flipper_nfc_felica.h"
#include "flipper_nfc_file.h"
#include "nfc_file.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const uint8_t idm[] = {0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef};
static const uint8_t key[] = {
    0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x1e, 0x1f};
static const uint8_t rc[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
/* OpenSSL des-ede-cbc with the Sony byte order and independent prefixes
 * 820090009100FFFF (read) and 0102030092009100 (STATE write). */
static const uint8_t read_mac[] = {0xd0, 0x1f, 0x94, 0x6d, 0x3a, 0x41, 0xd4, 0x1e};
static const uint8_t write_mac[] = {0x9a, 0xf0, 0xd2, 0xbe, 0x6d, 0xf5, 0x5f, 0xec};
static const uint8_t rc_write[] = {32, 8, 1, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef, 1, 9, 0, 1, 0x80, 0x80,
    0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
/* The LEN of a one-block write includes the 16-byte header and data. */
static const uint8_t challenge_read[] = {
    20, 6, 1, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef, 1, 0x0b, 0, 3, 0x80, 0x82, 0x80, 0x90, 0x80, 0x91};
static const uint8_t state_read[] = {
    16, 6, 1, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef, 1, 0x0b, 0, 1, 0x80, 0x92};
static const uint8_t addresses[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 0x80, 0x81, 0x82, 0x83,
    0x84, 0x85, 0x86, 0x87, 0x88, 0x90, 0x91, 0x92, 0xa0};

typedef struct {
    unsigned frames, slot;
    bool unlock, bad_mac;
} Transcript;
static bool exchange(
    void *opaque, const uint8_t *tx, size_t length, uint8_t *rx, size_t cap, size_t *received)
{
    Transcript *test = opaque;
    assert(cap >= 61 && tx[0] == length && !memcmp(tx + 2, idm, 8) && tx[10] == 1);
    unsigned frame = test->frames++;
    memset(rx, 0, cap);
    rx[1] = tx[1] + 1;
    memcpy(rx + 2, idm, 8);
    unsigned size = 12;
    if (test->unlock && frame < 4) {
        switch (frame) {
        case 0:
            assert(length == sizeof rc_write && !memcmp(tx, rc_write, length));
            break;
        case 1:
            assert(length == sizeof challenge_read && !memcmp(tx, challenge_read, length));
            size = 61;
            rx[12] = 3;
            memcpy(rx + 13, idm, 8);
            memcpy(rx + 21, rc, 8);
            rx[29] = 1;
            rx[30] = 2;
            rx[31] = 3;
            memcpy(rx + 45, read_mac, 8);
            if (test->bad_mac) {
                rx[45] ^= 1;
            }
            break;
        case 2:
            assert(
                length == 50 && tx[1] == 8 && tx[13] == 2 && tx[15] == 0x92 && tx[17] == 0x91 && tx[18] == 1);
            assert(!memcmp(tx + 34, write_mac, 8) && tx[42] == 1 && tx[43] == 2 && tx[44] == 3);
            break;
        case 3:
            assert(length == sizeof state_read && !memcmp(tx, state_read, length));
            size = 29;
            rx[12] = 1;
            rx[13] = 1;
            break;
        }
    } else {
        if (test->slot == 15 || test->slot == 22) {
            test->slot++;
        }
        assert(length == 16 && tx[1] == 6 && tx[11] == 0x0b && tx[13] == 1 && tx[14] == 0x80 &&
               tx[15] == addresses[test->slot++]);
        if (!test->unlock && tx[15] == 0x91) {
            rx[10] = 1;
            rx[11] = 0xb2;
        } else {
            size = 29;
            rx[12] = 1;
            memset(rx + 13, tx[15], 16);
        }
    }
    rx[0] = size;
    *received = size;
    return true;
}

typedef struct {
    unsigned frame;
    bool wrong_id;
    const board_nfc_tag_t *tag;
} TransitTranscript;
static bool transit_exchange(
    void *opaque, const uint8_t *tx, size_t length, uint8_t *rx, size_t cap, size_t *received)
{
    TransitTranscript *t = opaque;
    assert(cap >= 29);
    memset(rx, 0, cap);
    switch (t->frame++) {
    case 0: {
        const uint8_t poll[] = {6, 0, 0, 3, 1, 0};
        assert(length == sizeof poll && !memcmp(tx, poll, length));
        rx[0] = 20;
        rx[1] = 1;
        memcpy(rx + 2, idm, 8);
        memcpy(rx + 10, t->tag->protocol_data, 8);
        if (t->wrong_id) {
            rx[2] ^= 0x80;
        }
        rx[19] = 3;
        break;
    }
    case 1:
        if (t->wrong_id) {
            const uint8_t octopus[] = {6, 0, 0x80, 8, 1, 0};
            assert(length == sizeof octopus && !memcmp(tx, octopus, length));
            return false;
        }
        assert(length == 16 && tx[11] == 0x0f && tx[12] == 9 && tx[14] == 0x80 && !tx[15]);
        rx[0] = 29;
        rx[1] = 7;
        memcpy(rx + 2, idm, 8);
        rx[12] = 1;
        memcpy(rx + 13, "\x16\x01\x00\x00\x31\x53\x01\x07\x01\x37\x1b\x00\x00\x00\x0f\x00", 16);
        break;
    default:
        assert(length == 16 && tx[11] == 0x0f && tx[12] == 9 && tx[15] == 1);
        return false;
    }
    *received = rx[0];
    return true;
}

static void transit_standard(void)
{
    board_nfc_tag_t tag = {.kind = BOARD_NFC_F, .uid_len = 8, .protocol_data = {0, 0xa2}};
    memcpy(tag.uid, idm, 8);
    uint8_t dump[NFC_F_TRANSIT_BLOCKS * NFC_F_BLOCK_BYTES], decoded[sizeof dump], *text = NULL;
    TransitTranscript transcript = {.wrong_id = true, .tag = &tag};
    volatile bool stop = false;
    assert(!flipper_felica_transit_capture(&tag, dump, sizeof dump, transit_exchange, &transcript, &stop));
    assert(transcript.frame == 2 && !tag.felica_system);
    transcript = (TransitTranscript){.tag = &tag};
    size_t length =
        flipper_felica_transit_capture(&tag, dump, sizeof dump, transit_exchange, &transcript, &stop);
    assert(
        length == 16 && tag.felica_system == NFC_F_JAPAN_SYSTEM && tag.blocks == 1 && transcript.frame == 3);
    assert(!flipper_felica_emulatable(&tag, dump, length));
    size_t text_size = 0;
    assert(flipper_nfc_file_encode(&tag, dump, length, &text, &text_size));
    memset(decoded, 0, sizeof decoded);
    assert(flipper_nfc_file_decode(text, text_size, &tag, decoded, sizeof decoded, &length));
    assert(length == 16 && tag.felica_system == NFC_F_JAPAN_SYSTEM && !memcmp(dump, decoded, length));
    free(text);
    stop = true;
    assert(!flipper_felica_transit_capture(&tag, dump, sizeof dump, transit_exchange, &transcript, &stop));
    assert(transcript.frame == 3);
}

int main(int argc, char **argv)
{
    assert(argc == 4);
    transit_standard();
    board_nfc_tag_t tag;
    uint8_t dump[NFC_F_DUMP_BYTES];
    size_t size = 0;
    assert(!nfc_file_load(argv[2], &tag, dump, sizeof dump, &size));
    assert(!nfc_file_load(argv[3], &tag, dump, sizeof dump, &size));
    assert(nfc_file_load(argv[1], &tag, dump, sizeof dump, &size));
    assert(tag.kind == BOARD_NFC_F && flipper_felica_lite_s(&tag) && !tag.felica_key_known);
    assert(size == 504 && tag.felica_blocks_read == 25);
    assert(dump[20 * 18 + 2] == 0x88 && dump[20 * 18 + 3] == 0xb4 && !flipper_felica_block_read(dump, 25));
    assert(flipper_felica_emulatable(&tag, dump, size));
    for (unsigned i = 0; i < 28; i++) {
        assert(flipper_felica_address(i) == addresses[i]);
    }

    Transcript transcript = {0};
    board_nfc_tag_t captured = tag;
    uint8_t read_dump[NFC_F_DUMP_BYTES];
    volatile bool stop = false;
    assert(flipper_felica_capture(&captured, read_dump, NULL, NULL, exchange, &transcript, &stop, NULL));
    assert(transcript.frames == 26 && captured.felica_blocks_read == 25 && read_dump[25 * 18 + 1] == 0xb2);
    transcript = (Transcript){.unlock = true};
    assert(flipper_felica_capture(&captured, read_dump, key, rc, exchange, &transcript, &stop, NULL));
    assert(transcript.frames == 30 && captured.felica_key_known && captured.felica_blocks_read == 26);
    assert(!memcmp(read_dump + 22 * 18 + 2, key, 16));
    transcript = (Transcript){.unlock = true, .bad_mac = true};
    assert(!flipper_felica_capture(&captured, read_dump, key, rc, exchange, &transcript, &stop, NULL));
    assert(transcript.frames == 2);
    stop = true;
    transcript = (Transcript){0};
    assert(!flipper_felica_capture(&captured, read_dump, NULL, NULL, exchange, &transcript, &stop, NULL));
    assert(!transcript.frames);

    flipper_felica_card_t card = {.tag = &tag};
    memcpy(card.memory, dump, sizeof dump);
    const uint8_t poll[] = {6, 0, 0x88, 0xb4, 1, 0};
    uint8_t reply[80];
    assert(flipper_felica_respond(&card, poll, sizeof poll, reply, sizeof reply) == 20);
    assert(reply[1] == 1 && !memcmp(reply + 2, idm, 8) && reply[11] == 0xf1 && reply[18] == 0x88 &&
           reply[19] == 0xb4);
    uint8_t read[] = {16, 6, 1, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef, 1, 0x0b, 0, 1, 0x80, 0};
    assert(flipper_felica_respond(&card, read, sizeof read, reply, sizeof reply) == 29);
    for (unsigned i = 0; i < 16; i++) {
        assert(reply[13 + i] == i);
    }
    read[15] = 0x91;
    assert(flipper_felica_respond(&card, read, sizeof read, reply, sizeof reply) == 12 && reply[10]);
    assert(flipper_felica_respond(&card, rc_write, sizeof rc_write, reply, sizeof reply) == 12 && reply[10]);

    tag.felica_key_known = true;
    memcpy(card.memory + 22 * 18 + 2, key, 16);
    card.memory[23 * 18 + 2 + 6] = 1; // SPAD0 requires authentication.
    assert(flipper_felica_respond(&card, rc_write, sizeof rc_write, reply, sizeof reply) == 12 && !reply[10]);
    assert(flipper_felica_respond(&card, challenge_read, sizeof challenge_read, reply, sizeof reply) == 61);
    assert(!memcmp(reply + 45, read_mac, 8));
    uint8_t write[50] = {
        50, 8, 1, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef, 1, 9, 0, 2, 0x80, 0x92, 0x80, 0x91, 1};
    memcpy(write + 34, write_mac, 8);
    write[42] = 1;
    write[43] = 2;
    write[44] = 3;
    assert(flipper_felica_respond(&card, write, sizeof write, reply, sizeof reply) == 12 && !reply[10]);
    assert(flipper_felica_respond(&card, state_read, sizeof state_read, reply, sizeof reply) == 29 &&
           reply[13] == 1);
    read[15] = 0;
    assert(flipper_felica_respond(&card, read, sizeof read, reply, sizeof reply) == 29);
    flipper_felica_reset_session(&card);
    assert(flipper_felica_respond(&card, read, sizeof read, reply, sizeof reply) == 12 && reply[11] == 0xb1);
    read[2] = 0xff;
    assert(!flipper_felica_respond(&card, read, sizeof read, reply, sizeof reply));

    uint8_t *file;
    memcpy(dump + 22 * 18 + 2, key, 16);
    assert(flipper_nfc_file_encode(&tag, dump, sizeof dump, &file, &size));
    assert(flipper_nfc_file_decode(file, size, &captured, read_dump, sizeof read_dump, &size));
    assert(captured.felica_key_known && !memcmp(read_dump, dump, sizeof dump));
    free(file);
    puts(
        "FeliCa Lite-S: native records, public and authenticated capture, independent 3DES and target frames "
        "passed");
    return 0;
}
