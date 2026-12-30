/*
 * card_fs.c against images formatted by macOS (fixtures/card_fs_sectors.h): a
 * card with no partitions, with an MBR and with a GPT, in exFAT and in FAT32.
 */
#include <stdio.h>
#include <string.h>

#include "card_fs.h"
#include "card_fs_sectors.h"

#define IMAGE_SECTORS (64u * 1024 * 1024 / CARD_FS_SECTOR)

typedef struct {
    const char *image;
    int fail_at; /* the read that fails, or -1 */
    int reads;
} card_t;

static bool read_mark(void *arg, uint32_t sector, uint8_t *out)
{
    (void)arg;
    if (sector) {
        return false;
    }
    memset(out, 0xA5, CARD_FS_SECTOR);
    card_fs_exfat_mark(out);
    return true;
}

static bool read_sector(void *arg, uint32_t sector, uint8_t *out)
{
    card_t *c = arg;
    if (c->reads++ == c->fail_at || sector >= IMAGE_SECTORS) {
        return false;
    }
    memset(out, 0, CARD_FS_SECTOR);
    for (size_t i = 0; i < sizeof CARD_SECTORS / sizeof *CARD_SECTORS; i++) {
        if (CARD_SECTORS[i].sector == sector && !strcmp(CARD_SECTORS[i].image, c->image)) {
            memset(out, CARD_SECTORS[i].fill, CARD_FS_SECTOR);
            memcpy(out, CARD_SECTORS[i].bytes, CARD_SECTORS[i].len);
            if (CARD_SECTORS[i].sig) {
                out[510] = 0x55;
                out[511] = 0xAA;
            }
        }
    }
    return true;
}

static int check(const char *image, int fail_at, bool want)
{
    uint8_t buf[CARD_FS_SECTOR];
    card_t c = {image, fail_at, 0};
    const bool got = card_fs_is_exfat(read_sector, &c, buf);
    if (got == want && c.reads <= 7) {
        return 0;
    }
    printf("FAIL %s, read %d failing: exFAT %d, want %d, %d reads\n", image, fail_at, got, want, c.reads);
    return 1;
}

int main(void)
{
    int fail = 0;
    fail += check("exfat_none", -1, true);
    fail += check("exfat_mbr", -1, true);
    fail += check("exfat_gpt", -1, true);
    fail += check("fat32_none", -1, false);
    fail += check("fat32_mbr", -1, false);
    fail += check("fat32_gpt", -1, false);
    fail += check("blank", -1, false);
    /* A card that stops answering half way is not called exFAT. */
    fail += check("exfat_none", 0, false);
    for (int i = 0; i < 2; i++) {
        fail += check("exfat_mbr", i, false);
    }
    for (int i = 0; i < 4; i++) {
        fail += check("exfat_gpt", i, false);
    }
    /* A format cut half way: only the mark is left. */
    uint8_t buf[CARD_FS_SECTOR];
    if (!card_fs_is_exfat(read_mark, NULL, buf)) {
        printf("FAIL the mark is not taken for exFAT\n");
        fail++;
    }
    printf("card_fs: %s\n", fail ? "FAILED" : "ok");
    return fail != 0;
}
