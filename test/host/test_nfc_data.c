#include "nfc_file.h"
#include "flipper_mfc_restore.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint64_t seen;
static unsigned fail_block;
static bool only_b;
static bool restore(void *ctx, uint8_t block, const uint8_t key[6], bool key_b, const uint8_t data[16])
{
    (void)ctx; (void)data;
    /* Independently enumerated Classic 1K data addresses, excluding manufacturer
     * and trailer blocks: NXP MF1S50YYX/V1 memory organization. */
    const uint64_t writable = UINT64_C(0x7777777777777776);
    assert(block < 64 && (writable & (UINT64_C(1) << block)));
    assert(key[0] == (key_b ? 0xbb : 0xaa));
    seen |= UINT64_C(1) << block;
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
    flipper_mfc_write_request_t req = {.dump=dump, .sectors=16, .valid_blocks=UINT64_MAX,
        .key_a_mask=0xffff, .key_b_mask=0xffff, .pct=&pct};
    fail_block = 255;
    assert(flipper_mfc_restore_data(&req, restore, NULL) == FLIPPER_MFC_W_DONE && pct == 100);
    assert(seen == UINT64_C(0x7777777777777776));
    seen = 0; fail_block = 5;
    assert(flipper_mfc_restore_data(&req, restore, NULL) == FLIPPER_MFC_W_PARTIAL && pct == 97);
    req.valid_blocks = UINT64_C(1) << 1; seen = 0;
    assert(flipper_mfc_restore_data(&req, restore, NULL) == FLIPPER_MFC_W_PARTIAL && pct == 2);
    assert(seen == 2);
    req.key_a_mask = req.key_b_mask = 0;
    assert(flipper_mfc_restore_data(&req, restore, NULL) == FLIPPER_MFC_W_ERROR && pct == 0);
    req.valid_blocks = UINT64_MAX; req.key_b_mask = 0xffff; only_b = true; fail_block = 255;
    assert(flipper_mfc_restore_data(&req, restore, NULL) == FLIPPER_MFC_W_DONE);
    req.sectors = 40;
    assert(flipper_mfc_restore_data(&req, restore, NULL) == FLIPPER_MFC_W_ERROR);
    req.sectors = 16;
    volatile bool stop = true; req.stop = &stop;
    assert(flipper_mfc_restore_data(&req, restore, NULL) == FLIPPER_MFC_W_ERROR);
}
static void test_geometry(void)
{
    uint8_t v[] = {0,4,4,2,1,0,0x0f,3};
    nfc_t2t_geometry_t g;
    assert(nfc_t2t_geometry(v,&g) && g.pages == 45 && g.user_end == 40);
    v[6]=0x11; assert(nfc_t2t_geometry(v,&g) && g.pages == 135 && g.user_end == 130);
    v[6]=0x13; assert(nfc_t2t_geometry(v,&g) && g.pages == 231 && g.user_end == 226);
    v[1]=5; assert(!nfc_t2t_geometry(v,&g));
    uint8_t info[] = {0,0x0f,0xe0,4,1,2,3,4,5,6,0,0,31,3,1};
    uint16_t blocks; uint8_t size;
    assert(nfc_v_geometry(info,sizeof info,&blocks,&size) && blocks == 32 && size == 4);
    assert(!nfc_v_geometry(info,13,&blocks,&size));
    info[1]=0; assert(!nfc_v_geometry(info,sizeof info,&blocks,&size));
}
int main(int argc, char **argv)
{
    assert(argc == 4);
    test_restore(); test_geometry();
    board_nfc_tag_t tag = {0}; uint8_t data[NFC_DUMP_MAX]; size_t len=0;
    bool loaded = nfc_file_load(argv[1],&tag,data,sizeof data,&len);
    assert(loaded == (argv[2][0] == '1'));
    if (loaded) {
        assert(tag.uid_len <= 10);
        if (tag.type == BOARD_NFC_T_ULTRALIGHT && tag.blocks == 231) {
            assert(len == 924 && tag.writable && nfc_card_memory_emulatable(&tag,len));
        }
        if (strstr(argv[1],"v1")) assert(!tag.writable && !nfc_card_memory_emulatable(&tag,len));
        assert(nfc_file_save(argv[3],&tag,data,len));
        assert(!nfc_file_save("/nonexistent-aether-nfc-dir/test",&tag,data,len));
    }
    puts("NFC geometry, restore policy and file validation passed");
    return 0;
}
