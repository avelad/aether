#include "flipper_nfc_felica.h"
#include <nfc/protocols/felica/felica.h>
#include <mbedtls/platform_util.h>
#include <string.h>

enum {
    RC_SLOT = 15,
    SYS_SLOT = 20,
    MC_SLOT = 23,
    WCNT_SLOT = 24,
    STATE_SLOT = 26
};

bool flipper_felica_lite_s(const board_nfc_tag_t *tag)
{
    return tag && tag->kind == BOARD_NFC_F && tag->uid_len == 8 &&
           (tag->protocol_data[1] == 0xf1 || tag->protocol_data[1] == 0xf2);
}

uint8_t flipper_felica_address(unsigned slot)
{
    if (slot < 15) {
        return slot;
    }
    if (slot < 24) {
        return 0x80 + slot - 15;
    }
    if (slot < 27) {
        return 0x90 + slot - 24;
    }
    return 0xa0;
}

static int block_slot(uint8_t address)
{
    for (unsigned i = 0; i < NFC_F_BLOCKS; ++i) {
        if (flipper_felica_address(i) == address) {
            return (int)i;
        }
    }
    return -1;
}

bool flipper_felica_block_read(const uint8_t *dump, unsigned slot)
{
    return dump && slot < NFC_F_BLOCKS &&
           !(dump[slot * NFC_F_RECORD_BYTES] | dump[slot * NFC_F_RECORD_BYTES + 1]);
}

unsigned flipper_felica_count(const uint8_t *dump)
{
    unsigned count = 0;
    for (unsigned slot = 0; slot < NFC_F_BLOCKS; ++slot) {
        if (slot != NFC_F_KEY_SLOT && slot != RC_SLOT && flipper_felica_block_read(dump, slot)) {
            ++count;
        }
    }
    return count;
}

static uint8_t *block(uint8_t *dump, unsigned slot)
{
    return dump + slot * NFC_F_RECORD_BYTES + 2;
}

bool flipper_felica_emulatable(const board_nfc_tag_t *tag, const uint8_t *dump, size_t length)
{
    return flipper_felica_lite_s(tag) && length == NFC_F_DUMP_BYTES &&
           flipper_felica_block_read(dump, SYS_SLOT) && flipper_felica_block_read(dump, MC_SLOT) &&
           flipper_felica_count(dump) > 2;
}

static size_t request(uint8_t *tx, const uint8_t idm[8], bool write, const uint8_t *addresses, unsigned count,
    const uint8_t *data)
{
    size_t length = 14 + count * 2 + (write ? count * 16 : 0);
    tx[0] = length;
    tx[1] = write ? 0x08 : 0x06;
    memcpy(tx + 2, idm, 8);
    tx[10] = 1;
    tx[11] = write ? 0x09 : 0x0b;
    tx[12] = 0;
    tx[13] = count;
    for (unsigned i = 0; i < count; ++i) {
        tx[14 + i * 2] = 0x80;
        tx[15 + i * 2] = addresses[i];
    }
    if (write) {
        memcpy(tx + 14 + count * 2, data, count * 16);
    }
    return length;
}

static bool exchange_blocks(const board_nfc_tag_t *tag, flipper_felica_exchange_t exchange, void *context,
    const uint8_t *addresses, unsigned count, const uint8_t *write, uint8_t *rx, const volatile bool *stop)
{
    uint8_t tx[80];
    size_t length = request(tx, tag->uid, write != NULL, addresses, count, write);
    size_t received = 0;
    if ((stop && *stop) || !exchange(context, tx, length, rx, 80, &received) || received < 12 ||
        received > 80 || rx[0] != received || rx[1] != (write ? 0x09 : 0x07) ||
        memcmp(rx + 2, tag->uid, 8) != 0) {
        return false;
    }
    if (rx[10] || rx[11]) {
        return received == 12;
    }
    if (write) {
        return received == 12;
    }
    return received == 13 + count * 16 && rx[12] == count;
}

uint16_t flipper_felica_transit_service(uint16_t system)
{
    switch (system) {
    case NFC_F_JAPAN_SYSTEM:
        return 0x090f;
    case NFC_F_OCTOPUS_SYSTEM:
        return 0x0117;
    default:
        return 0;
    }
}

