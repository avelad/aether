#include "nfc_file.h"
#include "nfc_shadow.h"
#include "flipper_mfc_restore.h"
#include "flipper_nfc_file.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint64_t seen;
static unsigned fail_block;
static bool only_b;
typedef struct {
    unsigned count;
    bool long_ndef, stop;
} content_walk_t;
static bool content_part(const flipper_nfc_content_t *part, void *context)
{
    content_walk_t *walk = context;
    unsigned index = walk->count++;
    if (walk->long_ndef) {
        assert(index < 3 && part->ndef && part->readable && part->captured == 130 && part->declared == 130);
        assert(part->offset == index * 64 && part->length == (index == 2 ? 2u : 64u));
        for (unsigned i = 0; i < part->length; i++) {
            assert(part->data[i] == index * 64 + i);
        }
    } else {
        const uint8_t aid[] = {1, 2, 3}, bytes[] = {0xde, 0xad, 0xbe, 0xef};
        assert(index < 2 && !memcmp(part->application, aid, 3) && part->file == index + 1 &&
               part->declared == 4);
        assert(part->readable == !index && part->length == (index ? 0u : 4u));
        if (!index) {
            assert(!memcmp(part->data, bytes, 4));
        }
    }
    return !walk->stop;
}
static bool restore(void *ctx, uint8_t block, const uint8_t key[6], bool key_b, const uint8_t data[16])
{
    (void)ctx;
    (void)data;
    /* Independently enumerated Classic 1K data addresses, excluding manufacturer
     * and trailer blocks: NXP MF1S50YYX/V1 memory organization. */
    assert(block && (block < 128 ? block % 4 != 3 : block % 16 != 15));
    assert(key[0] == (key_b ? 0xbb : 0xaa));
    if (block < 64) {
        seen |= UINT64_C(1) << block;
    }
    return block != fail_block && (!only_b || key_b);
}
static void test_restore(void)
{
    uint8_t dump[1024] = {0};
    for (unsigned s = 0; s < 16; s++) {
        memset(dump + (s * 4 + 3) * 16, 0xaa, 6);
        memset(dump + (s * 4 + 3) * 16 + 10, 0xbb, 6);
    }
    int pct;
    flipper_mfc_write_request_t req = {.dump = dump,
        .sectors = 16,
        .valid_blocks = {UINT64_MAX, 0, 0, 0},
        .key_a_mask = 0xffff,
        .key_b_mask = 0xffff,
        .pct = &pct};
    fail_block = 255;
    assert(flipper_mfc_restore_data(&req, restore, NULL) == FLIPPER_MFC_W_DONE && pct == 100);
    assert(seen == UINT64_C(0x7777777777777776));
    seen = 0;
    fail_block = 5;
    assert(flipper_mfc_restore_data(&req, restore, NULL) == FLIPPER_MFC_W_PARTIAL && pct == 97);
    req.valid_blocks[0] = UINT64_C(1) << 1;
    seen = 0;
    assert(flipper_mfc_restore_data(&req, restore, NULL) == FLIPPER_MFC_W_PARTIAL && pct == 2);
    assert(seen == 2);
    req.key_a_mask = req.key_b_mask = 0;
    assert(flipper_mfc_restore_data(&req, restore, NULL) == FLIPPER_MFC_W_ERROR && pct == 0);
    req.valid_blocks[0] = UINT64_MAX;
    req.key_b_mask = 0xffff;
    only_b = true;
    fail_block = 255;
    assert(flipper_mfc_restore_data(&req, restore, NULL) == FLIPPER_MFC_W_DONE);
    req.sectors = 6;
    assert(flipper_mfc_restore_data(&req, restore, NULL) == FLIPPER_MFC_W_ERROR);
    req.sectors = 16;
    volatile bool stop = true;
    req.stop = &stop;
    assert(flipper_mfc_restore_data(&req, restore, NULL) == FLIPPER_MFC_W_ERROR);
}
static void test_capacities(void)
{
    uint8_t dump[4096] = {0};
    const unsigned sectors[] = {5, 16, 40}, blocks[] = {20, 64, 256};
    const unsigned trailers[] = {3, 7, 11, 15, 19, 23, 27, 31, 35, 39, 43, 47, 51, 55, 59, 63, 67, 71, 75, 79,
        83, 87, 91, 95, 99, 103, 107, 111, 115, 119, 123, 127, 143, 159, 175, 191, 207, 223, 239, 255};
    for (unsigned i = 0; i < 40; i++) {
        memset(dump + trailers[i] * 16, 0xaa, 6);
        memset(dump + trailers[i] * 16 + 10, 0xbb, 6);
    }
    for (unsigned i = 0; i < 3; i++) {
        int pct = 0;
        flipper_mfc_write_request_t req = {.dump = dump,
            .sectors = sectors[i],
            .valid_blocks = {UINT64_MAX, UINT64_MAX, UINT64_MAX, UINT64_MAX},
            .key_a_mask = (UINT64_C(1) << sectors[i]) - 1,
            .pct = &pct};
        fail_block = 255;
        only_b = false;
        assert(nfc_classic_blocks(sectors[i]) == blocks[i]);
        assert(flipper_mfc_restore_data(&req, restore, NULL) == FLIPPER_MFC_W_DONE && pct == 100);
        if (i == 2) {
            req.key_a_mask = 0;
            req.key_b_mask = UINT64_C(1) << 39;
            assert(flipper_mfc_restore_data(&req, restore, NULL) == FLIPPER_MFC_W_PARTIAL && pct == 6);
        }
    }
}
static void test_geometry(void)
{
    uint8_t v[] = {0, 4, 4, 2, 1, 0, 0x0f, 3};
    nfc_t2t_geometry_t g;
    assert(nfc_t2t_geometry(v, &g) && g.pages == 45 && g.user_end == 40);
    v[6] = 0x11;
    assert(nfc_t2t_geometry(v, &g) && g.pages == 135 && g.user_end == 130);
    v[6] = 0x13;
    assert(nfc_t2t_geometry(v, &g) && g.pages == 231 && g.user_end == 226);
    v[1] = 5;
    assert(!nfc_t2t_geometry(v, &g));
    uint8_t info[] = {0, 0x0f, 0xe0, 4, 1, 2, 3, 4, 5, 6, 0, 0, 31, 3, 1};
    uint16_t blocks;
    uint8_t size;
    assert(nfc_v_geometry(info, sizeof info, &blocks, &size) && blocks == 32 && size == 4);
    assert(!nfc_v_geometry(info, 13, &blocks, &size));
    info[1] = 0;
    assert(!nfc_v_geometry(info, sizeof info, &blocks, &size));
}
typedef struct {
    uint8_t data[1024];
    unsigned reads, writes, fail, wrong;
    volatile bool *cancel_after_write;
} sync_card_t;

