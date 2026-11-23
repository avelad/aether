/* Independent command layouts: Proxmark magic_cards_notes.md (Gen1 and UMC).
 * ACL cases: NXP MF1S50YYX/V1 memory/access-condition tables. The card below is
 * a transaction oracle; it does not call the implementation to build replies. */
#include "flipper_nfc_magic.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
typedef struct {
    uint8_t memory[256][16], config[32], uid[10];
    unsigned uid_len;
    unsigned calls, writes, last, penultimate, pending, fail;
    bool gen4, gen1b;
    const board_nfc_tag_t *source;
    const uint8_t *data;
} Card;
static void classic(board_nfc_tag_t *t, uint8_t data[4096], unsigned blocks, bool source)
{
    memset(t, 0, sizeof *t);
    memset(data, 0, 4096);
    t->kind = BOARD_NFC_A;
    t->type = BOARD_NFC_T_CLASSIC;
    t->uid_len = 4;
    t->uid[0] = source ? 0x11 : 1;
    t->uid[1] = source ? 0x22 : 2;
    t->uid[2] = source ? 0x33 : 3;
    t->uid[3] = source ? 0x44 : 4;
    t->atqa = 4;
    t->sak = blocks == 20 ? 9 : blocks == 256 ? 0x18 : 8;
    t->blocks = blocks;
    t->block_size = 16;
    unsigned sectors = nfc_classic_sectors(blocks);
    t->key_a_mask = t->key_b_mask = (UINT64_C(1) << sectors) - 1;
    for (unsigned b = 0; b < blocks; b++) {
        nfc_classic_mark(t->valid_blocks, b);
        memset(data + b * 16, b, 16);
    }
    memcpy(data, t->uid, 4);
    data[4] = t->uid[0] ^ t->uid[1] ^ t->uid[2] ^ t->uid[3];
    data[5] = t->sak;
    data[6] = 4;
    data[7] = 0;
    for (unsigned s = 0; s < sectors; s++) {
        unsigned b = nfc_classic_first(s) + nfc_classic_sector_blocks(s) - 1;
        memset(data + b * 16, source ? 0xa0 : 255, 6);
        data[b * 16 + 6] = 255;
        data[b * 16 + 7] = 7;
        data[b * 16 + 8] = 0x80;
        data[b * 16 + 9] = 0x69;
        memset(data + b * 16 + 10, source ? 0xb0 : 255, 6);
    }
}
static bool exchange(
    void *context, const uint8_t *tx, size_t bits, bool standard, uint8_t *rx, size_t cap, size_t *got)
{
    Card *c = context;
    c->calls++;
    if (c->gen4) {
        assert(standard && bits % 8 == 0 && bits >= 48 && tx[0] == 0xcf);
        const uint8_t zero[4] = {0};
        assert(!memcmp(tx + 1, zero, 4));
        unsigned cmd = tx[5];
        if (cmd == 0xcc) {
            const uint8_t revision[] = {0, 0, 0, 6, 0xa0};
            assert(bits == 48 && cap >= 5);
            memcpy(rx, revision, 5);
            *got = 40;
            return true;
        }
        if (cmd == 0xc6) {
            assert(bits == 48 && cap >= 32);
            memcpy(rx, c->config, 32);
            *got = 256;
            return true;
        }
        if (cmd == 0xcd) {
            assert(bits == 23 * 8);
            unsigned b = tx[6];
            if (c->fail && b == c->fail) {
                return false;
            }
            if (c->source->type == BOARD_NFC_T_ULTRALIGHT) {
                for (unsigned i = 4; i < 16; i++) {
                    assert(tx[7 + i] == 0);
                }
            }
            memcpy(c->memory[b], tx + 7, 16);
            c->penultimate = c->last;
            c->last = b;
            c->writes++;
            rx[0] = 0x90;
            rx[1] = 0;
            *got = 16;
            return true;
        }
        if (cmd == 0xce) {
            assert(bits == 56 && cap >= 16);
            memcpy(rx, c->memory[tx[6]], 16);
            *got = 128;
            return true;
        }
        assert(cmd == 0xf0 && bits == 36 * 8); /* 30 wire bytes; no stale CRC and no F1 fuse. */
        assert(tx[6] == (c->source->type == BOARD_NFC_T_CLASSIC ? 0 : 1));
        assert(tx[7] == (c->source->uid_len == 4 ? 0 : 1));
        assert(tx[12] == (c->source->type == BOARD_NFC_T_CLASSIC ? 2 : 3));
        assert(tx[30] == c->source->atqa && tx[31] == (c->source->atqa >> 8));
        assert(tx[32] == c->source->sak && tx[34] == c->source->blocks - 1 && tx[35] == 1);
        memcpy(c->config, tx + 6, 30);
        rx[0] = 0x90;
        rx[1] = 0;
        *got = 16;
        return true;
    }
    if (!standard) {
        assert((bits == 7 && tx[0] == 0x40) || (bits == 8 && tx[0] == 0x43 && !c->gen1b));
        rx[0] = 10;
        *got = 4;
        return true;
    }
    if (bits == 16 && tx[0] == 0xa0) {
        c->pending = tx[1];
        rx[0] = 10;
        *got = 4;
        return true;
    }
    if (bits == 128) {
        if (c->fail && c->pending == c->fail) {
            rx[0] = 0;
            *got = 4;
            return true;
        }
        memcpy(c->memory[c->pending], tx, 16);
        c->penultimate = c->last;
        c->last = c->pending;
        c->writes++;
        rx[0] = 10;
        *got = 4;
        return true;
    }
    assert(bits == 16 && tx[0] == 0x30 && cap >= 16);
    memcpy(rx, c->memory[tx[1]], 16);
    *got = 128;
    return true;
}
static void raw(void)
{
    uint8_t source_data[4096], target_data[4096], pwd[4] = {0};
    board_nfc_tag_t source, target_tag;
    for (unsigned blocks = 20; blocks <= 256; blocks = blocks == 20 ? 64 : blocks == 64 ? 256 : 257) {
        classic(&source, source_data, blocks, true);
        classic(&target_tag, target_data, blocks, false);
        Card card = {.source = &source, .data = source_data};
        memcpy(card.memory, target_data, 4096);
        board_nfc_magic_target_t target = {.kind = BOARD_NFC_MAGIC_GEN1A, .tag = target_tag};
        volatile uint16_t verified = 0, total = 0;
        flipper_magic_io_t io = {
            .context = &card, .exchange = exchange, .verified = &verified, .total = &total};
        assert(flipper_magic_source_valid(&source, source_data, blocks * 16));
        assert(flipper_magic_clone_raw(&io, &target, pwd, &source, source_data, blocks * 16));
        assert(verified == blocks && total == blocks && card.last == 0 && card.writes == blocks &&
               !memcmp(card.memory, source_data, blocks * 16));
        card = (Card){.source = &source, .gen1b = true};
        memcpy(card.memory, target_data, 4096);
        target.kind = BOARD_NFC_MAGIC_GEN1B;
        assert(flipper_magic_clone_raw(&io, &target, pwd, &source, source_data, blocks * 16) &&
               card.writes == blocks);
        card = (Card){.source = &source, .fail = 2};
        target.kind = BOARD_NFC_MAGIC_GEN1A;
        memcpy(card.memory, target_data, 4096);
        assert(!flipper_magic_clone_raw(&io, &target, pwd, &source, source_data, blocks * 16) &&
               verified == 1 && card.writes == 1);
        card = (Card){.source = &source, .gen4 = true};
        target.kind = BOARD_NFC_MAGIC_GEN4;
        target.config_size = 32;
        memset(target.config, 0, 32);
        memcpy(card.config, target.config, 32);
        assert(flipper_magic_gen4_probe(&io, pwd, &target));
        assert(flipper_magic_clone_raw(&io, &target, pwd, &source, source_data, blocks * 16) &&
               verified == blocks + 1);
        assert(!memcmp(card.memory, source_data, blocks * 16) && card.last == 0);
        source_data[3 * 16 + 6] ^= 1;
        unsigned calls = card.calls;
        assert(!flipper_magic_clone_raw(&io, &target, pwd, &source, source_data, blocks * 16) &&
               card.calls == calls);
    }
    const uint8_t ats[] = {9, 0x78, 0, 0x91, 2, 0xda, 0xbc, 0x19, 0x10};
    assert(flipper_magic_gen2_ats(ats, sizeof ats) && !flipper_magic_gen2_ats(ats, sizeof ats - 1));
    uint8_t data[4096] = {0};
    memset(&source, 0, sizeof source);
    source.kind = BOARD_NFC_A;
    source.type = BOARD_NFC_T_ULTRALIGHT;
    const uint8_t uid[] = {4, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
    memcpy(source.uid, uid, 7);
    source.uid_len = 7;
    source.blocks = 45;
    source.block_size = 4;
    source.atqa = 0x44;
    source.ultralight_identified = true;
    source.ultralight_type = 5;
    const uint8_t version[] = {0, 4, 4, 2, 1, 0, 15, 3};
    memcpy(source.version, version, 8);
    memcpy(data, uid, 3);
    data[3] = 0x88 ^ uid[0] ^ uid[1] ^ uid[2];
    memcpy(data + 4, uid + 3, 4);
    data[8] = uid[3] ^ uid[4] ^ uid[5] ^ uid[6];
    const uint8_t secret[] = {0xde, 0xad, 0xbe, 0xef, 0xca, 0xfe, 0, 0};
    memcpy(data + 43 * 4, secret, 8);
    for (unsigned i = 0; i < 32; i++) {
        source.signature[i] = i;
    }
    Card card = {.gen4 = true, .source = &source};
    board_nfc_magic_target_t target = {.kind = BOARD_NFC_MAGIC_GEN4, .config_size = 32};
    volatile uint16_t verified = 0, total = 0;
    flipper_magic_io_t io = {.context = &card, .exchange = exchange, .verified = &verified, .total = &total};
    assert(flipper_magic_clone_raw(&io, &target, pwd, &source, data, 180) && verified == 60 && total == 60);
    assert(!memcmp(card.memory[0xe5], secret, 4) && !memcmp(card.memory[0xf0], secret, 4));
    assert(!memcmp(card.memory[0xe6], secret + 4, 4) && !memcmp(card.memory[0xfa], version, 4));
    volatile bool stop = true;
    io.stop = &stop;
    unsigned calls = card.calls;
    assert(!flipper_magic_clone_raw(&io, &target, pwd, &source, data, 180) && calls == card.calls);
}
static bool transaction(void *context, flipper_magic_classic_action_t action, unsigned b, bool key_b,
    const uint8_t key[6], uint8_t bytes[16], const board_nfc_tag_t *expected)
{
    Card *c = context;
    c->calls++;
    assert(expected->uid_len == c->uid_len && !memcmp(expected->uid, c->uid, c->uid_len));
    unsigned trailer =
        nfc_classic_first(nfc_classic_sector(b)) + nfc_classic_sector_blocks(nfc_classic_sector(b)) - 1;
    assert(!key_b); /* Transport ACL: Key B is readable data, not an auth key. */
    if (memcmp(key, c->memory[trailer] + (key_b ? 10 : 0), 6)) {
        return false;
    }
    if (action == FLIPPER_MAGIC_AUTH) {
        return true;
    }
    if (action == FLIPPER_MAGIC_READ) {
        if (c->fail && b == c->fail) {
            return false;
        }
        memcpy(bytes, c->memory[b], 16);
        if (b == trailer) {
            memset(bytes, 0, 6);
        }
        return true;
    }
    c->penultimate = c->last;
    c->last = b;
    c->writes++;
    memcpy(c->memory[b], bytes, 16);
    if (!b) {
        memcpy(c->uid, bytes, c->uid_len);
    }
    return true;
}
static void gen2(void)
{
    board_nfc_tag_t source, target;
    uint8_t src[4096], dst[4096];
    classic(&source, src, 64, true);
    classic(&target, dst, 64, false);
    Card card = {.source = &source, .uid_len = 4};
    memcpy(card.uid, target.uid, 4);
    memcpy(card.memory, dst, 4096);
    volatile uint16_t verified = 0, total = 0;
    flipper_magic_classic_io_t io = {
        .context = &card, .transaction = transaction, .verified = &verified, .total = &total};
    assert(flipper_magic_clone_gen2(&io, &source, src, 1024, &target, dst));
    assert(verified == 64 && total == 64 && card.writes == 64 && card.last == 3 && card.penultimate == 0 &&
           !memcmp(card.memory, src, 1024));
    card = (Card){.uid_len = 4, .fail = 2};
    memcpy(card.uid, target.uid, 4);
    memcpy(card.memory, dst, 4096);
    assert(!flipper_magic_clone_gen2(&io, &source, src, 1024, &target, dst) && verified == 1 &&
           card.writes == 2);
    card = (Card){.uid_len = 4};
    for (unsigned sector = 0; sector < 16; sector++) {
        dst[(sector * 4 + 3) * 16 + 6] = 0;
        dst[(sector * 4 + 3) * 16 + 7] = 0xf0;
        dst[(sector * 4 + 3) * 16 + 8] = 0xff;
    }
    assert(!flipper_magic_clone_gen2(&io, &source, src, 1024, &target, dst) && !card.calls);
    card = (Card){.uid_len = 4};
    target.key_b_mask = 0;
    assert(!flipper_magic_clone_gen2(&io, &source, src, 1024, &target, dst) && !card.calls);
}
int main(void)
{
    raw();
    gen2();
    puts(
        "Magic: Gen1/Gen4 frames, native ACL/Gen2 ordering, read-back, complete-source gates and "
        "cancellation passed");
}
