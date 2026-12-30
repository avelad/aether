#include "card_fs.h"

#include <string.h>

enum {
    PARTITIONS = 4,
    MBR_TABLE = 446,
    MBR_ENTRY = 16,
    MBR_TYPE = 4,
    MBR_START = 8,
    MBR_TYPE_GPT = 0xEE,
    GPT_HEADER_SECTOR = 1,
    GPT_TABLE_SECTOR = 72,
    GPT_ENTRY_SIZE = 84,
    GPT_ENTRY = 128,
    GPT_START = 32,
};

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* A 64-bit sector number, or 0 when it is past what a 32-bit one reaches. */
static uint32_t le64_sector(const uint8_t *p)
{
    return le32(p + 4) ? 0 : le32(p);
}

static bool signed_sector(const uint8_t *s)
{
    return s[510] == 0x55 && s[511] == 0xAA;
}

/* The jump and the name an exFAT boot sector must start with. */
static const uint8_t EXFAT_START[] = {0xEB, 0x76, 0x90, 'E', 'X', 'F', 'A', 'T', ' ', ' ', ' '};

static bool exfat_boot(const uint8_t *s)
{
    return signed_sector(s) && memcmp(s, EXFAT_START, sizeof EXFAT_START) == 0;
}

bool card_fs_is_exfat(card_fs_read_t read, void *arg, uint8_t *buf)
{
    if (!read(arg, 0, buf) || !signed_sector(buf)) {
        return false;
    }
    /* Before the partition table: with no partitions, the bytes of the table
     * are boot code. */
    if (exfat_boot(buf)) {
        return true;
    }

    uint32_t start[PARTITIONS] = {0};
    if (buf[MBR_TABLE + MBR_TYPE] == MBR_TYPE_GPT) {
        if (!read(arg, GPT_HEADER_SECTOR, buf) || memcmp(buf, "EFI PART", 8) != 0 ||
            le32(buf + GPT_ENTRY_SIZE) != GPT_ENTRY) {
            return false;
        }
        const uint32_t table = le64_sector(buf + GPT_TABLE_SECTOR);
        if (!table || !read(arg, table, buf)) {
            return false;
        }
        for (int i = 0; i < PARTITIONS; i++) {
            start[i] = le64_sector(buf + i * GPT_ENTRY + GPT_START);
        }
    } else {
        for (int i = 0; i < PARTITIONS; i++) {
            start[i] = le32(buf + MBR_TABLE + i * MBR_ENTRY + MBR_START);
        }
    }
    for (int i = 0; i < PARTITIONS; i++) {
        if (start[i] && read(arg, start[i], buf) && exfat_boot(buf)) {
            return true;
        }
    }
    return false;
}

void card_fs_exfat_mark(uint8_t *sector)
{
    memset(sector, 0, CARD_FS_SECTOR);
    memcpy(sector, EXFAT_START, sizeof EXFAT_START);
    sector[510] = 0x55;
    sector[511] = 0xAA;
}