static flipper_mfc_sync_block_t access_block(void *context, unsigned block, const uint8_t key[6], bool key_b,
    const uint8_t *desired, uint8_t observed[16])
{
    sync_card_t *card = context;
    assert(block < 64 && block % 4 != 3);
    assert(key[0] == (key_b ? 0xbb : 0xaa));
    if (block == card->wrong) {
        return FLIPPER_MFC_SYNC_WRONG;
    }
    if (block == card->fail) {
        return FLIPPER_MFC_SYNC_FAILED;
    }
    card->reads++;
    if (desired && memcmp(card->data + block * 16, desired, 16)) {
        assert(block == 1 || block == 62);
        memcpy(card->data + block * 16, desired, 16);
        card->writes++;
        if (card->cancel_after_write) {
            *card->cancel_after_write = true;
        }
    }
    memcpy(observed, card->data + block * 16, 16);
    return FLIPPER_MFC_SYNC_OK;
}

static void test_sync(const char *path)
{
    uint8_t original[1024] = {0}, modified[1024], capture[1024];
    board_nfc_tag_t tag = {.kind = BOARD_NFC_A,
        .type = BOARD_NFC_T_CLASSIC,
        .uid_len = 4,
        .uid = {1, 2, 3, 4},
        .sak = 8,
        .atqa = 4,
        .blocks = 64,
        .block_size = 16,
        .key_a_mask = 65535,
        .key_b_mask = 65535,
        .valid_blocks = {UINT64_MAX}};
    memcpy(original, tag.uid, 4);
    for (unsigned i = 3; i < 64; i += 4) {
        memset(original + i * 16, 0xaa, 6);
        memset(original + i * 16 + 10, 0xbb, 6);
        memcpy(original + i * 16 + 6, "\xff\x07\x80\x69", 4);
    }
    memcpy(modified, original, sizeof modified);
    modified[16] = 0x65;
    modified[62 * 16] = 0x77;
    int pct = 0;
    volatile bool stop = false;
    flipper_mfc_sync_request_t request = {
        .blocks = 64, .original = original, .modified = modified, .pct = &pct, .stop = &stop};
    sync_card_t card = {.fail = UINT32_MAX, .wrong = UINT32_MAX};
    memcpy(card.data, original, sizeof original);
    card.data[32] = 9; /* An unrelated physical edit must survive write-back. */
    assert(flipper_mfc_sync_data(&request, access_block, &card) == FLIPPER_MFC_W_DONE && card.writes == 2 &&
           card.reads == 3 && card.data[32] == 9 && pct == 100);
    assert(flipper_mfc_sync_data(&request, access_block, &card) == FLIPPER_MFC_W_DONE && card.writes == 2);
    card.data[0] ^= 1;
    assert(
        flipper_mfc_sync_data(&request, access_block, &card) == FLIPPER_MFC_W_MISMATCH && card.writes == 2);
    card.data[0] ^= 1;
    card.wrong = 1;
    assert(
        flipper_mfc_sync_data(&request, access_block, &card) == FLIPPER_MFC_W_MISMATCH && card.writes == 2);
    card.wrong = 62;
    assert(flipper_mfc_sync_data(&request, access_block, &card) == FLIPPER_MFC_W_PARTIAL && pct == 50);
    card.wrong = UINT32_MAX;
    modified[48] ^= 1;
    assert(flipper_mfc_sync_data(&request, access_block, &card) == FLIPPER_MFC_W_ERROR && card.writes == 2);
    modified[48] ^= 1;
    card.data[16] = 0;
    card.cancel_after_write = &stop;
    assert(flipper_mfc_sync_data(&request, access_block, &card) == FLIPPER_MFC_W_PARTIAL && card.writes == 3);
    stop = false;
    request.modified = NULL;
    request.capture = capture;
    card.reads = 0;
    assert(flipper_mfc_sync_data(&request, access_block, &card) == FLIPPER_MFC_W_DONE && card.reads == 48 &&
           capture[16] == 0x65 && capture[32] == 9 && capture[48] == 0xaa);
    card.fail = 4;
    assert(flipper_mfc_sync_data(&request, access_block, &card) == FLIPPER_MFC_W_ERROR);

    assert(nfc_file_save(path, &tag, original, sizeof original));
    assert(nfc_shadow_save(path, &tag, modified, sizeof modified) && nfc_shadow_exists(path));
    memset(capture, 0, sizeof capture);
    assert(nfc_shadow_load(path, &tag, original, sizeof original, capture) &&
           !memcmp(capture, modified, sizeof capture));
    tag.uid[0] ^= 1;
    assert(!nfc_shadow_load(path, &tag, original, sizeof original, capture));
    tag.uid[0] ^= 1;
    modified[48] ^= 1;
    assert(!nfc_shadow_save(path, &tag, modified, sizeof modified));
    assert(nfc_shadow_discard(path) && !nfc_shadow_exists(path));
    size_t size;
    assert(nfc_file_load(path, &tag, capture, sizeof capture, &size) && size == sizeof original &&
           !memcmp(capture, original, sizeof original));
    assert(nfc_shadow_save(path, &tag, original, sizeof original) && !nfc_shadow_exists(path));
}