size_t flipper_felica_transit_capture(board_nfc_tag_t *tag, uint8_t *dump, size_t capacity,
    flipper_felica_exchange_t exchange, void *context, const volatile bool *stop)
{
    if (!tag || tag->kind != BOARD_NFC_F || tag->uid_len != 8 || flipper_felica_lite_s(tag) || !dump ||
        capacity < NFC_F_BLOCK_BYTES || !exchange) {
        return 0;
    }
    static const uint16_t systems[] = {NFC_F_JAPAN_SYSTEM, NFC_F_OCTOPUS_SYSTEM};
    uint8_t rx[32];
    uint8_t tx[16];
    size_t got = 0;
    for (unsigned i = 0; i < sizeof systems / sizeof systems[0]; i++) {
        uint16_t system = systems[i];
        uint16_t service = flipper_felica_transit_service(system);
        const uint8_t poll[] = {6, 0, system >> 8, system, 1, 0};
        if (stop && *stop) {
            return 0;
        }
        if (!exchange(context, poll, sizeof poll, rx, sizeof rx, &got) || got != 20 || rx[0] != 20 ||
            rx[1] != 1 || memcmp(rx + 2, tag->uid, 8) != 0 || memcmp(rx + 10, tag->protocol_data, 8) != 0 ||
            rx[18] != poll[2] || rx[19] != poll[3]) {
            continue;
        }
        unsigned count = 0;
        unsigned limit = system == NFC_F_JAPAN_SYSTEM ? NFC_F_TRANSIT_BLOCKS : 1;
        for (; count < limit && (count + 1) * NFC_F_BLOCK_BYTES <= capacity; count++) {
            if (stop && *stop) {
                return 0;
            }
            uint8_t index = count;
            size_t length = request(tx, tag->uid, false, &index, 1, NULL);
            tx[11] = service;
            tx[12] = service >> 8;
            if (!exchange(context, tx, length, rx, sizeof rx, &got) || got != 29 || rx[0] != 29 ||
                rx[1] != 7 || memcmp(rx + 2, tag->uid, 8) != 0 || rx[10] || rx[11] || rx[12] != 1) {
                break;
            }
            memcpy(dump + count * NFC_F_BLOCK_BYTES, rx + 13, NFC_F_BLOCK_BYTES);
        }
        if (stop && *stop) {
            return 0;
        }
        if (count) {
            tag->felica_system = system;
            tag->blocks = count;
            tag->block_size = NFC_F_BLOCK_BYTES;
            return count * NFC_F_BLOCK_BYTES;
        }
    }
    return 0;
}

/* Use the pinned Flipper Lite-S crypto with bounded staging for its CBC
 * look-ahead. A write MAC consumes a block plus the counter/address prefix. */
static void state_mac(mbedtls_des3_context *des, const uint8_t sk[16], const uint8_t rc[16],
    const uint8_t counter[3], const uint8_t state[16], uint8_t mac[8])
{
    uint8_t padded[24] = {0};
    memcpy(padded, state, 16);
    felica_calculate_mac_write(des, sk, rc, counter, padded, mac);
}

static bool authenticate(const board_nfc_tag_t *tag, const uint8_t *key, const uint8_t *rc,
    flipper_felica_exchange_t exchange, void *context, const volatile bool *stop)
{
    const uint8_t read[] = {0x82, 0x90, 0x91};
    const uint8_t rc_address = 0x80;
    const uint8_t state_address = 0x92;
    const uint8_t write[] = {0x92, 0x91};
    uint8_t rx[80];
    uint8_t sk[16];
    uint8_t state[32] = {1};
    if (!exchange_blocks(tag, exchange, context, &rc_address, 1, rc, rx, stop) || rx[10] || rx[11] ||
        !exchange_blocks(tag, exchange, context, read, 3, NULL, rx, stop) || rx[10] || rx[11]) {
        return false;
    }
    mbedtls_des3_context des;
    mbedtls_des3_init(&des);
    felica_calculate_session_key(&des, key, rc, sk);
    bool ok = felica_check_mac(&des, sk, rc, read, 3, rx + 13);
    if (ok) {
        const uint8_t *counter = rx + 29;
        state_mac(&des, sk, rc, counter, state, state + 16);
        memcpy(state + 24, counter, 3);
        ok = exchange_blocks(tag, exchange, context, write, 2, state, rx, stop) && !rx[10] && !rx[11] &&
             exchange_blocks(tag, exchange, context, &state_address, 1, NULL, rx, stop) && !rx[10] &&
             !rx[11] && rx[13] == 1;
    }
    mbedtls_des3_free(&des);
    mbedtls_platform_zeroize(sk, sizeof sk);
    mbedtls_platform_zeroize(state, sizeof state);
    return ok;
}