static void hybrid(const char *directory)
{
    board_nfc_tag_t classic = {.kind = BOARD_NFC_A,
        .type = BOARD_NFC_T_CLASSIC,
        .uid_len = 4,
        .uid = {1, 2, 3, 4},
        .sak = 8,
        .atqa = 4};
    board_nfc_tag_t type4 = classic;
    type4.type = BOARD_NFC_T_TYPE4;
    type4.sak = 0x20;
    board_nfc_tag_t desfire = type4;
    desfire.type = BOARD_NFC_T_DESFIRE;
    char name[64], original[180], other[180], df[180], backup[184];
    size_t size;
    assert(nfc_file_capture_name(directory, &classic, name, sizeof name) && !strcmp(name, "01020304.nfc"));
    snprintf(original, sizeof original, "%s/%s", directory, name);
    assert(nfc_file_save(original, &classic, NULL, 0));
    assert(
        nfc_file_capture_name(directory, &type4, name, sizeof name) && !strcmp(name, "01020304-TYPE4A.nfc"));
    snprintf(other, sizeof other, "%s/%s", directory, name);
    assert(nfc_file_save(other, &type4, NULL, 0));
    assert(nfc_file_capture_name(directory, &desfire, name, sizeof name) &&
           !strcmp(name, "01020304-DESFIRE.nfc"));
    snprintf(df, sizeof df, "%s/%s", directory, name);
    assert(nfc_file_save(df, &desfire, NULL, 0));
    board_nfc_tag_t loaded;
    assert(nfc_file_load(original, &loaded, NULL, NFC_DUMP_MAX, &size) && loaded.type == BOARD_NFC_T_CLASSIC);
    assert(nfc_file_load(other, &loaded, NULL, NFC_DUMP_MAX, &size) && loaded.type == BOARD_NFC_T_TYPE4);
    assert(nfc_file_load(df, &loaded, NULL, NFC_DUMP_MAX, &size) && loaded.type == BOARD_NFC_T_DESFIRE);
    snprintf(backup, sizeof backup, "%s.bak", other);
    assert(!rename(other, backup));
    assert(
        nfc_file_capture_name(directory, &type4, name, sizeof name) && !strcmp(name, "01020304-TYPE4A.nfc"));
    assert(!remove(original));
    assert(
        nfc_file_capture_name(directory, &type4, name, sizeof name) && !strcmp(name, "01020304-TYPE4A.nfc"));
    assert(nfc_file_capture_name(directory, &desfire, name, sizeof name) &&
           !strcmp(name, "01020304-DESFIRE.nfc"));
}