bool flipper_felica_capture(board_nfc_tag_t *tag, uint8_t dump[NFC_F_DUMP_BYTES], const uint8_t *key,
    const uint8_t *challenge, flipper_felica_exchange_t exchange, void *context, const volatile bool *stop,
    volatile unsigned *progress)
{
    if (!flipper_felica_lite_s(tag) || !dump || !exchange || (key && !challenge)) {
        return false;
    }
    if (key && !authenticate(tag, key, challenge, exchange, context, stop)) {
        return false;
    }
    memset(dump, 0, NFC_F_DUMP_BYTES);
    for (unsigned slot = 0; slot < NFC_F_BLOCKS; ++slot) {
        uint8_t *record = dump + slot * NFC_F_RECORD_BYTES;
        record[0] = 0xff;
        if (stop && *stop) {
            return false;
        }
        if (slot == RC_SLOT || slot == NFC_F_KEY_SLOT) {
            continue;
        }
        uint8_t address = flipper_felica_address(slot);
        uint8_t rx[80];
        if (exchange_blocks(tag, exchange, context, &address, 1, NULL, rx, stop)) {
            record[0] = rx[10];
            record[1] = rx[11];
            if (!rx[10] && !rx[11]) {
                memcpy(record + 2, rx + 13, 16);
            }
        }
        if (progress) {
            *progress = (slot + 1) * 100 / NFC_F_BLOCKS;
        }
    }
    tag->felica_key_known = key != NULL;
    if (key) {
        memcpy(block(dump, NFC_F_KEY_SLOT), key, 16);
    }
    tag->blocks = NFC_F_BLOCKS;
    tag->block_size = 16;
    tag->felica_blocks_read = flipper_felica_count(dump);
    return !(stop && *stop) && tag->felica_blocks_read;
}

void flipper_felica_reset_session(flipper_felica_card_t *card)
{
    card->challenge_set = card->authenticated = false;
    mbedtls_platform_zeroize(card->challenge, sizeof card->challenge);
    mbedtls_platform_zeroize(card->session_key, sizeof card->session_key);
}

static size_t polling(
    const flipper_felica_card_t *card, const uint8_t *frame, size_t length, uint8_t *reply, size_t capacity)
{
    if (length != 6 || capacity < 20 || frame[4] > 2 || frame[5] > 15) {
        return 0;
    }
    const uint8_t *sys = card->memory + SYS_SLOT * NFC_F_RECORD_BYTES + 2;
    const uint8_t *mc = card->memory + MC_SLOT * NFC_F_RECORD_BYTES + 2;
    const uint8_t ndef[] = {0x12, 0xfc};
    if (mc[3] == 1 && frame[2] == ndef[0] && frame[3] == ndef[1]) {
        sys = ndef;
    }
    if ((frame[2] != 0xff && frame[2] != sys[0]) || (frame[3] != 0xff && frame[3] != sys[1])) {
        return 0;
    }
    reply[0] = frame[4] ? 20 : 18;
    reply[1] = 1;
    memcpy(reply + 2, card->tag->uid, 8);
    memcpy(reply + 10, card->tag->protocol_data, 8);
    if (frame[4] == 1) {
        memcpy(reply + 18, sys, 2);
    } else if (frame[4] == 2) {
        reply[18] = 0;
        reply[19] = 0x83;
    }
    return reply[0];
}

/* Write Without Encryption: the challenge (RC) or the external-authentication state, nothing else. */
static size_t felica_write(flipper_felica_card_t *card, const uint8_t *frame, size_t pos,
    const uint8_t *addresses, unsigned count, uint8_t *reply)
{
    reply[11] = 0xb1;
    if (!card->tag->felica_key_known) {
        return 12;
    }
    if (count == 1 && addresses[0] == 0x80) {
        flipper_felica_reset_session(card);
        memcpy(card->challenge, frame + pos, 16);
        mbedtls_des3_context des;
        mbedtls_des3_init(&des);
        felica_calculate_session_key(
            &des, block(card->memory, NFC_F_KEY_SLOT), card->challenge, card->session_key);
        mbedtls_des3_free(&des);
        card->challenge_set = true;
    } else if (count == 2 && addresses[0] == 0x92 && addresses[1] == 0x91 && card->challenge_set &&
               flipper_felica_block_read(card->memory, WCNT_SLOT)) {
        uint8_t *counter = block(card->memory, WCNT_SLOT);
        uint8_t mac[8];
        mbedtls_des3_context des;
        mbedtls_des3_init(&des);
        state_mac(&des, card->session_key, card->challenge, counter, frame + pos, mac);
        mbedtls_des3_free(&des);
        if (memcmp(mac, frame + pos + 16, 8) != 0 || memcmp(counter, frame + pos + 24, 3) != 0) {
            return 12;
        }
        card->authenticated = frame[pos] == 1;
        for (unsigned i = 0; i < 3; ++i) {
            if (++counter[i]) {
                break;
            }
        }
    } else {
        return 12;
    }
    reply[10] = reply[11] = 0;
    return 12;
}