int main(int argc, char **argv)
{
    if (argc == 3 && !strcmp(argv[1], "hybrid")) {
        hybrid(argv[2]);
        return 0;
    }
    if (argc == 2) {
        test_sync(argv[1]);
        return 0;
    }
    assert(argc == 4);
    test_restore();
    test_capacities();
    test_geometry();
    board_nfc_tag_t tag = {0};
    uint8_t data[NFC_DUMP_MAX];
    size_t len = 0;
    bool loaded = nfc_file_load(argv[1], &tag, data, sizeof data, &len);
    assert(loaded == (argv[2][0] == '1'));
    if (loaded) {
        assert(tag.uid_len <= 10);
        assert(!tag.magic_checked && tag.magic_kind == BOARD_NFC_MAGIC_NONE);
        if (strstr(argv[1], "desfire-public") || strstr(argv[1], "long-ndef")) {
            content_walk_t walk = {.long_ndef = strstr(argv[1], "long-ndef") != NULL};
            assert(flipper_nfc_file_content_each(data, len, content_part, &walk) &&
                   walk.count == (walk.long_ndef ? 3u : 2u));
            walk.count = 0;
            walk.stop = true;
            assert(!flipper_nfc_file_content_each(data, len, content_part, &walk) && walk.count == 1);
        }
        if (strstr(argv[1], "type4b-iso")) {
            assert(tag.kind == BOARD_NFC_B && tag.type == BOARD_NFC_T_TYPE4 && tag.protocol_data[5] == 0x81 &&
                   tag.content_bytes == 4 && tag.files_read == 1 && !tag.writable);
        }
        if (strstr(argv[1], "desfire-authenticated")) {
            assert(tag.type == BOARD_NFC_T_DESFIRE && tag.files_read == 1 && !tag.protected_content &&
                   !tag.writable);
        }
        if (strstr(argv[1], "partial-classic")) {
            assert(tag.blocks == 64 && len == 1024 && tag.valid_blocks[0] == 11 && !tag.valid_blocks[1] &&
                   tag.key_a_mask == 1 && !tag.key_b_mask);
            assert(tag.writable && !nfc_card_memory_emulatable(&tag, len));
        }
        if (strstr(argv[1], "partial-v") || strstr(argv[1], "unknown-v")) {
            const uint8_t expected[] = {1, 2, 3, 4, 5, 6, 7, 8};
            assert(len == 8 && !memcmp(data, expected, 8) && !tag.writable);
            assert(tag.blocks == (strstr(argv[1], "unknown-v") ? 0 : 4));
        }
        if (tag.type == BOARD_NFC_T_ULTRALIGHT && tag.blocks == 231) {
            assert(len == 924 && tag.writable && nfc_card_memory_emulatable(&tag, len));
        }
        if (strstr(argv[1], "classic-") && !strstr(argv[1], "truncated")) {
            assert(tag.writable && nfc_card_memory_emulatable(&tag, len));
        }
        assert(nfc_file_save(argv[3], &tag, data, len));
        assert(!nfc_file_save("/nonexistent-aether-nfc-dir/test", &tag, data, len));
    }
    puts("NFC geometry, restore policy and file validation passed");
    return 0;
}