/* Read Without Encryption into the reply; true when it ends in an error status. */
static bool read_blocks(
    flipper_felica_card_t *card, const uint8_t *addresses, unsigned count, uint8_t *reply, bool *mac_a)
{
    const uint8_t *mc = block(card->memory, MC_SLOT);
    for (unsigned i = 0; i < count; ++i) {
        const uint8_t address = addresses[i];
        const int slot = block_slot(address);
        uint8_t *data = reply + 13 + i * 16;
        reply[10] = 1u << i;
        reply[11] = 0xa8;
        if (slot < 0) {
            return true;
        }
        if (address == 0x80 || address == 0x87) {
            memset(data, 0, 16);
        } else if (address == 0x91 && i + 1 == count && i && card->challenge_set) {
            *mac_a = true;
            memset(data, 0, 16);
        } else {
            if (address == 0x91 || !flipper_felica_block_read(card->memory, slot)) {
                return true;
            }
            if (address <= 0x0e && (mc[6 + address / 8] & (1u << (address % 8))) && !card->authenticated) {
                reply[11] = 0xb1;
                return true;
            }
            memcpy(data, block(card->memory, slot), 16);
            if (slot == STATE_SLOT) {
                data[0] = card->authenticated;
            }
        }
    }
    return false;
}

size_t flipper_felica_respond(
    flipper_felica_card_t *card, const uint8_t *frame, size_t length, uint8_t *reply, size_t capacity)
{
    if (!card || !card->tag || !frame || !reply || length < 2 || frame[0] != length) {
        return 0;
    }
    if (frame[1] == 0) {
        return polling(card, frame, length, reply, capacity);
    }
    if (length < 14 || capacity < 12 || memcmp(frame + 2, card->tag->uid, 8) != 0 ||
        (frame[1] != 0x06 && frame[1] != 0x08)) {
        return 0;
    }

    const bool write = frame[1] == 0x08;
    reply[0] = 12;
    reply[1] = frame[1] + 1;
    memcpy(reply + 2, card->tag->uid, 8);
    reply[10] = 0xff;
    reply[11] = 0xa1;
    if (frame[10] != 1 || frame[12] != 0 || (frame[11] != 0x09 && (write || frame[11] != 0x0b))) {
        return 12;
    }

    const unsigned count = frame[13];
    if (!count || count > (write ? 2u : 4u)) {
        return 12;
    }
    uint8_t addresses[4];
    size_t pos = 14;
    for (unsigned i = 0; i < count; ++i) {
        if (pos + 2 > length) {
            return 0;
        }
        uint8_t descriptor = frame[pos++];
        addresses[i] = frame[pos++];
        if (descriptor & 0x7f) {
            return 12;
        }
        if (!(descriptor & 0x80)) {
            if (pos == length) {
                return 0;
            }
            if (frame[pos++]) {
                return 12;
            }
        }
    }
    if (length != pos + (write ? count * 16 : 0)) {
        return 0;
    }

    if (write) {
        return felica_write(card, frame, pos, addresses, count, reply);
    }

    const size_t response_length = 13 + count * 16;
    if (response_length > capacity) {
        return 0;
    }
    bool mac_a = false;
    if (read_blocks(card, addresses, count, reply, &mac_a)) {
        return 12;
    }
    if (mac_a) {
        mbedtls_des3_context des;
        mbedtls_des3_init(&des);
        felica_calculate_mac_read(&des, card->session_key, card->challenge, addresses, count, reply + 13,
            reply + 13 + (count - 1) * 16);
        mbedtls_des3_free(&des);
    }
    reply[0] = response_length;
    reply[10] = reply[11] = 0;
    reply[12] = count;
    return response_length;
}
